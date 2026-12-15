# Performance Engineering & Cross-Machine Benchmarking Standard

Optics enforces performance across heterogenous hardware (laptops, desktops, ARM/x86, discrete GPUs, Lavapipe CI runners) using a **three-layer architecture** that separates deterministic algorithmic invariants from hardware-sensitive timing numbers.

## 1. Three-Layer Performance Architecture

| Layer | Purpose | Enforcement | Target |
|-------|---------|-------------|--------|
| **Layer 1: Algorithmic Work Invariants** | Hardware-independent deterministic work counts (partial damage confinement, steady-state zero-damage frames, static-frame skip, paragraph layout cache hit rate, zero steady-state allocations, zero arena/ID overflow). | **CI Hard Gate** on every PR (`--suite e2e`, `--suite unit`). Zero wall-clock thresholds; never flakes across runners. | `tests/e2e/test_e2e_perf_invariants.c`, `tests/ui/test_zero_alloc.c` |
| **Layer 2: Normalized Cross-Machine Benchmarks** | Self-normalized ratios and frame-budget utilization across `gfx`, `ui`, and `text`: ABBA-interleaved partial-vs-full damage `speedup_ratio`, `jitter_ratio` (`p99/p50`), 60/120/240 Hz budget %, `ui` `256/16` scaling ratio, and `text` cold-vs-warm cache speedup. | **CI Report & Baseline Gate** (`--suite bench`, `bench_suite`). Emits Schema v1 JSON via `OPTICS_PERF_REPORT_JSON` and compares via `OPTICS_PERF_BASELINE`. | `tests/gfx/bench/bench_suite.c` |
| **Layer 3: Same-Machine Controlled Profiling** | Dedicated GPU/CPU optimization before/after comparison on a pinned workstation or hardware lab runner using `OPTICS_PERF_BASELINE`. | **Release / Optimization Gate** (manual or dedicated hardware lane). | `OPTICS_PERF_BASELINE=<prev.json> ./build/tests/gfx/bench/bench_suite` |

## 2. Core Cross-Machine Metrics

Raw milliseconds cannot be compared across different CPUs or GPUs. Every `bench_suite` run reports machine-normalized indicators alongside raw percentiles (`p50`, `p95`, `p99`, `max`, `mean`):

1. **ABBA Interleaving (`A B B A`)**: GPU partial-vs-full damage scenarios interleave full and partial frames in symmetric pairs so CPU/GPU thermal throttling and clock scaling cancel out.
2. **`repaint_ratio = repaint_px / full_px`**: Exact deterministic fraction of framebuffer pixels repainted under partial damage.
3. **`speedup_ratio = full_p50 / partial_p50`**: Self-normalized speedup of partial damage vs full-frame redraw on the same machine.
4. **`jitter_ratio = partial_p99 / partial_p50`**: Tail-latency stability (ideal `< 1.5x`; flags stalls or shader/pipeline hiccups independent of clock speed).
5. **Refresh-Rate Budget Utilization & Tier**: `partial_p99` as a percentage of `16.67 ms` (60 Hz), `8.33 ms` (120 Hz), and `4.17 ms` (240 Hz), classifying each scenario into `240Hz`, `120Hz`, `60Hz`, or `below-60Hz`.
6. **UI Scaling Ratio (`scaling_256_over_16`)**: Ratio of 256-widget steady-state frame `p50` to 16-widget `p50` (verifies linear or sub-linear scaling `<= 16.0x` independent of CPU IPC).
7. **Text Cache Speedup (`cache_speedup_ratio`) & Warm Misses**: Cold HarfBuzz/BiDi/UAX#14 paragraph shaping `p50` divided by warm cached `p50`, with `warm_cache_misses == 0` enforced as a hard invariant.

## 3. Schema v1 JSON Contract & Baseline Comparison

`bench_suite` reads three environment variables:

- `OPTICS_PERF_SAMPLES` — Measured samples per mode (default `60`, clamped to `[10, 400]`).
- `OPTICS_PERF_REPORT_JSON` — Output path for the Schema v1 JSON report. Parent directories are created automatically and existing files are overwritten atomically.
- `OPTICS_PERF_BASELINE` — Path to a prior Schema v1 JSON report. `bench_suite` validates `schema_version == 1`, checks non-zero scenario overlap, prints a per-scenario diff table, and **fails closed (non-zero exit)** on parse error, schema mismatch, zero overlap, or any **Layer 1 deterministic work regression** (`repaint_px`, `ui.steady_256_damage`, or `text.warm_cache_misses`).

The parser and fail-closed regression gate are unit-tested deterministically via `bench_suite --self-test` (`suite : 'unit'`).

### Example Workflow

```bash
# 1. Run Layer 1 CI invariants (fast, CPU-only)
meson test -C build --suite e2e e2e_perf_invariants

# 2. Capture a baseline before an optimization
OPTICS_PERF_REPORT_JSON=/tmp/optics-before.json \
  ./build/tests/gfx/bench/bench_suite

# 3. Compare after changes (fails closed on Layer 1 work regressions)
OPTICS_PERF_BASELINE=/tmp/optics-before.json \
OPTICS_PERF_REPORT_JSON=/tmp/optics-after.json \
  ./build/tests/gfx/bench/bench_suite
```
