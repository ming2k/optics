"""Runner preflight tests. No SDK, signing material or real ADB traffic required."""

from io import StringIO
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import lab


class Runner(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.inventory = self.root / "devices.json"
        self.inventory.write_text('{"phone-a":"PRIVATE_A", "phone-b":"PRIVATE_B"}', encoding="utf-8")
        self.env = patch.dict(os.environ, ANDROID_HOME=str(self.root), ANDROID_SERIAL="UNSELECTED",
                              OPTICS_ANDROID_DEVICES=str(self.inventory))
        self.env.start()
        self.addCleanup(self.env.stop)


class Discovery(Runner):
    ANSWERS = {"get-state": "device", "shell getprop ro.kernel.qemu": "",
               "shell getprop ro.boot.qemu": "0", "shell getprop ro.hardware": "physical",
               "shell getprop ro.product.cpu.abilist": "arm64-v8a,armeabi-v7a",
               "shell uname -m": "aarch64", "shell getprop ro.product.model": "Test Phone",
               "shell getprop ro.build.version.sdk": "33", "shell getconf PAGE_SIZE": "4096",
               "shell dumpsys power": "Power Manager State\n  mWakefulness=Awake\n  mStayOn=true"}

    def setUp(self):
        super().setUp()
        self.answers = dict(self.ANSWERS)
        mock = patch("lab.subprocess.run", side_effect=self.adb)
        self.run = mock.start()
        self.addCleanup(mock.stop)

    def adb(self, command, **kwargs):
        binary, selector, serial, *args = command
        self.assertEqual(binary, self.root.resolve() / "platform-tools/adb")
        self.assertEqual(selector, "-s")
        self.assertIn(serial, ("PRIVATE_A", "PRIVATE_B"))
        self.assertTrue(kwargs["check"] and kwargs["timeout"] and kwargs["capture_output"])
        query = " ".join(args)
        replies = {"get-serialno": serial, **self.answers}
        if serial == "PRIVATE_B":
            replies.update({"shell getconf PAGE_SIZE": "16384", "shell getprop ro.build.version.sdk": "36"})
        return subprocess.CompletedProcess(command, 0, replies[query] + "\n")

    def test_only_assigned_serials_and_read_only_queries(self):
        self.assertEqual(lab.discover(), {
            "phone-a": ("PRIVATE_A", {"model": "Test Phone", "sdk": 33, "page_size": 4096}),
            "phone-b": ("PRIVATE_B", {"model": "Test Phone", "sdk": 36, "page_size": 16384})})
        self.assertEqual(os.environ["ANDROID_SERIAL"], "UNSELECTED")

    def test_reject_entire_bad_inventory_before_querying(self):
        for invalid in ("", "not JSON", "[]", "{}", "null", '{"bad_label":"X"}',
                        '{"' + "a" * 41 + '":"X"}', '{"phone-a":"X","phone-a":"Y"}',
                        '{"phone-a":"X","phone-b":"X"}', '{"phone-a":"X","phone-b":""}',
                        '{"a":"unknown"}', '{"a":"one two"}', '{"a":"one,two"}', '{"a":"-d"}',
                        '{"a":"emulator-5554"}', '{"a":["one","two"]}', '{"serial":"serial"}'):
            self.inventory.write_text(invalid, encoding="utf-8")
            with self.subTest(invalid=invalid), self.assertRaises(SystemExit):
                lab.discover()
        for path in ("", "devices.json", str(lab.ROOT / "meson.build")):
            with patch.dict(os.environ, OPTICS_ANDROID_DEVICES=path), self.assertRaises(SystemExit):
                lab.discover()
        del os.environ["OPTICS_ANDROID_DEVICES"]
        with self.assertRaises(SystemExit):
            lab.discover()
        self.run.assert_not_called()

    def test_wrong_target_or_transport_failure_stops_without_leaking_serial(self):
        for key, value in (("get-state", "offline"), ("get-state", "unauthorized"),
                           ("get-serialno", "PRIVATE_B"), ("get-serialno", "PRIVATE_A\nPRIVATE_B")):
            self.answers = {**self.ANSWERS, key: value}
            with self.subTest(value=value), self.assertRaises(SystemExit) as outcome:
                lab.discover()
            self.assertNotIn("PRIVATE", str(outcome.exception))
        self.assertTrue(all("shell" not in c.args[0] for c in self.run.call_args_list))
        for error in (subprocess.CalledProcessError(1, "PRIVATE_A"), subprocess.TimeoutExpired("PRIVATE_A", 1),
                      FileNotFoundError("PRIVATE_A")):
            self.run.side_effect = error
            with self.assertRaisesRegex(SystemExit, "phone-a") as outcome:
                lab.discover()
            self.assertNotIn("PRIVATE", str(outcome.exception))

    def test_reject_emulated_unsupported_and_incomplete_device_evidence(self):
        for key, value in (("getprop ro.kernel.qemu", "1"), ("getprop ro.boot.qemu", "1"),
                           ("getprop ro.hardware", "ranchu"), ("uname -m", "x86_64"),
                           ("getprop ro.product.cpu.abilist", "x86_64,arm64-v8a"),
                           ("getprop ro.product.cpu.abilist", "armeabi-v7a"),
                           ("getprop ro.product.model", ""), ("getprop ro.product.model", "bad\nmodel"),
                           ("getprop ro.build.version.sdk", "32"), ("getprop ro.build.version.sdk", "NaN"),
                           ("getconf PAGE_SIZE", "8192"), ("dumpsys power", "mWakefulness=Asleep"),
                           ("dumpsys power", "mWakefulness=Dozing")):
            self.answers = {**self.ANSWERS, "shell " + key: value}
            with self.subTest(key=key, value=value), self.assertRaises(SystemExit):
                lab.discover()

    @patch("lab.check_host")
    @patch("sys.stdout", new_callable=StringIO)
    def test_cli_prints_only_a_count(self, out, host):
        with patch("sys.argv", ["lab.py"]):
            lab.main()
        host.assert_called_once()
        self.assertIn("2 selected", out.getvalue())
        for private in ("PRIVATE", "phone-a", "Test Phone", self.root.name):
            self.assertNotIn(private, out.getvalue())


@patch("lab.sys.platform", "linux")
@patch("lab.platform.machine", return_value="x86_64")
class Host(Runner):
    def setUp(self):
        super().setUp()
        for relative in ("platform-tools/adb", "build-tools/36.0.0/dexdump", "test.key", "layer.so"):
            path = self.root / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(b"fixture")
            path.chmod(0o700)
        os.environ.update(OPTICS_ANDROID_TEST_KEY=str(self.root / "test.key"),
                          OPTICS_ANDROID_VALIDATION_LAYER=str(self.root / "layer.so"))
        self.properties = self.root / "source.properties"
        self.properties.write_text("Pkg.Revision = 29.0.14206865", encoding="utf-8")
        self.versions = {"meson": "1.8.0", "java": "openjdk 17.0.2", "javac": "javac 21",
                         "python": f"android_ndk = '{self.root.as_posix()}'"}
        for name in ("_run", "verify_layer", "verify_elf", "verify_imports"):
            mock = patch.object(lab, name)
            setattr(self, name, mock.start())
            self.addCleanup(mock.stop)
        self._run.side_effect = self.tool

    def tool(self, step, binary, *args):
        if any(str(arg).endswith("cross.py") for arg in args):
            return self.versions["python"]
        return self.versions.get(binary, "")

    def test_host_only_checks_layer_and_signs_without_device_or_key_generation(self, _machine):
        with patch("sys.argv", ["lab.py", "--host-only"]), patch("lab.discover") as discover, patch("sys.stdout"):
            lab.main()
        discover.assert_not_called()
        self.verify_elf.assert_called_once()
        self.verify_layer.assert_called_once_with("", b"fixture")
        self.verify_imports.assert_called_once()
        commands = [c.args[1:] for c in self._run.call_args_list]
        self.assertEqual([cmd[1] for cmd in commands if Path(cmd[0]).name == "apksigner"], ["sign", "verify"])
        self.assertTrue(all("-genkeypair" not in cmd and Path(cmd[0]).name != "adb" for cmd in commands))

    def test_fail_on_wrong_versions_missing_key_or_unusable_signer(self, _machine):
        for tool, version in (("meson", "1.7.9"), ("java", "openjdk 11"), ("javac", "javac 16")):
            with self.subTest(tool=tool), patch.dict(self.versions, {tool: version}), self.assertRaises(SystemExit):
                lab.check_host()
        with patch.dict(os.environ, OPTICS_ANDROID_TEST_KEY=""), self.assertRaises(SystemExit):
            lab.check_host()
        with patch.dict(os.environ, OPTICS_ANDROID_VALIDATION_LAYER=""), self.assertRaises(SystemExit):
            lab.check_host()
        with patch("lab.verify_imports", side_effect=SystemExit("private link command")):
            with self.assertRaisesRegex(SystemExit, "Android API 33"):
                lab.check_host()

        def broken(step, *command):
            if "sign" in command:
                raise SystemExit("signing failed")
            return self.tool(step, *command)

        self._run.side_effect = broken
        with self.assertRaisesRegex(SystemExit, "signing failed"):
            lab.check_host()
        self.properties.write_text("Pkg.Revision = 28.2.13676358", encoding="utf-8")
        with self.assertRaisesRegex(SystemExit, "r29"):
            lab.check_host()
