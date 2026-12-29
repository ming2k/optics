---
id: ADR-0232
title: "Portable indexed triangles and Canvas composition"
status: accepted
date: 2026-12-29
scope: [gfx, rust]
amends: []
superseded_by: null
negative_knowledge: true
---

# 0232. Portable indexed triangles and Canvas composition

- Status: Accepted
- Date: 2026-12-29
- Decider: Project maintainer
- Decision record: On 2026-12-29 the project maintainer accepted the
  indexed pass for Vulkan and WebGPU so callers can compose depth-tested
  geometry and Canvas in one frame. Under ADR-0174, scene traversal,
  camera and lighting policy, material semantics and asset decoding
  remain with callers.

## Context and problem statement

A caller needs a depth-tested background and a Canvas overlay on a single
surface. Vulkan interop exposes command buffers. The WASI driver owns the
browser device behind an opaque token. Requiring callers to record native
commands would give them different ownership rules on the two backends.
The [core boundary](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md)
assigns geometry interpretation, scene traversal and file decoding to consumers.

## Decision

Expose a bounded [indexed pass](../../libs/gfx/include/optics/gfx/indexed.h)
and [Rust binding](../../crates/optics-gfx/src/indexed.rs). The caller supplies
immutable vertex, index and texture data, homogeneous transforms, UVs,
linear colors and optional shading inputs. The backend owns storage, the
vertex stage, depth attachments, synchronization and a default fragment
program. Scene traversal, camera and light transforms, and material
interpretation stay with the caller.

Record one pass on a full-damage SDR surface before Canvas. Clear depth to
1 and use strict less, with both windings visible. Preserve input order at
equal depths. Canvas can load this color attachment and render an overlay.
The owner submits and presents once. Partial updates remain available for
Canvas-only frames. A new extent or format requires a new pipeline.

Copy inputs at creation or recording. Retain geometry, texture and pipeline
through backend consumption, even when the caller releases them before
submission. Check finite values, opaque colors, index bounds, matching
device and target, and pass ordering before recording commands. The 24-bit
index range avoids requiring Vulkan fullDrawIndexUint32. The stream uses
32-bit indices.

Cancel an unfinished recording at a pass boundary on its owner thread.
Rust does this on drop. A Vulkan window requires swapchain recovery after
acquisition. Offscreen Vulkan and WebGPU may retry. Abandon retains its
[submitted-frame contract](../reference/api.md). Cancellation cannot
undo a submitted frame.

For Vulkan, the first write to each retained image target captures its
layout for rollback. Discarding a recording also clears pending effect
outputs. Private Canvas attachments are initialized from a clear or a
destination load each pass. Their old contents can be discarded while
still synchronizing prior reads. This lets an offscreen frame retry after
recording a complete HUD without assuming its barriers ran on the GPU.

## Texture and fragment interface

The pipeline descriptor selects a target and up to 32 trusted fragment
programs. Compile them at creation so switching programs inside a frame
preserves the same color and depth attachments. Each draw selects the
default program at index zero or a caller program at a one-based index.
Bind one immutable straight RGBA8 sRGB texture with a nearest
clamp sampler. Absent textures sample white. The vertex stage transforms
UVs by the per-draw origin and extent. This lets consecutive instances of
one geometry address different atlas regions. The default program discards
alpha below 0.5, multiplies linear texture and vertex colors, and writes
opaque output. Texture creation can record upload nodes before the first
surface pass. Finish explicit upload batches before drawing.

The [fragment interface](../reference/api.md#fragment-programs) provides
linear color, UVs, a transformed normal and tangent, two caller-defined
parameter vectors and a secondary clip position. An inverse transpose
transforms the normal. The vertex stage derives the tangent direction and
handedness from the same matrix so mirrored instances can share a mesh.
Set 0 has one sampled image and sampler at bindings 0 and 1. This layout
is private to the portable pass and independent of Vulkan's published
bindless table. Vulkan pools compatible descriptor sets and uses a
target-specific SPIR-V module. WebGPU uses the caller's WGSL module on
an sRGB attachment.
A compiler outside gfx is responsible for validation, target transfer and
equivalent program semantics. Rust requires an unsafe constructor for raw
compiler output. Built-in shading and subsequent draws use safe bindings.

## Projected depth

A positive `depth_size` enables a square D32 image owned by the pipeline.
Before drawing color, transform primary clip coordinates by the caller's
`depth_from_clip` matrix and draw instances marked `CAST_DEPTH` into
this image. Clear to 1, test strict less and apply the built-in texture
alpha cutoff. A second flag, `DEPTH_ONLY`, lets an object outside the
primary view contribute to the projection without adding a color draw.

A color program could read the image while the projection writes it.
Use a fixed depth program and bind the sampled depth image only during
the color pass at set 1 binding 0. Custom discard rules therefore apply
only to color. Vulkan transitions the image between attachment and sampled
use. WebGPU records both passes in one command encoder. The caller supplies
the projection, chooses whether and how to compare depths, and handles
positions outside the secondary view.

## Alternatives and evidence

A general shader and descriptor ABI would also have to specify validation,
binding layouts, feature negotiation and shader translation. A single fragment
interface allows both drivers to keep a fixed layout. General resources,
custom vertex streams and runtime shader translation remain separate
decisions.

Projecting to Canvas paths loses per-fragment depth and clipping. A CPU
readback between passes adds a synchronization point. Vulkan loads the same
surface. WebGPU renders to an sRGB attachment and copies to the compositor
buffer on the GPU. Adjacent instances using one geometry, texture and
program can share a WebGPU draw. This preserves the
[WASI driver](0215-wasi-canvas-and-webgpu.md) ownership and scheduling model.

## Consequences

The largest projection, 4096 × 4096, needs 64 MiB of texel data plus
allocation overhead. Disabling it avoids the extra attachment and pass.
Custom programs or a projection require 160 bytes of Vulkan push constants.
The WebGPU layout uses five vertex attributes and eleven instance attributes.
Adding another input would require revisiting that layout for devices with
a limit of 16.

The [Vulkan fixture](../../libs/gfx/tests/vulkan/test_indexed.c),
[WebGPU fixture](../../libs/gfx/tests/webgpu/scene.c) and
[Rust lifecycle test](../../crates/optics-gfx/tests/indexed.rs) exercise
overlap, UV regions, alpha tests, transfer, custom shaders and reuse. The
[browser assertions](../../libs/gfx/tests/webgpu/test.mjs) check program
switches, mirrored transforms, depth samples and Canvas composition on
both surface formats. Test results apply to the selected backend.
Native D3D12, Metal and the software profile lack this pass. Android
shares Vulkan sources and requires device verification. Raw browser GPU
buffers remain private. Rebuild the WASI consumer and deploy its bridge
and composite shader together when the stream changes.
