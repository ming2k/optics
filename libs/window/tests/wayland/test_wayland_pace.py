"""Offline fixtures for the Wayland pacing diagnostic. No GPU or display needed."""

from contextlib import redirect_stderr, suppress
import gzip
import io
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time
from types import SimpleNamespace
import unittest
from unittest.mock import patch

TOOLS = Path(__file__).resolve().parents[4] / "tools"
PROBES = TOOLS / "probes"
sys.path[:0] = [str(PROBES), str(TOOLS / "ci")]

import capture_wayland_pace as collector
import wayland
from analyze_wayland_pace import HEADER, SECOND, STALL_NS, analyze, statistics_ns

START = HEADER + "1\n"


# Run a single bounded writer fixture with the requested SIGTERM behavior.
WRITER = r"""
import os, signal, socket, sys

signal.alarm(12)
sock = socket.socket(fileno=int(os.environ["OPTICS_TRACE_PACE_FD"]))

def finish(*_):
    sock.send(b"main time_ns=2 pulse=1 acquire begin=1 ordinal=2\n")
    sys.exit(0)

signal.signal(signal.SIGTERM, {
    "default": signal.SIG_DFL, "graceful": finish, "ignore": signal.SIG_IGN,
}[sys.argv[1]])
sock.send(sys.argv[2].encode())
sock.send(b"main time_ns=1 pulse=1 acquire begin=1 ordinal=1\n")
signal.pause()
"""


def writer(mode):
    return [sys.executable, "-B", "-c", WRITER, mode, START]


class Capture(unittest.TestCase):
    def setUp(self):
        self.output = Path(self.enterContext(tempfile.TemporaryDirectory())) / "trace.live"

    def check_failure(self, command, status, message):
        with redirect_stderr(io.StringIO()) as err:
            self.assertEqual(collector.capture(self.output, command, duration=5), status)
        self.assertIn(message, err.getvalue())

    def test_missing_binary_removes_output(self):
        self.check_failure([self.output.with_name("missing")], 127, "Failed to launch")
        self.assertFalse(self.output.exists())

    def test_existing_output_is_preserved(self):
        self.output.write_bytes(b"preserve")
        self.check_failure([sys.executable, "-c", "pass"], 1, "already exists")
        self.assertEqual(self.output.read_bytes(), b"preserve")

    def test_missing_header_fails_after_clean_exit(self):
        self.check_failure([sys.executable, "-c", "pass"], 1, "pacing header")

    def first_sample(self):
        return self.output.exists() and b"ordinal=1" in self.output.read_bytes()

    def bounded_capture(self, mode, expected):
        # Don't charge interpreter startup to the short capture duration.
        start = time.monotonic()

        def clock():
            now = time.monotonic()
            return start if now - start < 5 and not self.first_sample() else now

        with patch.object(collector, "monotonic", clock):
            status = collector.capture(self.output, writer(mode), duration=0.1, grace=0.5)
        self.assertEqual(status, expected)
        self.assertTrue(self.first_sample())
        self.assertTrue(self.output.read_text().startswith(START))

    def test_duration_default_termination(self):
        self.bounded_capture("default", 0)

    def test_duration_graceful_shutdown(self):
        self.bounded_capture("graceful", 0)
        self.assertIn("ordinal=2", self.output.read_text())

    def test_duration_kills_unresponsive_child(self):
        self.bounded_capture("ignore", 128 + signal.SIGKILL)

    def test_external_sigterm_drains_final_sample(self):
        proc = subprocess.Popen(
            [sys.executable, "-B", collector.__file__, self.output, "--", *writer("graceful")],
            stderr=subprocess.PIPE, text=True, start_new_session=True,
        )
        try:
            deadline = time.monotonic() + 8
            while not self.first_sample():
                self.assertIsNone(proc.poll(), "collector exited during startup")
                self.assertLess(time.monotonic(), deadline, "timed out waiting for first sample")
                time.sleep(0.02)
            proc.terminate()
            _, err = proc.communicate(timeout=5)
        except BaseException:
            # The writer can outlive the collector and retain the pipe.
            with suppress(ProcessLookupError):
                os.killpg(proc.pid, signal.SIGKILL)
            proc.communicate(timeout=2)
            raise
        self.assertEqual(proc.returncode, 0, err)
        self.assertTrue(self.output.read_text().startswith(START))
        self.assertIn("ordinal=2", self.output.read_text())

    def test_invalid_duration(self):
        for bad in ("0", "-1", "nan", "inf", "abc"):
            args = [collector.__file__, "--duration", bad, str(self.output), "--", "true"]
            with self.subTest(duration=bad), patch.object(sys, "argv", args):
                with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as result:
                    collector.main()
                self.assertEqual(result.exception.code, 2)


def sample(index, stamp, flags=7, arrival=None):
    seconds, nanos = divmod(stamp, SECOND)
    now = stamp if arrival is None else arrival
    return (
        f"main time_ns={now} pulse=0 presented feedback=3 seconds={seconds} "
        f"nanoseconds={nanos} refresh_ns=50000000 sequence={index} flags={flags} ordinal={index}\n"
    )


def continuous():
    yield START
    for i in range(36_001):
        now = i * STALL_NS
        yield f"presenter time_ns={now} pulse={i} present result=0 wsi_ns=1 ordinal={i+1}\n"
        yield sample(i + 1, now)


class Analyze(unittest.TestCase):
    def test_display_isolation_and_driver_selection(self):
        host = dict(WAYLAND_SOCKET="5", WAYLAND_DISPLAY="wayland-0", SWAYSOCK="host.sock",
                    DISPLAY=":0", DBUS_SESSION_BUS_ADDRESS="unix:path=/tmp/bus",
                    WLR_RENDERER="gles2", VK_DRIVER_FILES="hardware.json")
        with patch.dict(os.environ, host, clear=True):
            for soak in (False, True):
                with self.subTest(soak=soak), tempfile.TemporaryDirectory() as tmp:
                    env = wayland.environment(Path(tmp), soak=soak)
                    for name in ("WAYLAND_SOCKET", "WAYLAND_DISPLAY", "SWAYSOCK", "DISPLAY"):
                        self.assertNotIn(name, env)
                    self.assertNotEqual(env["DBUS_SESSION_BUS_ADDRESS"], host["DBUS_SESSION_BUS_ADDRESS"])
                    if soak:
                        self.assertEqual(env["WLR_RENDERER"], "pixman")
                        self.assertEqual(env["VK_LOADER_DRIVERS_SELECT"], "lvp_icd.*")
                        self.assertNotIn("VK_DRIVER_FILES", env)
                    else:
                        self.assertEqual(env["WLR_RENDERER"], "gles2")
                        self.assertEqual(env["VK_DRIVER_FILES"], "hardware.json")
                        self.assertNotIn("VK_LOADER_DRIVERS_SELECT", env)

    def test_nearest_rank(self):
        self.assertEqual(statistics_ns(range(1, 1001)), {
            "p50": 500, "p99": 990, "p999": 999, "maximum": 1000,
        })

    def test_submissions_exclude_failures_and_presentation_feedback(self):
        stamps = []
        report = analyze([
            START, sample(1, 10, arrival=20),
            "main time_ns=30 pulse=1 present result=9 wsi_ns=1 ordinal=2\n",
            "presenter time_ns=40 pulse=2 present wsi_ns=1 ordinal=1 result=0\n",
        ], 60, submitted_ns=stamps)
        self.assertEqual(stamps, [40])
        self.assertEqual(report["present_results"], {9: 1, 0: 1})

    def test_headless_soak_without_feedback(self):
        out = Path(self.enterContext(tempfile.TemporaryDirectory()))
        args = SimpleNamespace(output=out, seconds=30, workload="continuous")
        summary = {"started_ns": 5 * SECOND}
        (out / "pace.log").write_text(START + "".join(
            f"presenter time_ns={t * SECOND} pulse={i} present result=0 wsi_ns=1 ordinal={i}\n"
            for i, t in enumerate((6, 14, 21), 1)
        ))
        wayland.analyze(args, summary)
        self.assertEqual(summary["successful_submissions"], 3)
        self.assertEqual(summary["submission_span_s"], 15)
        self.assertEqual(summary["longest_submission_gap_s"], 14)  # Last submission to end.
        report = json.loads((out / "analysis.json").read_text())
        self.assertEqual(report["present_results"], {"0": 3})
        self.assertFalse(report["diagnostic_eligible"])

    def test_thresholds_and_clock_domains(self):
        data = [START, sample(1, 1, arrival=0), sample(2, STALL_NS + 1, arrival=1),
                sample(3, 2 * STALL_NS + 2, arrival=2)]
        report = analyze(data, 60, "physical", "continuous")
        self.assertEqual(report["periods_over_50ms"], 1)
        self.assertEqual(report["intervals_ms"]["maximum"], 50.000001)
        self.assertIn("p999_missing_or_over_limit", report["reasons"])
        self.assertIn("stalls_need_attribution", report["reasons"])
        self.assertEqual(report["visibility"], "unknown")
        self.assertFalse(report["diagnostic_eligible"])

    def test_hardware_intervals_do_not_bridge_estimates(self):
        data = [START, sample(1, 10), sample(2, 20, 1), sample(3, 30, 4),
                sample(4, 40, 2), sample(5, 50, 6), sample(6, 60, 15)]
        report = analyze(data, 60)
        self.assertEqual(report["flag_counts"]["hw_completion"], 4)
        self.assertEqual(report["flag_counts"]["hw_clock"], 4)
        self.assertEqual(report["hardware_timed_intervals"], 1)
        self.assertIn("independent_flip_evidence_needed", report["reasons"])

    def test_missing_ordinals_are_per_writer(self):
        report = analyze([
            START, sample(1, 0), "presenter time_ns=1 pulse=0 acquire begin=1 ordinal=1\n",
            sample(4, 20), sample(4, 20), sample(5, 10),
        ], 60)
        self.assertEqual(report["streams"]["main"]["missing_ordinals"], 2)
        self.assertEqual(report["streams"]["main"]["out_of_order"], 1)
        self.assertEqual(report["streams"]["presenter"]["missing_ordinals"], 0)
        self.assertEqual(report["nonmonotonic"], 2)
        self.assertEqual(report["positive_intervals"], 1)
        self.assertIn("incomplete_trace", report["reasons"])

    def test_shutdown_counts_include_overwritten_timeouts(self):
        report = analyze([
            START, "# main overwritten=1 callback_timeouts=3\n",
            "# main live_samples=5 live_dropped=2\n",
            "main time_ns=2 pulse=1 timeout poll_ms=100\n",
            "main time_ns=4 pulse=2 present result=9 wsi_ns=0\n",
        ], 60)
        self.assertEqual(report["callback_timeouts"], 3)
        self.assertEqual(report["present_timeouts"], 1)
        self.assertIsNone(report["intervals_ms"]["p99"])
        self.assertIn("incomplete_trace", report["reasons"])

    def test_hidden_periods_remain_in_raw_intervals(self):
        report = analyze([
            START, sample(1, 11 * SECOND, arrival=0),
            "main time_ns=1000000000 pulse=1 timeout poll_ms=100 ordinal=2\n",
            sample(3, 14 * SECOND, arrival=3 * SECOND),
        ], 60, "headless", "exercise", {"hidden_intervals_s": [[1, 2]]})
        self.assertEqual(report["timeouts_while_hidden"], 1)
        self.assertEqual(report["feedback_after_return_ms"], [1000])
        self.assertEqual(report["periods_over_50ms"], 1)
        self.assertEqual(report["visibility"], "hidden_overlap")
        self.assertNotIn("stalls_need_attribution", report["reasons"])
        self.assertFalse(report["diagnostic_eligible"])

    def test_one_clean_diagnostic_never_certifies_a_release(self):
        meta = {"visible_intervals_s": [[0, 1800]]}
        result = analyze(continuous(), 20, "physical", "continuous", meta)
        self.assertTrue(result["diagnostic_eligible"], result["reasons"])
        self.assertEqual(result["release_gate"], "not_evaluated")
        result = analyze(continuous(), 20, "headless", "continuous", meta)
        self.assertFalse(result["diagnostic_eligible"])
        self.assertIn("physical_output_unconfirmed", result["reasons"])

    def test_malformed_record_or_rate(self):
        for lines, hz in [(["junk"], 60), ([START, "bad\n"], 60), ([START], float("nan"))]:
            with self.assertRaises(ValueError):
                analyze(lines, hz)

    def test_compressed_short_capture_fails_strict_mode(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "short.trace.gz"
            with gzip.open(path, "wt") as stream:
                stream.write(START + sample(1, 0) + sample(2, STALL_NS))
            run = subprocess.run(
                [sys.executable, "-B", PROBES / "analyze_wayland_pace.py",
                 str(path), "--hz", "20", "--output", "physical", "--require-eligible"],
                capture_output=True, text=True, timeout=10,
            )
            self.assertEqual(run.returncode, 1, run.stderr)
            self.assertIn("under_30_minutes", json.loads(run.stdout)["reasons"])


if __name__ == "__main__":
    unittest.main()
