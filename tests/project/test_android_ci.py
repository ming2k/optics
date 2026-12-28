"""Keep the physical device isolated from PR jobs and private runner files out of artifacts."""

from pathlib import Path
import unittest

import yaml

WORKFLOWS = Path(__file__).resolve().parents[2] / ".github/workflows"
# BaseLoader keeps YAML 1.2 keys such as "on" as strings.
LANE = yaml.load((WORKFLOWS / "ci-android-device.yml").read_bytes(), Loader=yaml.BaseLoader)
JOB = LANE["jobs"]["device"]


class AndroidDeviceCI(unittest.TestCase):
    def test_runner_scope(self):
        self.assertEqual(set(LANE["on"]), {"push", "workflow_dispatch"})
        self.assertEqual(set(LANE["on"]["push"]["branches"]), {"main", "master"})
        self.assertEqual(LANE["permissions"], {"contents": "read"})
        self.assertNotIn("permissions", JOB)
        self.assertIn("optics-android", JOB["runs-on"])
        self.assertGreater(int(JOB["timeout-minutes"]), 0)
        self.assertEqual(LANE["concurrency"]["cancel-in-progress"], "false")
        # The whole condition matters. An extra OR would bypass both restrictions.
        self.assertEqual(" ".join(JOB["if"].split()),
                         "github.ref == format('refs/heads/{0}', github.event.repository.default_branch) && "
                         "(github.event_name == 'workflow_dispatch' || vars.OPTICS_ANDROID_DEVICE_CI == 'true')")
        for path in WORKFLOWS.glob("*.yml"):
            workflow = yaml.load(path.read_bytes(), Loader=yaml.BaseLoader)
            for name, job in workflow["jobs"].items():
                if "optics-android" in job.get("runs-on", []):
                    self.assertEqual((path.name, name), ("ci-android-device.yml", "device"))

    def test_only_completed_report_can_be_published(self):
        steps = JOB["steps"]
        checkout, = [s for s in steps if s.get("uses", "").startswith("actions/checkout@")]
        self.assertEqual(checkout["with"]["persist-credentials"], "false")
        self.assertNotIn("ref", checkout["with"])
        probe, = [s for s in steps if "tools/android/qualify.py" in s.get("run", "")]
        self.assertRegex(probe["run"], r"(?:^|\s)--require-clean(?:\s|$)")
        self.assertNotIn("continue-on-error", probe)
        upload, = [s for s in steps if s.get("uses", "").startswith("actions/upload-artifact@")]
        self.assertGreater(steps.index(upload), steps.index(probe))
        self.assertNotIn("if", upload)
        self.assertEqual(upload["with"]["path"], "${{ runner.temp }}/qualification.json")
        self.assertEqual(upload["with"]["if-no-files-found"], "error")


if __name__ == "__main__":
    unittest.main()
