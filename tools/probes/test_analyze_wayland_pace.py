"""Offline fixtures for the Wayland pacing diagnostic. No GPU or display needed."""

import gzip
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from analyze_wayland_pace import HEADER, SECOND, STALL_NS, analyze, statistics_ns

START = HEADER + "1\n"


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
    def test_nearest_rank(self):
        self.assertEqual(statistics_ns(range(1, 1001)), {
            "p50": 500, "p99": 990, "p999": 999, "maximum": 1000,
        })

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
                [sys.executable, "-B", str(Path(__file__).with_name("analyze_wayland_pace.py")),
                 str(path), "--hz", "20", "--output", "physical", "--require-eligible"],
                capture_output=True, text=True, timeout=10,
            )
            self.assertEqual(run.returncode, 1, run.stderr)
            self.assertIn("under_30_minutes", json.loads(run.stdout)["reasons"])


if __name__ == "__main__":
    unittest.main()
