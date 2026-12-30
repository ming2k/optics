# Performance verification

## Evidence

1. **Deterministic work.** Enforce work counts in CI without wall-clock
   thresholds. Check [canvas replay](../../../libs/gfx/tests/canvas/test_canvas_damage_replay.c),
   [paragraph caching](../../../libs/text/tests/test_text_paragraph_cache.c)
   using the tests declared in each module.
2. **Cross-machine reporting.** Report ratios and frame-budget utilization
   alongside raw timings. Compare like workloads and identify hardware,
   build settings and unavailable measurements.
3. **Controlled profiling.** Measure changes on the same hardware with
   fixed inputs and equal warm-ups. Interleave control and candidate
   in A/B/B/A order to reduce drift. Report P50, P95, P99, maximum and
   skipped work. State the timed interval and any trade-offs.
