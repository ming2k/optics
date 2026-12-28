#!/usr/bin/env python3
"""Check private Android nightly evidence from a public release job."""

from contextlib import redirect_stderr, redirect_stdout
import hashlib
from io import BytesIO
import json
import math
import os
import re
import stat
import subprocess
import tempfile
from typing import NamedTuple
from urllib.parse import urlencode
import zipfile

WORKFLOW = "ci-android-device.yml"
MAX_RESPONSE_BYTES = 4 * 1024 * 1024
MAX_REPORT_BYTES = 8 * 1024 * 1024


def require(condition):
    if not condition:
        raise ValueError("Invalid Android release evidence")


def positive(value):
    require(type(value) is int and value > 0)
    return value


def strict_json(payload):
    def unique(pairs):
        result = dict(pairs)
        require(len(result) == len(pairs))
        return result

    def finite(number):
        value = float(number)
        require(math.isfinite(value))
        return value

    data = json.loads(payload.decode("utf-8"), object_pairs_hook=unique,
                      parse_float=finite, parse_constant=finite)
    require(isinstance(data, dict))
    return data


def api(endpoint, limit=MAX_RESPONSE_BYTES):
    # Keep gh diagnostics, signed download URLs and API data out of public
    # logs. Limit bytes read into memory even if a response exceeds its size.
    with tempfile.TemporaryFile() as response:
        subprocess.run(["gh", "api", "--hostname", "github.com", endpoint],
                       stdin=subprocess.DEVNULL, stdout=response, stderr=subprocess.DEVNULL,
                       timeout=30, check=True)
        response.seek(0)
        data = response.read(limit + 1)
    require(0 < len(data) <= limit)
    return data


class Nightly(NamedTuple):
    repository_id: int
    branch: str
    head_sha: str
    run_id: int
    attempt: int


def latest(repository):
    base = "repos/" + repository
    repo = strict_json(api(base))
    require(repo["private"] is True and repo["visibility"] == "private")
    require(repo["full_name"].lower() == repository.lower())
    repo_id = positive(repo["id"])
    branch = repo["default_branch"]
    require(isinstance(branch, str) and branch)

    # GitHub returns recent runs first, up to 1,000 for a branch search.
    # Never filter by success, attempt, tested revision or available artifacts.
    for page in range(1, 11):
        query = urlencode({"branch": branch, "per_page": 100, "page": page})
        runs = strict_json(api(f"{base}/actions/workflows/{WORKFLOW}/runs?{query}"))["workflow_runs"]
        require(isinstance(runs, list) and all(isinstance(r["display_title"], str) for r in runs))
        nightly = [r for r in runs if r["display_title"] == "Android nightly"]
        if nightly:
            require(len({positive(r["run_number"]) for r in nightly}) == len(nightly))
            run = max(nightly, key=lambda r: r["run_number"])
            break
        require(len(runs) == 100)
    else:
        raise ValueError("Missing nightly")

    path = ".github/workflows/" + WORKFLOW
    require(run["path"] in (path, f"{path}@{branch}", f"{path}@refs/heads/{branch}"))
    require(run["event"] in ("workflow_dispatch", "schedule") and run["head_branch"] == branch)
    require(run["status"] == "completed" and run["conclusion"] == "success")
    for owner in (run["repository"], run["head_repository"]):
        require(positive(owner["id"]) == repo_id and owner["full_name"] == repo["full_name"])
    require(re.fullmatch("[a-f0-9]{40}", run["head_sha"]))
    return Nightly(repo_id, branch, run["head_sha"], positive(run["id"]), positive(run["run_attempt"]))


def read_report(archive):
    with zipfile.ZipFile(BytesIO(archive)) as package:
        member, = package.infolist()
        require(member.orig_filename == "matrix.json")
        require(stat.S_IFMT(member.external_attr >> 16) in (0, stat.S_IFREG))
        require(member.compress_type in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED))
        require(0 < member.file_size <= MAX_REPORT_BYTES)
        with package.open(member) as report:
            payload = report.read(MAX_REPORT_BYTES + 1)
        require(len(payload) == member.file_size)
    return strict_json(payload)


def download(repository, nightly, sha):
    # The run's head SHA belongs to the private controller. The report and
    # its attempt-specific artifact name identify the public Optics revision.
    base = f"repos/{repository}/actions"
    name = f"android-nightly-{sha}-{nightly.attempt}"
    listing = strict_json(api(f"{base}/runs/{nightly.run_id}/artifacts?name={name}"))
    require(positive(listing["total_count"]) == 1)
    artifact, = listing["artifacts"]
    require(artifact["name"] == name and artifact["expired"] is False)
    origin = artifact["workflow_run"]
    require(positive(origin["id"]) == nightly.run_id)
    require(positive(origin["repository_id"]) == nightly.repository_id)
    require(positive(origin["head_repository_id"]) == nightly.repository_id)
    require(origin["head_branch"] == nightly.branch and origin["head_sha"] == nightly.head_sha)
    size = positive(artifact["size_in_bytes"])
    require(size <= MAX_RESPONSE_BYTES and re.fullmatch("sha256:[a-f0-9]{64}", artifact["digest"]))
    artifact_id = positive(artifact["id"])
    archive = api(f"{base}/artifacts/{artifact_id}/zip", limit=size)
    require(len(archive) == size and "sha256:" + hashlib.sha256(archive).hexdigest() == artifact["digest"])
    return read_report(archive)


def check():
    from evidence import validate_release
    require(os.environ["OPTICS_ANDROID_RELEASE_GATE"] == "true" and os.environ["GH_TOKEN"].strip())
    sha = os.environ["GITHUB_SHA"]
    repository = os.environ["LAB_REPOSITORY"]
    require(re.fullmatch("[a-f0-9]{40}", sha))
    require(re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9-]{0,38}/(?!\.{1,2}$)[a-zA-Z0-9_.-]{1,100}", repository))
    nightly = latest(repository)
    validate_release(download(repository, nightly, sha), sha)
    # A new nightly or a rerun may have started during the download.
    require(latest(repository) == nightly)


def main():
    try:
        with open(os.devnull, "w") as sink, redirect_stdout(sink), redirect_stderr(sink):
            check()
    except (SystemExit, Exception):
        # Never include private metadata or exceptions in the release log.
        raise SystemExit("Android nightly release verification failed") from None
    print("Verified Android nightly evidence for the release commit")


if __name__ == "__main__":
    main()
