"""Keep personal hardware and signing material outside public workflows."""

from pathlib import Path
import unittest

import yaml

ROOT = Path(__file__).resolve().parents[2]
WORKFLOWS = ROOT / ".github/workflows"


def load(path):
    # Preserve the literal "on" key and treat booleans consistently.
    return yaml.load(path.read_bytes(), Loader=yaml.BaseLoader)


class AndroidDeviceCI(unittest.TestCase):
    def test_macos_requires_fresh_manual_approval(self):
        workflow = load(WORKFLOWS / "ci-macos.yml")
        self.assertEqual(set(workflow["on"]), {"workflow_dispatch"})
        approval = workflow["on"]["workflow_dispatch"]["inputs"]["owner_approved"]
        self.assertEqual(approval["type"], "boolean")
        self.assertEqual(approval["required"], "true")
        self.assertEqual(approval["default"], "false")
        self.assertEqual(workflow["permissions"], {"contents": "read"})
        self.assertEqual(set(workflow["jobs"]), {"macos"})
        job = workflow["jobs"]["macos"]
        self.assertNotIn("permissions", job)
        self.assertEqual(job["runs-on"], "macos-26")
        self.assertEqual(" ".join(job["if"].split()),
                         "github.event_name == 'workflow_dispatch' && inputs.owner_approved && "
                         "github.run_attempt == '1'")

    def test_public_workflows_use_only_hosted_runners(self):
        self.assertFalse((WORKFLOWS / "ci-android-device.yml").exists())
        for path in WORKFLOWS.iterdir():
            if path.suffix not in (".yml", ".yaml"):
                continue
            if path.name == "ci-macos.yml":
                # Strictly checked by test_macos_requires_fresh_manual_approval.
                continue
            for name, job in load(path)["jobs"].items():
                with self.subTest(workflow=path.name, job=name):
                    # A self-hosted runner can also be selected by a custom
                    # label, group or matrix value without naming self-hosted.
                    runner = job["runs-on"]
                    if runner == "${{ matrix.runner }}":
                        matrix = job["strategy"]["matrix"]
                        if "runner" in matrix:
                            runners = matrix["runner"] + [row["runner"] for row in matrix.get("include", [])
                                                          if "runner" in row]
                        else:
                            runners = [row["runner"] for row in matrix["include"]]
                        self.assertTrue(runners)
                    else:
                        runners = [runner]
                    for target in runners:
                        self.assertIsInstance(target, str)
                        self.assertRegex(target, r"^(?:ubuntu-\d\d\.\d\d(?:-arm)?|windows-\d{4}|windows-11-arm)$")

    def test_lint_covers_workflows(self):
        steps = load(WORKFLOWS / "checks.yml")["jobs"]["workflow-lint"]["steps"]
        lint = [s for s in steps if s.get("uses", "").startswith("docker://rhysd/actionlint:")]
        args = [s["with"]["args"].split() for s in lint if "if" not in s and "continue-on-error" not in s]
        self.assertTrue(any(all(arg.startswith("-") for arg in call) for call in args))


if __name__ == "__main__":
    unittest.main()
