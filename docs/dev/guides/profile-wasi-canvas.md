# Profile WASI Canvas

Use this procedure to compare rendering changes on the same device.
See [WASI Canvas internals](../internals/wasi-canvas.md) for the rendering
path and [browser setup](../../how-to/render-in-browser.md) for prerequisites.

## Verify the installed SDKs

Run the [formatting check](setup.md#formatting). From the repository root, build the CPU and WebGPU SDKs into separate
prefixes. Use a fresh Cargo target directory. Deploy the WASM, generated
bridge and versioned WGSL together after any stream change.

```bash
meson test -C build --print-errorlogs
out=$(mktemp -d)
tools/wasm/build.sh "$out/cpu" cpu
libs/gfx/tests/wasm/run.sh "$out/cpu" cpu
tools/wasm/build.sh "$out/webgpu" webgpu
OPTICS_WEBGPU=1 OPTICS_PREBUILT_DIR="$out/webgpu" CARGO_TARGET_DIR="$out/target" \
    cargo build --locked --release --target wasm32-wasip1 -p optics-gfx --example wasi_browser
libs/gfx/tests/wasm/run.sh "$out/webgpu" webgpu "$out/target/wasm32-wasip1/release/examples/wasi_browser.wasm"
```

The [browser tests](../../../libs/gfx/tests/webgpu/test.mjs) exercise both
channel orders using SwiftShader. Check presentation and asynchronous
readback against CPU output within one byte per channel. Compare partial
and full CPU redraws byte for byte, including transitions and removed objects.

## Compare frame times

1. Choose a reproducible scene and input sequence. Include steady motion,
   distant changes, disappearing objects and resets. The installed
   [browser scene](../../../libs/gfx/tests/webgpu/scene.c) covers correctness.
   Measure the application workload separately.
2. Record revisions, artifact hashes, adapter, driver, browser, CPU affinity,
   resolution and queue depth. Confirm the browser selected hardware.
3. Alternate builds in A/B/B/A order with fresh instances, equal warm-ups
   and equal sample counts. Report first paint separately. Keep skipped
   callbacks and memory growth visible.
4. Measure CPU time through upload and WebGPU main-thread time through
   submit. Measure queue completion from the same start through notification.
   These intervals overlap. Neither measures display latency.
5. Report P50, P95, P99, maximum, over-budget counts and command bytes.
   Replay slow frame indices outside the timing run. Compare changed pixels,
   active tiles and scene transitions with the control. Follow the
   [performance standard](../standards/performance.md) for regression criteria.

## Reproduce the Relay comparison

The optional Agency archive contains the exact binaries, hardware replay
instructions and samples for the [frame-time comparison](../internals/wasi-canvas.md#frame-time-evidence).
With Agency next to Optics, run these commands from the Optics root.
Use a fresh extraction for new measurements.

```bash
set -eo pipefail
archive=../agency/build/relay-tails-0.0.123.tar.gz
echo "a4f97aead86f314b51415c5f56282c39955408ef29353af63733cfeda3136492  $archive" | sha256sum -c -
work=$(mktemp -d)
tar -xzf "$archive" -C "$work"
(
    cd "$work"
    sha256sum -c SHA256SUMS
    python3 tails.py | diff -u report.txt -
    node events.mjs | diff -u events.txt -
    node compare.mjs
    node compareHD.mjs
)
```

The two reports must match and both comparisons must pass for 301 frames.
Follow the archive README to replay the bundled builds on hardware.
Keep results from other scenes, devices and resolutions in separate series.
