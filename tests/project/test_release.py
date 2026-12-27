"""Run the release workflow shell steps against local GitHub fixtures."""

import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

import yaml

ROOT = Path(__file__).resolve().parents[2]
JOBS = yaml.safe_load((ROOT / ".github/workflows/release.yml").read_text())["jobs"]
TAG = "v1.2.3"
FILE = "optics-1.2.3.tar.xz"
NOTES = "## [1.2.3] - 2026-12-27\n- Read [guide](docs/guide.md).\n"

# No token or real repository is available to the subprocess.
FIXTURE = r"""
gh() {
    case "$*" in
        *collaborators*)
            if [[ $FAULT == permission ]]; then echo '{"role_name":"write"}'; else echo '{"role_name":"admin"}'; fi ;;
        *git/ref/tags*)
            if [[ $FAULT == lightweight ]]; then
                echo '{"object":{"type":"commit","sha":"tested"}}'
            elif [[ $* == *--jq* ]]; then
                if [[ $FAULT == moved && -d uploaded ]]; then echo changed; else echo original; fi
            else
                echo '{"object":{"type":"tag","sha":"original"}}'
            fi ;;
        *git/tags*) echo '{"tag":"v1.2.3","object":{"type":"commit","sha":"tested"}}' ;;
        *actions/workflows*)
            if [[ $FAULT == ci && $* == *ci-cross* ]]; then echo '{"workflow_runs":[]}'; else
                echo '{"workflow_runs":[{"head_sha":"tested","status":"completed","conclusion":"success"}]}'
            fi ;;
        *--paginate*)
            if [[ $FAULT == duplicate ]]; then echo '[[{"tag_name":"v1.2.3"}]]'; else echo '[[]]'; fi ;;
        *draft=true*) echo '{"id":42,"draft":true}' ;;
        *assets/1*) cat candidate/*.xz; if [[ $FAULT == corrupt ]]; then echo extra; fi ;;
        *assets/2*) cat candidate/*.sha256sum ;;
        *PATCH*) touch published; echo '{"draft":false,"html_url":"https://example.invalid"}' ;;
        *releases/42)
            if [[ $FAULT == replaced ]]; then echo '{}'; else
                echo '{"draft":true,"tag_name":"v1.2.3","assets":[{"id":1},{"id":2}]}'
            fi ;;
        *) return 1 ;;
    esac
}
curl() {
    local file=${!#}
    if [[ $file == *uploads.github.com* ]]; then
        [[ $FAULT != upload ]] || return 1
        local id=1
        [[ $file != *.sha256sum ]] || id=2
        printf '{"state":"uploaded","name":"%s","id":%s}' "${file##*=}" "$id"
    else
        [[ -f published ]] || return 1
        cp "candidate/${file##*/}" public/
        if [[ $FAULT == public ]]; then echo corrupt >> "public/${file##*/}"; fi
    fi
}
"""


class Release(unittest.TestCase):
    def test_changelog(self):
        for text in [NOTES + "## [1.2.2] - 2026-12-26\nold", NOTES * 2, "",
                     NOTES.split("- Read")[0], NOTES.replace("12-27", "02-31")]:
            result = subprocess.run(
                [sys.executable, ROOT / "tools/ci/release-notes.py", TAG, "https://example.invalid"],
                input=text, text=True, capture_output=True, timeout=10)
            if "old" in text:
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout, "- Read [guide](https://example.invalid/blob/v1.2.3/docs/guide.md).\n")
            else:
                self.assertNotEqual(result.returncode, 0)

    def test_publication(self):
        script = JOBS["qualify"]["steps"][0]["run"] + "\n" + JOBS["publish"]["steps"][-1]["run"]
        for fault in ["", "permission", "lightweight", "ci", "duplicate", "corrupt",
                      "replaced", "upload", "moved", "digest", "notes", "public"]:
            with self.subTest(fault=fault), tempfile.TemporaryDirectory() as directory:
                candidate = Path(directory, "candidate")
                candidate.mkdir()
                digest = hashlib.sha256(b"source").hexdigest()
                (candidate / FILE).write_bytes(b"source")
                (candidate / (FILE + ".sha256sum")).write_text(f"{digest}  {FILE}\n")
                (candidate / "notes.md").write_text(NOTES)
                env = dict(PATH=os.defpath, FAULT=fault, GITHUB_REPOSITORY="example/test",
                           GITHUB_REF_NAME=TAG, GITHUB_ACTOR="maintainer", GITHUB_OUTPUT="outputs",
                           GITHUB_SHA="tested", GITHUB_RUN_ID="123", GITHUB_SERVER_URL="https://example.invalid",
                           TAG_OBJECT="original", GH_TOKEN="fixture", DIGEST="0"*64 if fault == "digest" else digest,
                           NOTES_DIGEST="0"*64 if fault == "notes" else hashlib.sha256(NOTES.encode()).hexdigest())
                result = subprocess.run(["bash", "-c", FIXTURE + script], cwd=directory,
                                        env=env, capture_output=True, text=True, timeout=15)
                self.assertEqual(result.returncode == 0, not fault, result.stdout + result.stderr)
                self.assertEqual(Path(directory, "published").exists(), fault in ("", "public"))


if __name__ == "__main__":
    unittest.main()
