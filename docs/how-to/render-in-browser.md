# Render a Canvas in a browser

Use the static `wasm32-wasip1` profile of `optics-gfx`. The host supplies
a canvas, input and frame scheduling. Choose a CPU module for portable
software rendering, or a WebGPU module to keep presentation on the GPU.
Serve WebGPU assets over HTTPS or loopback.

## Build the SDK

Use Meson 1.8+, Ninja, pkg-config, Node.js and WASI SDK 35. WebGPU needs
`slangc` on PATH when building from a Git checkout. A source release
with bundled WGSL can build the WebGPU SDK without Slang. Use separate installation directories.

```sh
export WASI_SDK_PATH=/opt/wasi-sdk
tools/wasm/build.sh "$PWD/build-wasi/cpu" cpu
libs/gfx/tests/wasm/run.sh "$PWD/build-wasi/cpu" cpu
tools/wasm/build.sh "$PWD/build-wasi/webgpu" webgpu
libs/gfx/tests/wasm/run.sh "$PWD/build-wasi/webgpu" webgpu
```

The [consumer test](../../libs/gfx/tests/wasm/run.sh) checks the installed
backend before compiling the test reactor. The WebGPU test also requires
`timeout`, Playwright Core and its Chromium binary. Set
`PLAYWRIGHT_CORE_PATH` to the absolute package directory when installed
outside the project. The [C test](../../libs/gfx/tests/webgpu/scene.c) shows
the exact surface descriptors, submission and teardown.

## Use Rust

Install libclang on the build machine. The bindings can build the CPU
SDK automatically from this checkout. To reuse installed artifacts, point
`OPTICS_PREBUILT_DIR` to the matching prefix. Cargo checks the backend and
Optics version. The WASI SDK provides the target sysroot in either case.

```sh
rustup target add wasm32-wasip1
cargo build --locked -p optics-gfx --target wasm32-wasip1
OPTICS_WEBGPU=1 OPTICS_PREBUILT_DIR="$PWD/build-wasi/webgpu" \
    cargo build --locked --release -p optics-gfx --target wasm32-wasip1 --example wasi_browser
libs/gfx/tests/wasm/run.sh "$PWD/build-wasi/webgpu" webgpu \
    target/wasm32-wasip1/release/examples/wasi_browser.wasm
```

The last command runs both the C fixture and the [Rust consumer](../../libs/gfx/tests/wasm/rust.rs)
with its [JavaScript host](../../libs/gfx/tests/wasm/rust.mjs) in Chromium.

Export your application as a Rust `cdylib`. For CPU rendering use
`Canvas::new_cpu` and borrow `Canvas::pixels()` after the session ends.
The slice is tightly packed premultiplied RGBA8. Recreate JavaScript views
when memory grows. Canvas 2D ImageData takes straight RGBA, so clear to an
opaque color or unpremultiply translucent pixels before uploading.

## Attach a WebGPU canvas

Deploy `optics-webgpu.js` and the versioned `composite-<version>.wgsl`
from the same SDK's `share/optics` directory together. Serve the WASM
module as `application/wasm`. The bridge and application must agree on
the SDK version to instantiate. Provide the WASI imports used by your
application. Keep the bridge and surface alive while the canvas is visible.

This example assumes `open` and `draw` return zero on success and `close`
can release a partially initialized application. The host supplies a
`display` callback that schedules draws and resolves when the view closes.
It must stop scheduling on failure.

```js
import { createWebGPU } from "./optics-webgpu.js";

export async function render(canvas, wasi, display) {
    const gpu = await createWebGPU();
    try {
        const token = gpu.register(canvas);
        const { instance } = await WebAssembly.instantiateStreaming(
            fetch("./app.wasm"), { ...gpu.imports, wasi_snapshot_preview1: wasi });
        const app = instance.exports;
        gpu.attach(app.memory);
        app._initialize?.();
        try {
            if (app.open(token, 640, 360)) throw new Error("Cannot open surface");
            await display(() => {
                if (app.draw()) throw new Error("Frame failed");
            }, gpu.failure);
        } finally {
            app.close();
        }
        gpu.unregister(token);
    } finally {
        gpu.destroy();
    }
}
```

In `open`, use `Device::webgpu()`, `Surface::webgpu(&device, token, width,
height)` and `Canvas::new(&surface)`. Record a canvas session against the
frame, end it, then submit and present. In a continuous loop keep the
bridge alive and present once per animation frame. Use `Surface::resize`
to change physical dimensions. Avoid changing the canvas dimensions from
JavaScript while a surface owns it.

## Draw indexed triangles before Canvas

1. On the surface device, create immutable `IndexedGeometry` and optional
   `IndexedTexture` handles. Use straight RGBA8 sRGB pixels, top row first.
   Set each draw's `uv_rect` to select an atlas region.
2. Use `IndexedPipeline::new(&device, target)` for built-in texturing or
   `IndexedPipeline::with_programs(&device, target, fragments, depth_size)`
   for validated fragment programs or a secondary depth view. Recreate the
   pipeline when the surface format or size changes.
3. Select the built-in shader with `fragment_index: 0`. Positive indices
   start at 1 in the supplied program list. Set `views` to
   `IndexedViews::Color` for ordinary draws. With a positive `depth_size`,
   use `Both` for objects in both views and `DepthOnly` for objects visible
   only in the depth texture. A WGSL color shader can read that texture
   with `textureLoad` at group 1 binding 0.
4. Begin a full-damage frame and call
   `pipeline.draw(&mut frame, clear, depth_from_clip, draws)?`. Provide the
   column-major transform from camera clip space to the secondary clip
   space, or `[0.0; 16]` with projection disabled.
5. To overlay text or controls, start a Canvas session with `clear: None`.
   End the session, then submit and present once.

See the [indexed contract](../reference/api.md#indexed-pass) and the
[browser fixture](../../libs/gfx/tests/webgpu/scene.c). Rebuild the WASM
module and redeploy the matching bridge and compositor together after
changes to the vertex, program or draw layout.

## Read pixels and handle device loss

Use `await gpu.readPixels(token)` for asynchronous premultiplied RGBA8
snapshots and `await gpu.idle()` for queue completion. Neither operation
is needed per frame. `Device::wait_idle()` returns an unsupported-operation
error on WebGPU. Synchronous GPU readback, offscreen GPU surfaces,
unpaced presentation and raw GPU buffers are unsupported. The `gpu.failure`
promise resolves with the first terminal error, including device loss and
explicit shutdown. When an active bridge fails, stop submitting, drop all Rust
resources and recreate the host and instance.
Select a CPU module before acquiring a WebGPU canvas context, or use a
fresh canvas for recovery. See [ADR-0215](../adr/0215-wasi-canvas-and-webgpu.md).
