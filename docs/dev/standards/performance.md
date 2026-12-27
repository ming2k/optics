# Performance verification

## Evidence

1. **Deterministic work.** Enforce work counts in CI without wall-clock
   thresholds. Check [canvas replay](../../../libs/gfx/tests/canvas/test_canvas_damage_replay.c),
   [paragraph caching](../../../libs/text/tests/test_text_paragraph_cache.c),
   [headless window lifetime](../../../libs/window/tests/test_window_headless_lifecycle.c),
   [UI damage](../../../libs/ui/tests/render/test_steady_damage.c) and
   [idle frame skipping](../../../libs/app/tests/test_static_frame.c) with
   `meson test -C build --suite e2e`. The [allocator test](../../../libs/ui/tests/test_zero_alloc.c)
   separately checks the steady-state frame.
2. **Cross-machine reporting.** Report ratios and frame-budget utilization
   alongside raw timings. Compare like workloads and identify hardware,
   build settings and unavailable measurements.
3. **Controlled profiling.** Measure changes on the same hardware with
   fixed inputs and equal warm-ups. Interleave control and candidate
   in A/B/B/A order to reduce drift. Report P50, P95, P99, maximum and
   skipped work. State the timed interval and any trade-offs.

## Metrics

The [benchmark suite](../../../tests/optics/bench_suite.c) reports
these ratios for their respective workloads.

| Metric | Definition |
| :--- | :--- |
| `repaint_ratio` | Repainted pixels divided by full-frame pixels |
| `speedup_ratio` | Full redraw P50 divided by partial redraw P50 |
| `jitter_ratio` | Partial redraw P99 divided by P50 |
| Budget utilization | Partial redraw P99 as a percentage of the frame period at 60, 120 and 240 Hz |
| `scaling_256_over_16` | Steady-state UI P50 for 256 widgets divided by P50 for 16 |
| `cache_speedup_ratio` | Cold paragraph layout P50 divided by warm P50 |

## Baseline contract

`OPTICS_PERF_SAMPLES` defaults to 60 per mode and ranges from 10 to 400.
`OPTICS_PERF_REPORT_JSON` selects the atomically replaced schema v1 report.
`OPTICS_PERF_BASELINE` selects the comparison report.

Reject invalid JSON, schema mismatches, no overlapping scenarios and any
increase in `repaint_px`, `ui.steady_256_damage` or `text.warm_cache_misses`
for comparable scenarios. Timing differences are diagnostic. The
`bench_suite_selftest` unit test covers the comparison gate.

See [baseline comparison](../guides/testing.md#compare-performance-baselines)
for the procedure.
