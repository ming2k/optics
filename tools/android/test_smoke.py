"""Host checks for the Android lifecycle and presentation probes."""

import unittest
from unittest.mock import patch

import smoke
from smoke import ACTIVITY, PACKAGE, frame_history, sample_intervals


ATTACH = "surface attached generation=1 extent=1080x2400 rotation=0 scale=2.750\n"
FIRST = ATTACH + "first present generation=1\n"
DETACHED = FIRST + "surface detached generation=1\n"
NEXT = "surface attached generation=2 extent=1080x2400 rotation=90 scale=2.750\n"
RESUMED = DETACHED + NEXT + "first present generation=2\n"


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


if __name__ == "__main__":
    unittest.main()
