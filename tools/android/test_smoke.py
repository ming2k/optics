"""Host checks for the Android lifecycle and presentation probes."""

from contextlib import ExitStack
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import Mock, patch

import smoke
from smoke import ACTIVITY, PACKAGE, frame_history, sample_intervals


ATTACH = "surface attached generation=1 extent=1080x2400 rotation=0 scale=2.750\n"
FIRST = ATTACH + "first present generation=1\n"
DETACHED = FIRST + "surface detached generation=1\n"
NEXT = "surface attached generation=2 extent=1080x2400 rotation=90 scale=2.750\n"
RESUMED = DETACHED + NEXT + "first present generation=2\n"
COMPONENT = PACKAGE + "/" + ACTIVITY
STEADY = smoke.Surface(1, 0, 2.75)


class Lifecycle(unittest.TestCase):
    def test_latest_surface_needs_its_own_present(self):
        self.assertEqual(smoke.presented_surface(FIRST), (1, 0, 2.75))
        for output in ("", ATTACH, DETACHED, DETACHED + NEXT, FIRST + NEXT):
            self.assertIsNone(smoke.presented_surface(output))
        self.assertEqual(smoke.presented_surface(RESUMED), (2, 90, 2.75))
        # A configuration superseded during rotation need not present.
        self.assertEqual(smoke.presented_surface(ATTACH + NEXT + "first present generation=2"),
                         (2, 90, 2.75))

    def test_reject_stale_or_malformed_lifetimes(self):
        for output in (RESUMED.replace("generation=2", "generation=3"),
                       FIRST + "first present generation=1",
                       DETACHED + "first present generation=1",
                       DETACHED + NEXT + "first present generation=1",
                       FIRST.replace("1080x", "0x"), FIRST.replace("2.750", "0.000"),
                       FIRST.replace("rotation=0", "rotation=45")):
            with self.subTest(log=output), self.assertRaises(SystemExit):
                smoke.presented_surface(output)

    @patch("smoke.time.sleep")
    @patch("smoke.log")
    def test_resume_requires_later_generation_and_expected_orientation(self, log, _sleep):
        log.side_effect = [FIRST, RESUMED.replace("rotation=90", "rotation=0"), RESUMED]
        self.assertEqual(smoke.wait_present("1", after=1, expected=90), (2, 90, 2.75))
        log.side_effect = None
        log.return_value = RESUMED
        with self.assertRaises(SystemExit):
            smoke.wait_present("1", after=2)

    @patch("smoke.log")
    def test_display_reconfiguration_is_distinct_from_a_second_request(self, log):
        log.return_value = RESUMED + "demo rotation requested count=1\n"
        self.assertEqual(smoke.wait_present("1", after=1, expected=90, requests=1), (2, 90, 2.75))
        log.return_value += NEXT.replace("=2 ", "=3 ").replace("rotation=90", "rotation=0")
        log.return_value += "first present generation=3\n"
        self.assertEqual(smoke.wait_present("1", requests=1), (3, 0, 2.75))
        log.return_value += "demo rotation requested count=2\n"
        with self.assertRaisesRegex(SystemExit, "rotation requests"):
            smoke.wait_present("1", requests=1)

    @patch("smoke.time.sleep")
    @patch("smoke.shell", return_value="other.package/Activity")
    def test_no_input_after_focus_loss(self, shell, _sleep):
        with self.assertRaises(SystemExit):
            smoke.home("1")
        for call in shell.call_args_list:
            self.assertNotIn("input", call.args)

    @patch("smoke.shell")
    def test_injected_device_loss_never_masks_another_error(self, shell):
        expected = ("I/Optics (9): device created: a\n"
                    "E/Optics (9): present failed (OPTICS_GFX_ERROR_DEVICE_LOST)\n"
                    "I/Optics (9): device created: b\n")
        shell.return_value = expected
        self.assertEqual(smoke.log("9", injected=True), expected)
        for text in (expected + "E/vulkan (9): validation message", expected + expected,
                     expected.replace("DEVICE_LOST", "BACKEND_FAILURE")):
            shell.return_value = text
            with self.assertRaises(SystemExit):
                smoke.log("9", injected=True)

    @patch("smoke.uuid.uuid4")
    @patch("smoke.shell")
    def test_soak_requires_overlapping_checkpoints_even_for_a_quiet_app(self, shell, uuid):
        old, new = "a" * 32, "b" * 32
        previous = f"1760000000.012345 I/OpticsSoak( 1234): {old}"
        latest = f"         1760000005.000006 I/OpticsSoak(31415): {new}"
        uuid.return_value.hex = old
        shell.side_effect = ["", "9", FIRST, previous]
        cursor = smoke.check_soak_log("9", STEADY)
        self.assertEqual(cursor, ("1760000000.012345", old))
        uuid.return_value.hex = new
        # No original surface records remain in the quiet app's log.
        shell.side_effect = ["", "9", "", previous + "\n" + latest]
        self.assertEqual(smoke.check_soak_log("9", STEADY, cursor), ("1760000005.000006", new))
        app, markers = shell.call_args_list[-2:]
        self.assertIn("--pid=9", app.args)
        self.assertEqual(app.args[app.args.index("-T") + 1], cursor[0])
        self.assertIn("OpticsSoak:I", markers.args)
        self.assertIn(f"'{old}|{new}'", markers.args)
        for incomplete in ("", latest, previous, latest + "\n" + previous,
                           previous + "\n" + latest.replace("00005.", "00000.")):
            shell.side_effect = ["", "9", "", incomplete]
            with self.subTest(history=incomplete), self.assertRaisesRegex(SystemExit, "logcat history"):
                smoke.check_soak_log("9", STEADY, cursor)

    @patch("smoke.shell")
    def test_soak_rejects_any_error_or_reconfiguration_in_the_increment(self, shell):
        shell.side_effect = ["", "9", RESUMED]
        with self.assertRaisesRegex(SystemExit, "changed before"):
            smoke.check_soak_log("9", STEADY)
        for entry in ("E/vulkan (9): invalid", "F/Optics (9): fatal", "device created: gpu",
                      NEXT, "surface detached generation=1", "first present generation=1"):
            shell.side_effect = ["", "9", entry]
            with self.subTest(entry=entry), self.assertRaises(SystemExit):
                smoke.check_soak_log("9", STEADY, ("1760000000.123456", "a" * 32))
        shell.side_effect = ["", "10"]
        with self.assertRaisesRegex(SystemExit, "process changed"):
            smoke.check_soak_log("9", STEADY, ("1760000000.123456", "a" * 32))

    @patch("smoke.log", return_value="validation=on\nvalidation=on")
    @patch("smoke.subprocess.check_output")
    def test_instrumentation_binds_log_to_its_own_process(self, output, log):
        result = "INSTRUMENTATION_RESULT: stream=OPTICS_CHECKS_OK pid=42\nINSTRUMENTATION_CODE: -1\n"
        output.return_value = result
        smoke.services(True)
        log.assert_called_once_with("42", injected=True)
        for malformed in (result.replace("-1", "0"), result.replace("pid=42", ""),
                          result + result, "INSTRUMENTATION_FAILED\n" + result):
            output.return_value = malformed
            with self.assertRaises(SystemExit):
                smoke.services(True)


class Presentation(unittest.TestCase):
    def test_actual_times_exclude_unfilled_slots_and_pending_fences(self):
        self.assertEqual(frame_history(
            "80\n0 0 0\n11 100 12\n13 180 14\n15 9223372036854775807 16\n"),
            (80, [100, 180]))

    def test_reject_invalid_samples(self):
        for dump in ("", "80", "80\n0 0 0", "80\n1 2", "80\n1 3 2\n4 3 5",
                     "80\n1 100 2\n0 -1 0\n3 180 4", "80\n1 2 3\n\n1 2 3"):
            with self.subTest(dump=dump), self.assertRaises(SystemExit):
                frame_history(dump)

    @patch("smoke.time.sleep")
    @patch("smoke.focused")
    @patch("smoke.shell")
    def test_only_fresh_intervals_of_one_buffer_layer(self, shell, _focus, _sleep):
        component = PACKAGE + "/" + ACTIVITY
        listing = (f"RequestedLayerState{{abc {component}#3 parentId=1}}\n"
                   f"RequestedLayerState{{{component}#4 parentId=3}}")
        old = "8\n0 100 1\n"
        fresh = "".join(f"0 {200 + i * 8} 1\n" for i in range(32))
        shell.side_effect = [listing, old, old + fresh]
        result = sample_intervals(component)
        self.assertEqual(shell.call_args.args[-1], component + "#4")
        self.assertEqual(result["intervals_ns"], [8] * 31)
        self.assertEqual(result["p95"], 8)
        for replies in ([listing, old, old], [listing + "\n" + component + "#7"]):
            shell.side_effect = replies
            with self.assertRaises(SystemExit):
                sample_intervals(component)

    @patch("smoke.time.sleep")
    @patch("smoke.focused")
    @patch("smoke.shell")
    def test_no_reuse_of_frames_after_history_reset_or_layer_replacement(self, shell, _focus, _sleep):
        layer = COMPONENT + "#4"
        cursor = smoke.PresentationCursor(layer, 100)
        for replies in ([COMPONENT + "#5"], [layer, "8\n0 99 1"]):
            shell.side_effect = replies
            with self.assertRaises(SystemExit):
                sample_intervals(COMPONENT, cursor=cursor)
        self.assertEqual(cursor, smoke.PresentationCursor(layer, 100))


class Soak(unittest.TestCase):
    """A simulated device clock and rolling frame histories, without Pillow or adb."""

    def setUp(self):
        self.now = 100.0
        self.reads = []
        self.memory = "TOTAL PSS: 12345"
        stack = ExitStack()
        self.addCleanup(stack.close)
        stack.enter_context(patch("builtins.print"))
        stack.enter_context(patch("smoke.focused"))
        stack.enter_context(patch("smoke.log", side_effect=lambda _, since=None: "" if since else FIRST))
        self.markers = []
        stack.enter_context(patch("smoke.check_pixels", side_effect=self.pixel))
        self.shell = stack.enter_context(patch("smoke.shell", side_effect=self.device))
        clock = stack.enter_context(patch("smoke.time"))
        clock.monotonic.side_effect = lambda: self.now
        clock.sleep.side_effect = self.sleep
        pil = Mock()
        stack.enter_context(patch.dict("sys.modules", PIL=pil))
        self.bounds = pil.ImageChops.difference.return_value.getbbox
        self.bounds.return_value = (1, 2, 3, 4)

    def sleep(self, seconds):
        self.assertGreaterEqual(seconds, 0)
        self.now += seconds

    def pixel(self, scale):
        self.assertEqual(len(self.reads) % 2, 0, "screenshot during timing window")
        return object()

    def device(self, *args):
        if args[0] == "log":
            self.assertEqual(len(self.reads) % 2, 0, "log probe during timing window")
            self.markers.append(f"{1760000000 + len(self.markers)}.000123 I/OpticsSoak( 2345): {args[-1]}")
            return ""
        if args[0] == "logcat":
            # Model a small rolling buffer that only retains the latest pair.
            ids = args[args.index("-e") + 1]
            count = 2 if "|" in ids else 1
            return "\n".join(self.markers[-count:])
        if args == ("dumpsys", "meminfo", "9"):
            self.assertEqual(len(self.reads) % 2, 0, "PSS query during timing window")
            return self.memory
        if args == ("dumpsys SurfaceFlinger --list | grep -F '" + COMPONENT + "'",):
            return COMPONENT + "#4"
        self.assertEqual(args, ("dumpsys", "SurfaceFlinger", "--latency", COMPONENT + "#4"))
        # Leave a large gap before each window. Its baseline and the gap
        # must never be counted, even though all timestamps are increasing.
        number = len(self.reads) // 2 + 1
        self.reads.append(self.now)
        base = 100000 * number
        period = 7 + number
        dump = f"{period}\n0 {base} 1\n"
        if len(self.reads) % 2 == 0:
            dump += "".join(f"0 {base + 8000 + i * period} 1\n" for i in range(31))
        return dump

    def test_separate_windows_cover_the_whole_soak_without_cross_window_gaps(self):
        samples, windows = smoke.sample_animation("9", STEADY, 154, component=COMPONENT)
        self.assertEqual([w["seconds"] for w in windows], [4, 54, 104, 154])
        self.assertEqual(self.reads, [100, 104, 150, 154, 200, 204, 250, 254])
        for period, window in enumerate(windows, 8):
            self.assertEqual(window["display_period_ns"], period)
            self.assertEqual(window["intervals_ns"], [period] * 30)
            for rank in ("p50", "p95", "p99"):
                self.assertEqual(window[rank], period)
        self.assertEqual(samples[0]["seconds"], 0)
        self.assertEqual(samples[-1]["seconds"], 154)
        self.assertTrue(all(s["pss_kib"] == 12345 for s in samples))
        self.assertEqual(self.bounds.call_count, len(samples) - 1)
        self.assertTrue(all(0 < b["seconds"] - a["seconds"] <= 5
                            for a, b in zip(samples, samples[1:])))

    def test_short_qualification_still_gets_independent_windows(self):
        samples, windows = smoke.sample_animation("9", STEADY, 5, component=COMPONENT)
        self.assertEqual([w["seconds"] for w in windows], [4, 8, 12])
        self.assertEqual([s["seconds"] for s in samples], [0, 4, 8, 12])
        self.assertEqual(smoke.presentation_window_count(120), 3)
        self.assertEqual(smoke.presentation_window_count(121), 4)
        self.assertEqual(smoke.presentation_window_count(3600), 61)

    def test_final_timing_window_is_covered_by_log_checks(self):
        def app_log(pid, *, since=None):
            if not since:
                return FIRST
            return "surface detached generation=1" if len(self.reads) == 6 else ""

        with patch("smoke.log", side_effect=app_log), self.assertRaisesRegex(SystemExit, "surface change"):
            smoke.sample_animation("9", STEADY, 5, component=COMPONENT)

    def test_host_and_device_overhead_does_not_accumulate_across_an_hour(self):
        def capture(scale):
            self.sleep(0.7)
            return self.pixel(scale)

        def command(*args):
            self.sleep(0.15)
            return self.device(*args)

        self.shell.side_effect = command
        with patch("smoke.check_pixels", side_effect=capture):
            samples, windows = smoke.sample_animation("9", STEADY, 3600, component=COMPONENT)
        self.assertEqual(len(windows), 61)
        self.assertGreater(len(samples), 500)
        for i, window in enumerate(windows):
            expected = 4 + (3600 - 4) * i / 60
            self.assertLessEqual(expected, window["seconds"])
            self.assertLess(window["seconds"], expected + 2)
        self.assertLessEqual(windows[-1]["seconds"], samples[-1]["seconds"])
        self.assertLess(samples[-1]["seconds"], 3603)

    def test_unresponsive_device_or_missing_evidence_never_completes_soak(self):
        for invalid in ("missing", "TOTAL PSS: 0"):
            self.memory = invalid
            with self.assertRaisesRegex(SystemExit, "memory"):
                smoke.sample_animation("9", STEADY, 10, component=COMPONENT)
        self.memory = "TOTAL PSS: 12345"
        self.bounds.return_value = None
        with self.assertRaisesRegex(SystemExit, "stopped"):
            smoke.sample_animation("9", STEADY, 10, component=COMPONENT)
        self.bounds.return_value = (1, 2, 3, 4)
        with patch("smoke.time.sleep", side_effect=lambda _: self.sleep(40)):
            with self.assertRaisesRegex(SystemExit, "timed out"):
                smoke.sample_animation("9", STEADY, 120, component=COMPONENT)
        with patch("smoke.time.sleep", return_value=None):
            with self.assertRaisesRegex(SystemExit, "Incomplete"):
                smoke.sample_animation("9", STEADY, 10)
        self.shell.side_effect = subprocess.TimeoutExpired("dumpsys", 15)
        with self.assertRaises(subprocess.TimeoutExpired):
            smoke.sample_animation("9", STEADY, 120, component=COMPONENT)

    @patch("smoke.pin_device")
    @patch("smoke.installed_digest", return_value="a" * 64)
    @patch("smoke.device_info", return_value="test (validation=off)")
    @patch("smoke.home", return_value=1)
    @patch("smoke.wait_present", return_value=smoke.Surface(1, 0, 2.75))
    def test_report_keeps_single_probe_modes_and_the_final_window(self, *_mocks):
        def command(*args):
            if args[0] in ("cmd", "am", "pidof", "input", "getprop", "getconf"):
                return {"cmd": COMPONENT, "pidof": "9"}.get(args[0], "1")
            return self.device(*args)

        self.shell.side_effect = command
        for soak, frames in ((True, False), (False, True), (True, True)):
            self.reads.clear()
            with self.subTest(soak=soak, frames=frames), tempfile.TemporaryDirectory() as tmp:
                report = Path(tmp) / "smoke.json"
                args = ["smoke.py", "--cycles", "1", "--report", str(report)]
                if soak:
                    args.extend(["--pixels", "--soak-seconds", "60"])
                if frames:
                    args.append("--frame-times")
                with patch("sys.argv", args):
                    smoke.main()
                data = json.loads(report.read_bytes())
                self.assertEqual(bool(data["animation_samples"]), soak)
                self.assertEqual(bool(data["presentation"]), frames)
                self.assertEqual(len(self.reads), 6 if soak and frames else 2 if frames else 0)
                windows = data["presentation_windows"]
                if soak and frames:
                    self.assertEqual([w["seconds"] for w in windows], [4, 32, 60])
                    self.assertEqual(data["presentation"],
                                     {k: v for k, v in windows[-1].items() if k != "seconds"})
                else:
                    self.assertEqual(windows, [])


if __name__ == "__main__":
    unittest.main()
