# WASI Canvas rendering

The application knows which objects changed. The host owns input, scheduling
and recovery. Optics clips, renders and presents the requested work. The
[WASI build](../../adr/0215-wasi-canvas-and-webgpu.md) selects one driver at
compile time. CPU and WebGPU share the Canvas API.

## Damage propagation

Compare the last displayed state with the next one, including old bounds
of removed objects. Several simulation updates may precede a single draw.
A scene transition can change only a few objects. Discarding the old
state at that point forces a full repaint.

Round bounds outwards, clip them to the surface and preserve gaps between
distant changes. Overlapping areas must not blend the same pixel twice.
Use the actual frame [repaint scope](../../adr/0149-damage-scoped-windowed-frames.md),
which may exceed the requested damage. First use and recovery require a
valid complete image before partial updates can resume.

## CPU snapshots

The [CPU backend](../../../libs/gfx/src/canvas/backend_cpu.c) resolves the
first RGBA8 snapshot in full. Each canvas accumulates disjoint writes
across passes until readback. Temporary targets have independent state.
Region overflow falls back to full conversion. Repeated reads without
writes reuse the snapshot. The host can upload just the changed rectangles
from that snapshot.

Each row segment starts with a fresh conversion. Adjacent pixels share
output bytes only when all four linear float channels compare equal.
The [installed SDK test](../../../libs/gfx/tests/wasm/test_cpu.c) compares rows
against a one-pixel-wide reference. [CPU tests](../../../libs/gfx/tests/canvas/test_canvas_cpu.c)
cover gaps, overflow and multiple passes.

## Recording and dispatch

[Canvas](../../../libs/gfx/src/canvas/primitives.c) forwards clipped, integral,
axis-aligned solid rectangles to capable backends. Fractional edges, general
transforms and cache recording retain the triangle path. CPU fills spans
for replacement and opaque source-over. The [native recorder](../../../libs/gfx/src/native/canvas.c)
emits one 32-byte rectangle. A single first-pass full clear can discard
old pixels. Disjoint clears with a full bounding box must preserve holes.

At [submission](../../../libs/gfx/src/native/webgpu.c), the WebGPU driver reuses
the tile table’s last-link slots for an ordered list of active tile indices.
The shader still reads the first link of each tile. A rejected submission
restores the last links so callers can append another pass and retry.
Header word 4 contains the active count. Zero selects the dense path.
Initialization, full clears, all-active grids and lists exceeding 65,535
tiles use dense dispatch. Each sparse tile receives four 8 × 8 workgroups.
The [browser fixture](../../../libs/gfx/tests/webgpu/scene.c) exercises two corner
tiles, an injected failure, an appended draw and a successful retry.
Presentation still copies the full persistent buffer to the browser texture.

The [stream layout](../../../libs/gfx/src/native/stream.h) is shared by
WGSL, DXIL and Metal under [ADR-0212](../../adr/0212-native-platform-gpu-backends-and-cross-native-shader-abi.md).

## Indexed rendering before Canvas

On a full-damage WebGPU frame, the [indexed recorder](../../../libs/gfx/src/native/indexed.c)
can append a 22-word block after the tile table. It stores the pipeline key,
draw count, clear color and a column-major projection matrix. Each following
192-byte draw doubles as instance data. The [bridge](../../../libs/gfx/src/native/optics-webgpu.js)
uploads this stream together with any Canvas commands, then copies the
matrix into the pipeline's uniform buffer on the GPU. Five attributes come
from each immutable 68-byte vertex and eleven from the instance stream.

The optional projection draws depth casters with a fixed alpha cutoff.
Its bind group contains only the matrix. The color pass can then read the
projected depth image at group 1 binding 0. Both passes batch adjacent
visible instances with matching geometry, texture and program. Instances
can select different atlas regions. The color pass skips depth-only draws
and copies its sRGB result into the persistent pixel buffer. Canvas can
load those pixels for an overlay in the same command encoder. The
[browser tests](../../../libs/gfx/tests/webgpu/test.mjs) check both
WebGPU canvas formats.

## Pixel correctness

Two triangles bounding a translucent disc can disagree at their shared
diagonal. The [compositor](../../../libs/gfx/src/native/composite.slang)
evaluates each analytic band once using half-open pixel-center bounds.
In 301 moving frames this removed 63 channel errors above one byte.
The maximum absolute difference fell from 29 to one.

Additive blending can produce alpha above one. Use accumulated alpha to
unpremultiply and re-premultiply around sRGB encoding, then clamp the
output bytes. Treating alpha two as opaque halved the red channel from
89 to 44 in the [additive fixture](../../../libs/gfx/tests/webgpu/scene.c).
The [browser tests](../../../libs/gfx/tests/webgpu/test.mjs) check both format
orders and a clipped translucent disc.

## Frame-time evidence

In Relay, three brick hits, a lost life and a launch each invalidated
all 2,073,600 pixels at 1080p. These five events explained all ten CPU
budget overruns across two runs. Preserving old bounds and separate
regions reduced each event to 6,796–42,381 pixels. Sparse dispatch also
avoided launching workgroups across the untouched surface.

The [controlled comparison](../guides/profile-wasi-canvas.md#reproduce-the-relay-comparison)
used Intel Xe-LPG Vulkan, Chromium Headless Shell 161.0.8219.4 and a
threefold scale of the 640 × 360 scene. Each column pools 360 timed
frames per path after 30 warm-up frames per page. The changes include
both the renderer and application.

| 1080p measurement | Single region | Multiple regions |
| :--- | ---: | ---: |
| CPU P99 including upload | 20.955 ms | 2.920 ms |
| WebGPU main thread P95 | 0.475 ms | 0.605 ms |
| WebGPU queue completion P99 | 30.940 ms | 5.735 ms |
| CPU frames over 16.67 ms | 10 | 0 |
| Queue completions over 16.67 ms | 12 | 0 |

At the original 640 × 360 resolution, median CPU time including upload
was 0.410 ms. WebGPU submission took 0.260 ms at the median with 9,924
command bytes. At 1080p the extra main-thread work coincided with lower
queue tails. A further 1,200 timed frames per path had maxima of 4.990 ms for CPU and 11.000 ms
for queue completion. These desktop samples exclude first paint and
display latency. Physical mobile hardware remains unverified.
