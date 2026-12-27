#!/usr/bin/env python3
"""Report one Optics Wayland v1 diagnostic capture. Never certify a release."""

import argparse
from collections import Counter
import gzip
import json
import math
from pathlib import Path
import sys

SECOND = 1_000_000_000
STALL_NS = 50_000_000
MIN_SPAN_NS = 30 * 60 * SECOND
HEADER = "# optics Wayland pacing v1 presentation_clock_id="
# wp_presentation_feedback.kind, independent bits.
KINDS = {"vsync": 1, "hw_clock": 2, "hw_completion": 4, "zero_copy": 8}
HARDWARE_TIMING = KINDS["hw_clock"] | KINDS["hw_completion"]
EVENTS = {"request", "callback", "timeout", "paint", "acquire", "present",
          "presented", "discarded", "decision"}


def statistics_ns(values):
    """Nearest rank, with no interpolation or trimming."""
    ordered = sorted(values)
    n = len(ordered)
    return {
        name: ordered[(n * per_mille - 1) // 1000] if n else None
        for name, per_mille in (("p50", 500), ("p99", 990), ("p999", 999), ("maximum", 1000))
    }


def millis(stats):
    return {key: None if value is None else value / 1_000_000 for key, value in stats.items()}


def ranges_ns(metadata, key):
    """Visibility observations use client monotonic time, not the presentation clock."""
    result = []
    for start, end in metadata.get(key, []):
        if not (0 <= start < end and math.isfinite(end)):
            raise ValueError(f"invalid {key} range")
        result.append((round(start * SECOND), round(end * SECOND)))
    return result


def read_events(lines, report):
    header = next(lines, "")
    if not header.startswith(HEADER):
        raise ValueError("expected an Optics Wayland pacing v1 header")
    report["presentation_clock_id"] = int(header[len(HEADER):])
    streams = report["streams"] = {}
    for number, line in enumerate(lines, 2):
        parts = line.split()
        try:
            summary = parts[0] == "#"
            name = parts[1] if summary else parts[0]
            if name not in ("main", "presenter"):
                raise ValueError("unknown stream or repeated trace header")
            stream = streams.setdefault(name, {
                "events": 0, "last_ordinal": 0, "missing_ordinals": 0,
                "out_of_order": 0, "unnumbered": 0,
            })
            if summary:
                for field in parts[2:]:
                    key, value = field.split("=")
                    if key not in ("overwritten", "callback_timeouts", "live_samples", "live_dropped"):
                        raise ValueError("unknown shutdown counter")
                    stream[key] = int(value)
                continue
            event = parts[3]
            if event not in EVENTS:
                raise ValueError(f"unknown event {event}")
            fields = dict(part.split("=") for part in parts[1:3] + parts[4:])
            now = int(fields["time_ns"])
            stream["events"] += 1
            if "ordinal" in fields:
                ordinal = int(fields["ordinal"])
                previous = stream["last_ordinal"]
                stream["missing_ordinals"] += max(ordinal - previous - 1, 0)
                stream["out_of_order"] += int(ordinal <= previous)
                stream["last_ordinal"] = ordinal
            else:
                stream["unnumbered"] += 1
        except (IndexError, KeyError, ValueError) as error:
            raise ValueError(f"malformed trace line {number}: {error}") from error
        yield event, now, fields


def analyze(lines, hz, output="unknown", workload="unknown", metadata=None, *, submitted_ns=None):
    """Optionally collect successful WSI submission times on the client's monotonic clock."""
    metadata = {} if metadata is None else metadata
    if not math.isfinite(hz) or hz <= 0 or not math.isfinite(2.5 * SECOND / hz):
        raise ValueError("fixed refresh rate must be finite and positive")
    visible = ranges_ns(metadata, "visible_intervals_s")
    hidden = ranges_ns(metadata, "hidden_intervals_s")
    report = {"hz": hz, "output": output, "workload": workload}
    events, flags, refresh, results = Counter(), Counter(), Counter(), Counter()
    intervals, hardware_intervals, arrivals, timeouts = [], [], [], []
    builds, wsi = [], []
    first = previous = None
    previous_flags = previous_sequence = 0
    nonmonotonic = sequence_jumps = 0
    for event, now, fields in read_events(iter(lines), report):
        events[event] += 1
        if event == "timeout":
            timeouts.append(now)
        elif event == "paint":
            builds.append(int(fields["build_ns"]))
        elif event == "present":
            result = int(fields["result"])
            results[result] += 1
            wsi.append(int(fields["wsi_ns"]))
            if result == 0 and submitted_ns is not None:
                submitted_ns.append(now)
        elif event == "presented":
            sec, ns = int(fields["seconds"]), int(fields["nanoseconds"])
            mask, sequence = int(fields["flags"]), int(fields["sequence"])
            if not (sec >= 0 and 0 <= ns < SECOND and mask >= 0 and sequence >= 0):
                raise ValueError("invalid presentation timestamp, flags or sequence")
            stamp = sec * SECOND + ns
            arrivals.append(now)
            flags[mask] += 1
            refresh[int(fields["refresh_ns"])] += 1
            if previous is None:
                first = stamp
            elif stamp <= previous:
                nonmonotonic += 1
            else:
                delta = stamp - previous
                intervals.append(delta)
                # Never bridge an estimated timestamp with two hardware samples.
                if previous_flags & mask & HARDWARE_TIMING == HARDWARE_TIMING:
                    hardware_intervals.append(delta)
            if sequence and previous_sequence and sequence > previous_sequence + 1:
                sequence_jumps += 1
            previous, previous_flags, previous_sequence = stamp, mask, sequence

    streams = report["streams"]
    span = previous - first if first is not None else 0
    covered = bool(arrivals) and any(
        start <= arrivals[0] <= arrivals[-1] <= end for start, end in visible
    )
    hidden_overlap = bool(arrivals) and any(
        start <= arrivals[-1] and arrivals[0] < end for start, end in hidden
    )
    stats = statistics_ns(intervals)
    thresholds = {"p99": 1.5 * SECOND / hz, "p999": 2.5 * SECOND / hz}
    stalls = sum(delta > STALL_NS for delta in intervals)
    report.update({
        "events": events,
        "feedback_span_s": span / SECOND,
        "feedback_flags": flags,
        "flag_counts": {
            name: sum(n for mask, n in flags.items() if mask & bit)
            for name, bit in KINDS.items()
        },
        "feedback_refresh_ns": refresh,
        "refresh_sequence_jumps": sequence_jumps,
        "nonmonotonic": nonmonotonic,
        "positive_intervals": len(intervals),
        "intervals_ms": millis(stats),
        "hardware_timed_intervals": len(hardware_intervals),
        "hardware_timed_ms": millis(statistics_ns(hardware_intervals)),
        "periods_over_50ms": stalls,
        "fixed_refresh_thresholds_ms": millis(thresholds),
        "paint_build_ms": millis(statistics_ns(builds)),
        "wsi_ms": millis(statistics_ns(wsi)),
        "present_results": results,
        "present_timeouts": results[9],  # OPTICS_GFX_ERROR_TIMEOUT
        "callback_timeouts": max(len(timeouts), streams.get("main", {}).get("callback_timeouts", 0)),
        "timeouts_while_hidden": sum(
            any(start <= t < end for start, end in hidden) for t in timeouts
        ) if hidden else None,
        "feedback_after_return_ms": [
            next(((t - end) / 1_000_000 for t in arrivals if t >= end), None)
            for _, end in hidden
        ],
        "visibility": (
            "hidden_overlap" if hidden_overlap else "reported_visible" if covered else "unknown"
        ),
    })

    # A trace can support a single fixed-rate measurement. It cannot replace
    # a diagnostics-off baseline, a second workload or independent flip evidence.
    reasons = []
    if output != "physical":
        reasons.append("physical_output_unconfirmed")
    if workload not in ("continuous", "interaction"):
        reasons.append("workload_not_qualified")
    if not covered or hidden_overlap:
        reasons.append("continuous_visibility_unconfirmed")
    if span < MIN_SPAN_NS or not arrivals or arrivals[-1] - arrivals[0] < MIN_SPAN_NS:
        reasons.append("under_30_minutes")
    if nonmonotonic or report["presentation_clock_id"] < 0:
        reasons.append("unreliable_presentation_clock")
    if len(hardware_intervals) != len(intervals) or not hardware_intervals:
        reasons.append("independent_flip_evidence_needed")
    if any(s["missing_ordinals"] or s["out_of_order"] or s.get("overwritten")
           or s.get("live_dropped") or (s["unnumbered"] and "overwritten" not in s)
           for s in streams.values()):
        reasons.append("incomplete_trace")
    if results[0] < len(arrivals):
        reasons.append("feedback_can_include_bufferless_commits")
    if not results[0] or any(code != 0 for code in results):
        reasons.append("check_present_results")
    if report["callback_timeouts"]:
        reasons.append("review_callback_timeouts")
    if workload == "continuous":
        for key, limit in thresholds.items():
            if stats[key] is None or stats[key] > limit:
                reasons.append(f"{key}_missing_or_over_limit")
        if stalls:
            reasons.append("stalls_need_attribution")
    report["diagnostic_eligible"] = not reasons
    report["reasons"] = reasons
    report["release_gate"] = "not_evaluated"
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path, help="plain or gzip-compressed live or shutdown trace")
    parser.add_argument("--hz", type=float, required=True, help="fixed output refresh rate")
    parser.add_argument("--output", choices=["unknown", "headless", "physical"], default="unknown")
    parser.add_argument("--workload", choices=["unknown", "continuous", "interaction", "exercise"],
                        default="unknown")
    parser.add_argument("--metadata", type=Path, help="JSON with client monotonic visibility ranges")
    parser.add_argument("--require-eligible", action="store_true",
                        help="exit 1 unless this diagnostic meets the single-run checks")
    args = parser.parse_args()
    try:
        metadata = json.loads(args.metadata.read_text()) if args.metadata else {}
        if not isinstance(metadata, dict):
            raise ValueError("expected a metadata object")
        opener = gzip.open if args.trace.suffix == ".gz" else open
        with opener(args.trace, "rt", encoding="utf-8") as trace:
            result = analyze(trace, args.hz, args.output, args.workload, metadata)
    except (OSError, EOFError, OverflowError, TypeError, ValueError, KeyError) as error:
        parser.error(str(error))
    print(json.dumps(result, indent=2, allow_nan=False))
    return int(args.require_eligible and not result["diagnostic_eligible"])


if __name__ == "__main__":
    sys.exit(main())
