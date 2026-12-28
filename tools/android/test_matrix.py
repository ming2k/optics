"""Exercise the lab and release evidence policy without ADB, an SDK or a Git clone."""

from contextlib import nullcontext
from copy import deepcopy
import io
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import zipfile

from check_sdk import MODULES
import evidence
import matrix
import qualify
import release_gate
from verify import ACTIVITY, CORE_TESTS, NATIVE_ACTIVITY, PACKAGE, UPPER_TESTS

SHA = "a" * 40
PHONES = {
    "first": ("PRIVATE_A", {"model": "Test A", "sdk": 33, "page_size": 4096}),
    "second": ("PRIVATE_B", {"model": "Test B", "sdk": 36, "page_size": 16384}),
}
GPU = {"first": "Mali-G610 MC2", "second": "Adreno (TM) 740"}
NATIVE = {"passed": sorted(CORE_TESTS | UPPER_TESTS),
          "libraries": {f"liboptics_{m}.so": str(i) * 64 for i, m in enumerate(MODULES)}}


def gpu(name, release=True):
    validation = "off" if release else "on"
    return f"{GPU[name]} (validation={validation}, headless=no, Vulkan=1.3.305, driver=0x1234)"


def budgets():
    return {name: {**info, "gpu": gpu(name), "display_period_ns": 16000000,
                   "limits": {"p95_ns": 16000000, "p99_ns": 32000000,
                              "peak_pss_kib": 20900, "growth_pss_kib": 300}}
            for name, (_, info) in PHONES.items()}


def sample(name, profile, release, soak):
    activity = ACTIVITY if profile == "ui" else NATIVE_ACTIVITY
    samples = []
    windows = []
    timing = None
    if soak:
        for t in range(0, soak + 1, 5):
            pss = 20900 if t < 60 else (20300 if t >= 1780 else 20000)
            samples.append({"seconds": t, "pss_kib": pss})
        if release:
            for i in range(31):
                tail = 32000000 if i == 15 else 16000000
                timing = {"display_period_ns": 16000000, "intervals_ns": [16000000] * 39 + [tail],
                          "p50": 16000000, "p95": 16000000, "p99": tail}
                windows.append({**timing, "seconds": round(4 + i * 1796 / 30, 2)})
    return {**PHONES[name][1], "gpu": gpu(name, release), "component": PACKAGE + "/" + activity,
            "services_and_injected_loss": profile == "ui" and not release,
            "pixels": True, "keyboard": True, "process_restart": True,
            "detachments": 10, "configurations": 21,
            "transitions": [{"from": i % 2 * 90, "to": (1 - i % 2) * 90,
                             "generation": 3 + 2 * i} for i in range(10)],
            "animation_samples": samples, "presentation_windows": windows, "presentation": timing}


class Matrix(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.report = self.root / "matrix.json"
        self.budget = self.root / "budgets.json"
        self.budget.write_text(json.dumps(budgets()), encoding="utf-8")
        self.settings = {"ANDROID_SERIAL": "unselected", "ANDROID_HOME": str(self.root),
                         "OPTICS_ANDROID_TEST_KEY": __file__, "OPTICS_ANDROID_VALIDATION_LAYER": __file__,
                         "OPTICS_ANDROID_BUDGETS": str(self.budget)}
        self.enter(patch.dict(os.environ, self.settings, clear=True))
        self.enter(patch("sys.stdout", new_callable=io.StringIO))
        self.enter(patch("lab.check_host"))
        self.enter(patch("lab.check_awake"))
        self.enter(patch("lab.discover", return_value=deepcopy(PHONES)))
        self.revision = self.enter(patch("qualify.revision", return_value={"commit": SHA, "dirty": False}))
        self.pin = self.enter(patch("qualify.pin_device"))
        self.enter(patch("qualify.run"))
        self.enter(patch("qualify.shell"))
        self.enter(patch("qualify.sign_debug", side_effect=self.sign))
        self.scripts = self.enter(patch("qualify.script", side_effect=self.script))
        self.sdk = self.enter(patch("qualify.build_sdk", side_effect=lambda root: root / "check-sdk"))
        self.stage = self.enter(patch("qualify.staged_sdk", return_value=nullcontext(self.root)))
        self.native = self.enter(patch("qualify.native_suite", return_value=NATIVE))
        self.visited = []

    def enter(self, context):
        mock = context.start()
        self.addCleanup(context.stop)
        return mock

    def sign(self, tools, key, unsigned, signed):
        self.assertEqual(key.read_bytes(), Path(__file__).read_bytes())
        signed.write_bytes(b"signed-" + unsigned.read_bytes())

    def script(self, command, *options, timeout):
        self.assertGreater(timeout, 0)
        if command == "build.py":
            out = options[0]
            profile = "canvas" if "--canvas" in options else "ui"
            if "--release" in options:
                path = out / "release" / profile / "optics-unsigned.apk"
            else:
                self.assertIn("--validation-layer", options)
                path = out / profile / "optics.apk"
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes((profile + path.name).encode())
            return
        self.assertEqual(command, "smoke.py")
        apk = options[options.index("--apk") + 1]
        report = options[options.index("--report") + 1]
        name, = [k for k, (serial, _) in PHONES.items() if serial == os.environ["ANDROID_SERIAL"]]
        profile = apk.parent.name
        release = "--require-validation" not in options
        self.assertEqual(release, apk.name == "optics-test-signed.apk")
        self.assertEqual("--services" in options, profile == "ui" and not release)
        soak = int(options[options.index("--soak-seconds") + 1]) if "--soak-seconds" in options else 0
        self.assertEqual("--frame-times" in options, release and soak > 0)
        self.assertGreater(timeout, soak)
        self.visited.append((name, profile, release, soak))
        record = sample(name, profile, release, soak)
        record["apk_sha256"] = qualify.digest(apk)
        report.write_text(json.dumps(record), encoding="utf-8")

    def invoke(self, mode):
        with patch("sys.argv", ["matrix.py", "--mode", mode, "--report", str(self.report)]):
            matrix.main()
        return json.loads(self.report.read_bytes())

    def test_build_once_pin_each_device_and_recheck_nightly(self):
        report = self.invoke("nightly")
        archive = io.BytesIO()
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as package:
            package.write(self.report, "matrix.json")
        downloaded = release_gate.read_report(archive.getvalue())
        evidence.validate_release(downloaded, SHA)
        self.assertEqual(downloaded, report)
        self.assertEqual(self.visited, [(name, profile, release, seconds)
                                        for name in PHONES for profile, release, seconds in (
                                            ("canvas", False, 0), ("ui", False, 60),
                                            ("canvas", True, 0), ("ui", True, 1800))])
        self.assertEqual(len([c for c in self.scripts.call_args_list if c.args[0] == "build.py"]), 4)
        self.sdk.assert_called_once()
        self.stage.assert_called_once()
        self.assertEqual(self.native.call_count, 2)
        self.assertEqual(self.native.call_args_list[0], self.native.call_args_list[1])
        self.assertFalse(self.sdk.call_args.args[0].exists())
        self.assertNotIn("PRIVATE", str(report))
        self.assertNotIn(str(self.root), str(report))
        self.assertEqual(os.environ["ANDROID_SERIAL"], "unselected")
        info = report["measurements"]["first"]
        self.assertEqual({k: info[k] for k in evidence.LIMITS}, budgets()["first"]["limits"])
        with patch("sys.stderr"), self.assertRaises(SystemExit):
            self.invoke("nightly")
        self.assertEqual(self.pin.call_count, 2)

    def test_short_and_calibration_runs_never_qualify_releases(self):
        self.budget.unlink()
        for mode in ("check", "calibrate"):
            report = self.invoke(mode)
            self.assertEqual(report["budgets"], {})
            self.assertEqual("p99_ns" in report["measurements"]["second"], mode == "calibrate")
            with self.assertRaises(SystemExit):
                evidence.validate_release(report, SHA)
            self.report.unlink()

    def test_no_report_on_disconnect_or_checkout_change(self):
        self.native.side_effect = [NATIVE, SystemExit("offline")]
        with self.assertRaisesRegex(SystemExit, "offline"):
            self.invoke("nightly")
        self.assertFalse(self.report.exists())
        self.assertEqual(os.environ["ANDROID_SERIAL"], "unselected")
        self.native.side_effect = None
        self.revision.side_effect = [self.revision.return_value, {"commit": SHA, "dirty": True}]
        with self.assertRaisesRegex(SystemExit, "checkout changed"):
            self.invoke("check")
        self.assertFalse(self.report.exists())

    def test_initial_dirty_source_missing_budgets_or_device_switch_stops_before_install(self):
        self.revision.return_value["dirty"] = True
        with self.assertRaisesRegex(SystemExit, "clean checkout"):
            self.invoke("check")
        self.revision.return_value["dirty"] = False
        for payload in ("{}", '{"first":{},"first":{}}', "bad"):
            self.budget.write_text(payload, encoding="utf-8")
            with self.assertRaises(SystemExit):
                self.invoke("nightly")
        self.sdk.assert_not_called()
        self.pin.side_effect = lambda: os.environ.update(ANDROID_SERIAL="wrong")
        with self.assertRaisesRegex(SystemExit, "changed after preflight"):
            self.invoke("check")
        self.native.assert_not_called()
        self.assertEqual(os.environ["ANDROID_SERIAL"], "unselected")
        self.assertFalse(self.report.exists())

    def test_nightly_fails_for_any_regression_or_stale_budget(self):
        for metric in sorted(evidence.LIMITS):
            limits = budgets()
            limits["second"]["limits"][metric] -= 1
            self.budget.write_text(json.dumps(limits), encoding="utf-8")
            with self.subTest(metric=metric), self.assertRaisesRegex(SystemExit, metric):
                self.invoke("nightly")
            self.assertFalse(self.report.exists())
        for field, value in (("gpu", "old driver"), ("display_period_ns", 8000000), ("sdk", 34),
                             ("page_size", 16384), ("model", "unknown"), ("limits", {"growth_pss_kib": -1})):
            limits = budgets()
            limits["first"][field] = value
            self.budget.write_text(json.dumps(limits), encoding="utf-8")
            with self.subTest(field=field), self.assertRaises(SystemExit):
                self.invoke("nightly")

    def test_release_rejects_drift_incomplete_data_and_edited_statistics(self):
        baseline = self.invoke("nightly")
        with self.assertRaises(SystemExit):
            evidence.validate_release(baseline, "b" * 40)
        for path, value in (
            ("source dirty", True), ("layer_sha256", "bad"), ("schema", 1), ("budgets", {}),
            ("measurements first p95_ns", 0), ("devices first native passed", ["wsi"]),
            ("devices first native libraries liboptics_gfx.so", "f" * 64),
            ("devices first runs canvas_release unsigned_sha256", "f" * 64),
            ("devices first runs ui_validation pixels", False),
            ("devices first runs ui_validation configurations", 60),
            ("devices first runs ui_validation animation_samples", []),
            ("devices second runs ui_release model", "wrong"),
            ("devices second runs ui_release presentation_windows", []),
            ("devices second runs ui_release presentation_windows 1 intervals_ns", [1] * 29),
            ("devices second runs ui_release presentation_windows 1 seconds", 125),
            ("devices second runs ui_release presentation_windows 1 display_period_ns", 8),
            ("devices second runs ui_release presentation_windows 15 p99", 16000000),
            ("devices second runs ui_release animation_samples 1 seconds", 40),
            ("devices second runs ui_release animation_samples 1 pss_kib", True),
            ("devices second runs ui_release animation_samples 360 seconds", 1799),
        ):
            report = deepcopy(baseline)
            node = report
            *parts, field = path.split()
            for part in parts:
                node = node[int(part) if part.isdecimal() else part]
            node[field] = value
            with self.subTest(path=path), self.assertRaises(SystemExit):
                evidence.validate_release(report, SHA)

    def test_gpu_families_api_and_page_sizes_are_observed_independently(self):
        report = self.invoke("calibrate")
        for key, value in (("sdk", 36), ("page_size", 16384), ("gpu", "Adreno 999"), ("gpu", "SwiftShader")):
            devices = deepcopy(report["devices"])
            for run in devices["first"]["runs"].values():
                run[key] = run[key].replace(GPU["first"], value) if key == "gpu" else value
            with self.subTest(key=key), self.assertRaises(SystemExit):
                evidence.evaluate(devices, {}, evidence.Policy("calibrate"))
            if key != "gpu":
                evidence.evaluate(devices, {}, evidence.Policy("check"))


if __name__ == "__main__":
    unittest.main()
