# WASI Canvas performance handoff

**2026-12-25 · gfx maintainers · reviewed against Optics 0.0.123 (`00a599b03498`)**

Relay at 640 × 360 meets all three profiling goals on the tested desktop.
The latest measurements include both the renderer and application changes.
The 1080p run measures a scaled scene. Mobile performance remains unverified.

Optics owns conversion, command encoding, rasterization and presentation.
Agency owns the scene, input, scheduling, static background caching and
which regions change. Keep Relay as an external workload. Use small public
Canvas scenes for regressions inside Optics. Preserve the single-threaded
CPU build, compile-time driver choice and asynchronous browser boundary in
[ADR-0215](../adr/0215-wasi-canvas-and-webgpu.md).

## Frame-time tails, 2026-12-25

On the 1080p fixture the single-region build discarded its previous
bounds after a hit and whenever play stopped. Every CPU frame above
16.67 ms in the new control run coincided with one of five transitions
in each round. Each repainted all 2,073,600 pixels. Replaying the same
sequence outside timing gives these multi-region upload areas.

| Timed frame, zero-based | Event | Updated pixels |
| ---: | :--- | ---: |
| 26 | Brick hit | 18,774 |
| 95 | Life lost, aiming guide appears | 11,926 |
| 96 | Launch, guide disappears | 6,796 |
| 157 | Brick hit | 20,020 |
| 162 | Brick hit | 42,381 |

The largest timed update was 68,902 pixels. The Agency WASM regression
exercises the launch, loss, re-serve and three hits and limits repaint
to less than a quarter of the surface in this sequence. The Optics
fixture independently checks sparse dispatch and retry.

The same Intel hardware and Chromium configuration as the earlier
rounds ran the single-region and multi-region binaries in A/B/B/A order.
Each sample pool includes 360 timed frames after 30 warm-ups per page.
The measurements combine scene tracking, upload and WebGPU dispatch
changes. Queue completion includes the main thread and notification.

| 1920 × 1080 | Single region P50 / P95 / P99 / max | Multi-region P50 / P95 / P99 / max |
| :--- | ---: | ---: |
| CPU with upload (ms) | 1.715 / 3.535 / 20.955 / 23.760 | 1.685 / 2.535 / 2.920 / 3.410 |
| WebGPU main thread (ms) | 0.275 / 0.475 / 1.420 / 1.600 | 0.295 / 0.605 / 1.320 / 1.605 |
| Start to queue completion (ms) | 3.765 / 9.075 / 30.940 / 47.090 | 3.725 / 4.395 / 5.735 / 7.040 |
| Command bytes | 68,784 / 93,976 / 230,688 / 232,652 | 68,764 / 88,044 / 90,644 / 90,960 |

At 1080p, counts above 1000/60 ms fell from 10 to 0 for CPU and 12 to 0
for queue completion. Skipped callbacks fell from 4 to 0. WebGPU main
thread P50 and P95 rose by 0.020 and 0.130 ms. At 640 × 360, CPU P50
rose from 0.400 to 0.410 ms and P99 fell from 2.875 to 0.835 ms. WebGPU
main thread P50 rose from 0.225 to 0.260 ms and P99 fell from 0.515 to
0.490 ms. Command P50 was 9,924 bytes. The 640 × 360 CPU and WebGPU
memories held at 6,094,848 and 1,966,080 bytes. At 1080p they held at
42,991,616 and 2,293,760 bytes.

An additional 1,200 timed frames per path at 1080p gave CPU P99/max of
2.695/4.990 ms and queue P99/max of 7.200/11.000 ms. No callback was
skipped. These runs exclude first paint and do not measure display latency.
The CPU comparisons matched byte for byte at both resolutions over 301
frames each. Hardware readback with paddle input and restart differed from
CPU presentation by at most one byte per channel over 301 frames each.

The Agency archive `build/relay-tails-0.0.123.tar.gz` has SHA-256
`a4f97aead86f314b51415c5f56282c39955408ef29353af63733cfeda3136492`.
After extraction under Agency, run `sha256sum -c SHA256SUMS`,
`python3 tails.py | diff -u report.txt -` and
`node events.mjs | diff -u events.txt -`. See its README for hardware replay.

## Single-region baseline, 2026-12-25

The 640 × 360 control is the first round’s candidate, measured again.
The new build reduces median command traffic by 85.4% from this control
and 98.0% from the first round’s original 500,592 bytes. The CPU time
includes upload. WebGPU completion includes the main-thread interval.

| 640 × 360 | Control P50 / P95 / P99 | Current P50 / P95 / P99 |
| :--- | ---: | ---: |
| CPU (ms) | 5.870 / 6.985 / 7.630 | 0.390 / 0.655 / 3.160 |
| WebGPU main thread (ms) | 0.610 / 0.760 / 0.935 | 0.235 / 0.405 / 0.570 |
| WebGPU start to queue completion (ms) | 6.730 / 17.475 / 22.555 | 4.545 / 6.690 / 11.185 |
| Command bytes | 67,944 / 72,800 / 72,952 | 9,920 / 18,880 / 66,352 |

For 1920 × 1080, a separate fixture scales geometry and damage by three
on each axis. Both variants use the new renderer. Forcing full redraw
in the control isolates the effects of partial updates at this resolution.

| 1920 × 1080 | Full P50 / P95 / P99 | Partial P50 / P95 / P99 |
| :--- | ---: | ---: |
| CPU (ms) | 12.155 / 14.985 / 23.495 | 1.715 / 3.355 / 20.975 |
| WebGPU main thread (ms) | 0.575 / 0.805 / 1.310 | 0.245 / 0.480 / 0.750 |
| WebGPU start to queue completion (ms) | 34.930 / 56.265 / 78.800 | 4.990 / 14.335 / 29.860 |
| Command bytes | 225,520 / 237,496 / 237,616 | 68,784 / 93,976 / 230,688 |

Both series used the first round’s desktop, browser and A/B/B/A protocol.
CPU frames above 8.33 ms fell from 1 to 0 at 640 × 360 and 360 to 10
at 1080p. With two frames allowed in flight, WebGPU skipped no callbacks
at 640 × 360. At 1080p skips fell from 155 to 5 across both runs per
variant including warm-up. Both 1080p CPU and queue P99 exceed 16.67 ms.
The medians do not guarantee a sustained display rate.

WASM memory after first draw and after sampling was unchanged between
variants. CPU held at 6,094,848 and 42,991,616 bytes respectively.
WebGPU grew from 1,966,080 to 2,097,152 bytes at 640 × 360 and held at
2,293,760 bytes at 1080p. CPU pixels matched the respective controls
byte for byte over 301 frames at each resolution.

Hardware WebGPU readback matched CPU presentation within one byte per
channel over another 301 frames per resolution with pointer input and restart.

The external Agency archive `build/relay-damage-0.0.123.tar.gz` has SHA-256
`19a6baa01b78d5f164a3ee23b37b66439e7c79c11c865f6bcbabdc62cd02ba28`.
Extract into a fresh directory under Agency. Follow its README for hardware
replay. Verify the original samples and regenerate both reports there.

```bash
sha256sum -c SHA256SUMS
python3 stats2.py
python3 statsHD.py
sha256sum -c SHA256SUMS
node compare.mjs
node compareHD.mjs
```

## First optimization round, 2026-12-24

Both builds used the same 0.0.123 checkout with the additive correction.
The candidate also includes the CPU and stream changes below. Relay ran
on Intel Xe-LPG hardware Vulkan in Chromium Headless Shell 161.0.8219.4,
pinned to CPUs 0–5. Each A/B/B/A round used a fresh page, 30 warm-up
frames and 180 timed frames with the same automatic launch and 16,667 µs
step as the original run. Each column pools 360 samples per variant.

| Metric | Baseline P50 / P95 / P99 | Candidate P50 / P95 / P99 |
| :--- | ---: | ---: |
| CPU including upload (ms) | 8.170 / 12.760 / 14.505 | 5.880 / 6.665 / 10.730 |
| WebGPU main thread (ms) | 1.015 / 1.410 / 4.005 | 0.625 / 0.800 / 1.385 |
| WebGPU start to queue completion (ms) | 6.650 / 11.750 / 15.425 | 6.370 / 10.915 / 13.785 |
| WebGPU command bytes | 500,592 / 504,448 / 504,512 | 67,944 / 72,800 / 72,952 |

CPU frames over 8.33 ms fell from 153 to 5. No frames were skipped.
CPU WASM memory held at 6,094,848 bytes. WebGPU grew from 1,966,080
after first draw to 2,097,152 bytes after sampling, below the previous
2,883,584 bytes. A preliminary build had a worse queue P99 (17.500 vs
13.990 ms). The final series did not reproduce that regression. Treat
queue tails as variable and keep recording them.

The separate format-only A/B/B/A used identical candidate WASM and WGSL.
Forced BGRA8 and preferred RGBA8 had queue P50/P95/P99 of
7.110/12.550/17.630 and 6.275/9.815/15.710 ms respectively.
These observations apply to this adapter and browser.

The external Agency artifact `build/relay-abba-0.0.123.tar.gz` has SHA-256
`e57590b92060f12e9d4c414ddd14424a15d3d5f842656ddef7a251d1fd10012b`.
Its README describes the sample groups, artifact hashes, byte comparison
and replay. Extract it into a separate directory under Agency. Run
`sha256sum -c SHA256SUMS`, `python3 stats.py` and `node parity.mjs` there.

## Historical comparison on 0.0.122

Relay ran at 640 × 360 on Linux x86-64, Core Ultra 9 285H, Intel Xe-LPG
integrated graphics, Mesa 26.1.3 and Chromium Headless Shell 161.0.8219.4.
The launcher used CPUs 0–5 and hardware Vulkan. Each of three rounds used
a fresh instance, 30 warm-up frames and 180 measured frames. Each update
advanced 16,667 µs with automatic launch. The table pools 540 frames per
path and uses nearest-rank P95. All paths reached the 60 Hz callback limit.

| Path | Main thread P50 / P95 (ms) | Start to queue completion P50 / P95 (ms) |
| :--- | ---: | ---: |
| Optics CPU including `putImageData` | 8.220 / 10.465 | — |
| Optics WebGPU | 0.935 / 1.175 | 4.810 / 6.820 |
| CPU experiment reusing adjacent colors | 5.940 / 6.510 | — |
| Instanced WebGPU control | 0.145 / 0.270 | 3.688 / 4.470 |
| Instanced WebGL2 control | 0.055 / 0.100 | — |
| Canvas 2D command replay control | 0.370 / 0.475 | — |

Main-thread timing ends when the draw or submit call returns. Queue timing
starts at the same instant and ends at the `idle()` callback. It includes
submission, queueing and notification. Never sum the two columns. Neither
includes final display latency. The WebGPU runs allowed two frames in flight.
The controls implement only rectangles and discs. Edge coverage and blending
differ. Treat them as estimates of specialization costs.

- **CPU** exceeded the 8.33 ms budget on 148 of 540 frames. A separately
  instrumented build measured 5.688 ms median from the end of drawing to
  the WASM return, including readback. Median per-frame share was 69.42%.
  Simulation alone averaged about 1 µs per frame across 210-frame batches.
- **WebGPU** uploaded 500,592 command bytes at P50 and 504,448 at P95.
  One first-playing-frame trace had 933 solid rectangles, 1,866 solid
  triangles, 22 rounded-shape triangles, one clear and 5,482 tile links.
  With 920 tiles, the [stream layout](../../libs/gfx/src/native/stream.h)
  accounts for all 504,592 bytes in that frame
  (`16 + 920 × 8 + 1,889 × 240 + 5,482 × 8`).

## Recover the evidence and establish a new baseline

The optional Agency artifacts are external to this repository. The archived
`relay-benchmark.tar.gz` has SHA-256
`00a9c88870f38a1f53faa1a3d628884741bab812d179f8e36d78f9d64bcac801`.
It contains the tested modules, raw samples, comparison hosts and experimental
diffs. With the sibling checkout available, verify it from the Optics root.

```bash
archive=../agency/build/relay-benchmark.tar.gz
sha256sum "$archive"
work=$(mktemp -d)
tar -xzf "$archive" -C "$work"
(
    cd "$work/relay-benchmark" || exit 1
    sha256sum -c SHA256SUMS
    python3 summary.py > ../computed.json
    cmp summary.json ../computed.json
    node parity.mjs
)
```

This checks recorded statistics and the 301-frame CPU byte comparison.
The archive's `replay.sh` reruns the **bundled** binaries. Follow its README
for browser dependencies. Keep recorded fixtures intact.

For current measurements, rebuild the application and both SDKs in a
separate checkout. Refresh the consumer's path dependency lockfile. Since
0.0.123, [Meson](../../libs/gfx/meson.build) versions both the import
namespace (`optics_webgpu_<version>`) and shader (`composite-<version>.wgsl`).
Stage the generated bridge, matching shader and linked WASM together.
Agency stages the shader by pkg-config version. Its submit-failure test
and the new benchmark resolve the bridge module from the WASM imports.
Rebuild the full set after changing the internal stream, even within an
unreleased version.

If the external archive is unavailable, start with the installed SDK
[browser scene](../../tests/gfx/webgpu/scene.c). Add a 640 × 360 workload
with a flat background, repeated rectangles, alpha and moving discs. Record
it as a separate series. Keep the benchmark independent of game assets.

## Additive blend regression

**Fixed after `00a599b03498`.** The original reproduction used Chromium
with SwiftShader. In a 67 × 41 full pass,
clear to opaque black (`0xff000000`) and make the following the only draw.

```c
optics_gfx_brush plus = optics_gfx_brush_solid(0xff400000);
plus.blend = OPTICS_GFX_BLEND_PLUS;
optics_gfx_canvas_fill_rect(c, (optics_gfx_rect){2, 2, 18, 13}, &plus);
```

At (5, 5), CPU RGBA8 was `[89, 0, 0, 255]`. Both WebGPU presentation and
asynchronous readback gave `[44, 0, 0, 255]`. The sum has alpha 2.
The [shared shader](../../libs/gfx/src/native/composite.slang) now matches
[CPU conversion](../../libs/gfx/src/canvas/backend_cpu.c). Both use the
accumulated alpha to re-premultiply encoded RGB before clamping the final
bytes. An opaque shortcut must distinguish `a == 1` from `a > 1`.

The [browser scene](../../tests/gfx/webgpu/scene.c) draws this combination
over an opaque black patch. The [test](../../tests/gfx/webgpu/test.mjs)
compares presentation and asynchronous readback against CPU pixels within
one byte per channel and checks for red 89 and alpha 255 inside the patch.
Relay uses source-over, so its parity run cannot cover this case.

## Implementation and remaining experiments

### CPU readback

[CPU conversion](../../libs/gfx/src/canvas/backend_cpu.c) converts the
first pixel of each row independently. A subsequent pixel can reuse its
neighbor's four output bytes only when all four float channels compare
equal. The [sRGB encoder](../../libs/gfx/src/math/colorspace_internal.h)
is shared with the public transfer function and can inline into the hot loop.
The [installed SDK test](../../tests/gfx/wasm/test_cpu.c) compares a
horizontal sequence against a one-pixel-wide reference on repeated reads.
All 301 Relay frames matched the baseline byte for byte.

The first round’s isolated Node WASM readback experiment used a seeded
noise pattern, 16 timed reads per variant and interleaved samples on CPU 2.
Median times were 11.771 vs 11.811 ms at 640 × 360 and 106.510 vs
107.006 ms at 1080p. A flat translucent 1080p frame went from 106.952
to 8.605 ms. These exclude drawing and presentation. Reprofile the
remaining transfer calls before adopting SIMD128 or an approximation.

### GPU stream and presentation

[Canvas](../../libs/gfx/src/canvas/canvas.c) passes exact, axis-aligned
solid rectangles with integral device edges directly to capable backends
after clipping. CPU can fill spans for replacement and opaque source-over.
[Native recording](../../libs/gfx/src/native/canvas.c) emits a 32-byte
rectangle. Fractional edges, general transforms and cache recording retain
the triangle path. Clears use the same rectangle with
source replacement. A first pass clearing a single full-surface area can
skip loading old pixels. Disjoint damage with a full bounding box cannot.
[Submission](../../libs/gfx/src/native/runtime.c) also resets first use.
The [browser tests](../../tests/gfx/webgpu/test.mjs) verify the upload
size, preserved holes, translucent clears, load passes and queued snapshots
across resize for both channel orders. Recompile WGSL, DXIL and Metal
when changing the [shared stream](../../libs/gfx/src/native/stream.h)
under [ADR-0212](../adr/0212-native-platform-gpu-backends-and-cross-native-shader-abi.md).

### Partial updates

Relay compares two displayed states across all simulation ticks. Its list
covers both positions of the ball, trail, aiming guide, paddle and particle
bursts, plus changed bricks including their shadows. Restart preserves the
last displayed state. Agency rounds out, clips and merges overlapping regions.
Distant changes remain separate through scene culling, the canvas pass and
browser upload. Agency forces full redraw on first use and
after failure. GPU recording obeys the actual repaint scope returned by
the frame, which may exceed the request. See [ADR-0149](../adr/0149-damage-scoped-windowed-frames.md).

The CPU backend keeps an independent RGBA8 snapshot per canvas. It resolves
the first read in full, then accumulates disjoint damage across passes until
readback. Overflow falls back to full conversion. Temporary targets cannot
consume the main target’s pending regions. Repeated reads without writes
reuse the snapshot, so conversion benchmarks must dirty the input each time.
[Unit tests](../../tests/gfx/unit/test_canvas_cpu.c) exercise gaps, overflow
and multiple passes. Agency forwards each resulting CPU region to
`putImageData`. Its WASM `damage()` returns a pointer to a u32 count followed
by that many (x, y, width, height) tuples. Deploy the new host and modules together.

### WebGPU dispatch

At [submission](../../libs/gfx/src/native/webgpu.c), the WebGPU driver reuses
the tile table’s last-link slots for an ordered list of active tile indices.
The shader still reads the first link of each tile. A rejected submission
restores the last links so callers can append another pass and retry.
Header word 4 contains the active count. Zero selects the dense path.
Initialization, full clears, all-active grids and lists exceeding 65,535
tiles use dense dispatch. Each sparse tile receives four 8 × 8 workgroups.
The [browser fixture](../../tests/gfx/webgpu/scene.c) exercises two corner
tiles, an injected failure, an appended draw and a successful retry.
Presentation still copies the full persistent buffer to the browser texture.

### Analytic shape coverage

A moving paddle test found 63 channel differences greater than one byte
in 301 frames on both the previous build and the initial partial redraw
build. The largest error was 29. The mismatches followed the diagonal
shared by the two triangles bounding a disc. The native stream now records
each axis-aligned analytic band as one shape with half-open pixel-center
bounds. The shader evaluates coverage once. The browser regression checks
a clipped translucent disc, including the diagonal, in both channel orders.
The hardware run now has a maximum difference of one byte over 301 frames.

## Verification and decision criteria

Use the [WASI setup guide](../how-to/render-in-browser.md) for prerequisites.
From the Optics root, run the desktop gates and test both installed SDKs.

```bash
./tools/format.sh --check
meson test -C build --print-errorlogs
out=$(mktemp -d)
tools/wasm/build.sh "$out/cpu" cpu
tools/wasm/test.sh "$out/cpu"
tools/wasm/build.sh "$out/webgpu" webgpu
OPTICS_WEBGPU=1 OPTICS_PREBUILT_DIR="$out/webgpu" CARGO_TARGET_DIR="$out/target" \
    cargo build --locked --release --target wasm32-wasip1 -p optics-gfx --example wasi_browser
tests/gfx/webgpu/run.sh "$out/webgpu" "$out/target/wasm32-wasip1/release/examples/wasi_browser.wasm"
```

Keep deterministic pixel, damage, lifecycle and work-count checks in CI.
The [browser tests](../../tests/gfx/webgpu/test.mjs) use SwiftShader.
For timing, follow the [performance standard](standards/performance.md)
and alternate baseline and candidate in A/B/B/A order on the same hardware.
Record revision, artifact hashes, browser, adapter, resolution, P50/P95/P99,
queue completion, uploaded bytes, skipped frames and memory growth.

Exploratory goals for this workload are CPU P50 below 3 ms, WebGPU
main-thread P50 below 0.3 ms and 80% fewer command bytes. These goals
apply to controlled profiling only. Report tail regressions and test
1080p and a physical mobile device before generalizing the results.
