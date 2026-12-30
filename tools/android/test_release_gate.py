"""Offline checks for the public job reading a private Android nightly."""

from contextlib import ExitStack, redirect_stderr, redirect_stdout
import hashlib
from io import BytesIO, StringIO
import json
import os
import stat
import subprocess
import unittest
from unittest.mock import patch
import zipfile

import evidence
from evidence import validate_release
import release_gate as gate

SHA = "b" * 40
CONTROLLER = "c" * 40
REPO = "test/private-lab"
BASE = f"repos/{REPO}"
RUNS = f"{BASE}/actions/workflows/ci-android-device.yml/runs?branch=trusted%2Fmain&per_page=100&page="
OTHER_BRANCH = RUNS.replace("trusted%2Fmain", "other") + "1"
LIST = f"{BASE}/actions/runs/23/artifacts?name=android-nightly-{SHA}-2"
DOWNLOAD = f"{BASE}/actions/artifacts/42/zip"
ENV = dict(OPTICS_ANDROID_RELEASE_GATE="true", GH_TOKEN="test-secret",
           LAB_REPOSITORY=REPO, GITHUB_SHA=SHA)


def archive(data, name="matrix.json", extra=False):
    buf = BytesIO()
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as package:
        package.writestr(name, data)
        if extra:
            package.writestr("other.json", "{}")
    return buf.getvalue()


class NativeEvidence(unittest.TestCase):
    def test_required_native_checks_cannot_be_omitted(self):
        for name in sorted(evidence.CORE_TESTS | evidence.UPPER_TESTS):
            passed = sorted((evidence.CORE_TESTS | evidence.UPPER_TESTS) - {name})
            native = {"passed": passed, "libraries": dict.fromkeys(evidence.SDK_LIBRARIES, "a" * 64)}
            with self.subTest(test=name), self.assertRaisesRegex(SystemExit, "incomplete native suite"):
                evidence.check_device({"native": native}, evidence.Policy("nightly"))

    def test_missing_or_extra_sdk_artifacts_fail_before_performance_checks(self):
        native = {"passed": sorted(evidence.CORE_TESTS | evidence.UPPER_TESTS)}
        for artifact in ("audio", "gamepad", "render", "unexpected"):
            files = evidence.SDK_LIBRARIES ^ {f"libportico_{artifact}.so"}
            native["libraries"] = dict.fromkeys(files, "a" * 64)
            with self.subTest(artifact=artifact), self.assertRaisesRegex(SystemExit, "incomplete shared SDK"):
                evidence.check_device({"native": native}, evidence.Policy("nightly"))


class ReleaseGate(unittest.TestCase):
    def setUp(self):
        self.repository = dict(id=12, full_name=REPO, private=True, visibility="private",
                               default_branch="trusted/main")
        self.run = dict(id=23, run_attempt=2, run_number=5, event="schedule", status="completed",
                        conclusion="success", display_title="Android nightly",
                        path=".github/workflows/ci-android-device.yml", head_branch="trusted/main",
                        head_sha=CONTROLLER, repository=self.repository, head_repository=self.repository)
        self.runs = [dict(self.run, run_number=6, display_title="Android disabled"), self.run,
                     dict(self.run, run_number=4, id=22)]
        self.origin = dict(id=23, repository_id=12, head_repository_id=12,
                           head_sha=CONTROLLER, head_branch="trusted/main")
        self.artifact = dict(id=42, name=f"android-nightly-{SHA}-2", expired=False,
                             workflow_run=self.origin)
        self.listing = dict(total_count=1, artifacts=[self.artifact])
        self.set_archive(archive(b'{"matrix":true}'))
        self.calls = []
        stack = ExitStack()
        self.addCleanup(stack.close)
        stack.enter_context(patch.dict(os.environ, ENV, clear=True))
        self.validate = stack.enter_context(patch("evidence.validate_release"))
        self.client = stack.enter_context(patch("release_gate.subprocess.run", side_effect=self.gh))

    def set_archive(self, data):
        self.data = data
        self.artifact.update(size_in_bytes=len(data), digest="sha256:" + hashlib.sha256(data).hexdigest())

    def gh(self, args, *, stdin, stdout, stderr, timeout, check):
        self.assertEqual(args[:-1], ["gh", "api", "--hostname", "github.com"])
        self.assertEqual(stdin, subprocess.DEVNULL)
        self.assertEqual(stderr, subprocess.DEVNULL)
        self.assertTrue(check and 0 < timeout <= 60)
        endpoint = args[-1]
        self.calls.append(endpoint)
        if endpoint == DOWNLOAD:
            stdout.write(self.data)
        else:
            responses = {BASE: self.repository, RUNS + "1": {"workflow_runs": self.runs[:100]},
                         OTHER_BRANCH: {"workflow_runs": self.runs[:100]},
                         RUNS + "2": {"workflow_runs": self.runs[100:]}, LIST: self.listing}
            stdout.write(json.dumps(responses[endpoint]).encode())

    def rejected(self):
        log = StringIO()
        with redirect_stdout(log), redirect_stderr(log), self.assertRaises(SystemExit) as failure:
            gate.main()
        self.assertEqual(failure.exception.code, "Android nightly release verification failed")
        self.assertEqual(log.getvalue(), "")

    def test_exact_controller_run_and_tagged_revision_then_recheck(self):
        log = StringIO()
        with redirect_stdout(log):
            gate.main()
        self.assertEqual(self.calls, [BASE, RUNS + "1", LIST, DOWNLOAD, BASE, RUNS + "1"])
        self.validate.assert_called_once_with({"matrix": True}, SHA)
        self.assertNotIn(REPO, log.getvalue())

    def test_manual_nightly_after_other_modes_on_first_page(self):
        self.run.update(event="workflow_dispatch", path=self.run["path"] + "@trusted/main")
        self.runs[:1] = [dict(display_title="Android check")] * 100
        with redirect_stdout(StringIO()):
            gate.main()
        self.assertEqual(self.calls.count(RUNS + "2"), 2)
        self.validate.assert_called_once_with({"matrix": True}, SHA)

    def test_bad_configuration_never_invokes_gh(self):
        for key, value in (("OPTICS_ANDROID_RELEASE_GATE", "false"), ("GH_TOKEN", ""),
                           ("GITHUB_SHA", "abc"), ("LAB_REPOSITORY", "org/.."),
                           ("LAB_REPOSITORY", "other/repo?token=foo"), ("LAB_REPOSITORY", "../source")):
            with self.subTest(key=key, value=value), patch.dict(os.environ, {key: value}):
                self.rejected()
        self.client.assert_not_called()

    def test_no_fallback_to_an_older_success(self):
        for obj, field, value in (
            (self.repository, "private", False), (self.repository, "visibility", "internal"),
            (self.repository, "full_name", "another/lab"), (self.repository, "default_branch", "other"),
            (self.run, "repository", dict(self.repository, id=123)),
            (self.run, "head_repository", dict(self.repository, full_name="fork/lab")),
            (self.run, "head_branch", "test"), (self.run, "path", ".github/workflows/other.yml"),
            (self.run, "event", "pull_request"), (self.run, "status", "in_progress"),
            (self.run, "conclusion", "cancelled"), (self.run, "conclusion", "failure"),
            (self.run, "run_attempt", 0), (self.run, "id", True), (self.run, "display_title", None),
            (self.run, "run_number", 4),
        ):
            with self.subTest(field=field, value=value), patch.dict(obj, {field: value}):
                self.rejected()
        self.assertEqual(set(self.calls), {BASE, RUNS + "1", OTHER_BRANCH})
        self.validate.assert_not_called()

    def test_only_one_unexpired_artifact_of_the_correct_attempt(self):
        for obj, field, value in (
            (self.origin, "id", 22), (self.origin, "repository_id", 2),
            (self.origin, "head_repository_id", 7), (self.origin, "head_branch", "fork"),
            (self.origin, "head_sha", SHA), (self.listing, "total_count", 2),
            (self.listing, "artifacts", [self.artifact] * 2), (self.listing, "artifacts", []),
            (self.artifact, "expired", True), (self.artifact, "id", "42/zip?other"),
            (self.artifact, "name", f"android-nightly-{SHA}-1"),
            (self.artifact, "name", f"android-nightly-{CONTROLLER}-2"),
            (self.artifact, "digest", None), (self.artifact, "size_in_bytes", gate.MAX_RESPONSE_BYTES + 1),
        ):
            with self.subTest(field=field, value=value), patch.dict(obj, {field: value}):
                self.rejected()
        self.assertNotIn(DOWNLOAD, self.calls)
        self.validate.assert_not_called()

    def test_archive_length_digest_and_single_regular_file(self):
        for change in (dict(digest="sha256:" + "0" * 64), dict(size_in_bytes=len(self.data) - 1),
                       dict(size_in_bytes=len(self.data) + 1)):
            with self.subTest(change=change), patch.dict(self.artifact, change):
                self.rejected()
        link = zipfile.ZipInfo("matrix.json")
        link.external_attr = (stat.S_IFLNK | 0o777) << 16
        for payload in (b"not zip", archive("{}", "../matrix.json"), archive("{}", link),
                        archive("{}", extra=True)):
            self.set_archive(payload)
            self.rejected()
        self.set_archive(archive('{"hello": "world"}'))
        with patch("release_gate.MAX_REPORT_BYTES", 8):
            self.rejected()
        self.validate.assert_not_called()

    def test_strict_report_json(self):
        for malformed in (b"[]", b'{"k":{"a":1,"a":2}}', b'{"k":1e999}', b'{"k":NaN}',
                          b'{"k":Infinity}', b'{"k":"\xff"}', b"{}{}"):
            self.set_archive(archive(malformed))
            with self.subTest(payload=malformed):
                self.rejected()
        self.validate.assert_not_called()

    def test_rerun_or_new_pending_nightly_invalidates_earlier_download(self):
        self.validate.side_effect = lambda *_: self.run.update(run_attempt=3)
        self.rejected()
        self.run["run_attempt"] = 2
        self.validate.side_effect = lambda *_: self.runs.insert(0, dict(self.run, run_number=8, status="queued"))
        self.rejected()
        self.assertEqual(self.calls.count(DOWNLOAD), 2)

    def test_no_gh_diagnostics_or_private_validator_errors_in_public_log(self):
        def fail(*_):
            print(REPO)
            raise SystemExit(ENV["GH_TOKEN"])
        self.validate.side_effect = fail
        self.rejected()
        self.validate.assert_called_once()
        for error in (subprocess.TimeoutExpired(REPO, 30), subprocess.CalledProcessError(1, REPO)):
            self.client.side_effect = error
            self.rejected()

    def test_valid_download_cannot_replace_device_evidence(self):
        self.validate.side_effect = validate_release
        self.rejected()
        self.validate.assert_called_once_with({"matrix": True}, SHA)


if __name__ == "__main__":
    unittest.main()
