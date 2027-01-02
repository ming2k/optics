---
id: ADR-0241
title: "Preserve affine quads in the native canvas command stream"
status: draft
date: 2027-01-02
scope: [gfx]
amends: []
superseded_by: null
negative_knowledge: false
---

# 0241. Preserve affine quads in the native canvas command stream

- Status: Draft
- Date: 2027-01-02
- Decider: Pending
- Decision record: Pending

## Context and problem statement

Canvas rectangles, images and atlas glyphs enter the backend as pairs of
triangles. Each pair describes one affine rectangle with one tint and two
texture-coordinate endpoints. The previous native encoder copied the same
push data twice and linked both triangles into overlapping tiles. Every
covered pixel could evaluate winding, three edge tests, color decoding and
barycentric interpolation for a primitive whose mapping was already affine.

On the Windows 11 ARM64 runner, even the first clear failed with the full
optimized compositor. In a [controlled run](https://github.com/formastack/optics/actions/runs/53265014582/job/164952372034),
the same validated DXIL and test executable failed with system WARP
10.0.26100.10248, passed with Microsoft test runtimes 1.0.12 and 1.0.21,
and failed again with the system runtime. Shader reductions implicated the
triangle path even when the frame contained no triangles. These results
identify a runtime-sensitive workload. They do not identify an instruction
inside the driver.

## Decision

Keep the public canvas and display-list interfaces. The
[canvas frontend](../../libs/gfx/src/canvas/primitives.c) describes transformed
rectangles in A B C / A C D order. Cached draws preserve each six-vertex
group. CPU and Vulkan backends may consume its triangles directly.

For the compute compositor shared by D3D12, Metal and WebGPU:

1. The [native encoder](../../libs/gfx/src/native/canvas.c) prepares one
   quad per group. It computes the inverse basis once, rejects degenerate
   transforms and orients each axis toward increasing screen x, breaking
   ties with increasing y. The texture endpoints follow the chosen corners.
2. The [packet layout](../../libs/gfx/src/native/stream.h) carries two
   opposite corners, two unscaled normals, inverse area, packed UVs and
   tint. Keep offsets checked against the C representation at compile time.
3. The [compositor](../../libs/gfx/src/native/composite.slang) compares
   distances from the inclusive and exclusive corners independently before
   interpolating UVs. Adjacent draws must own a shared pixel center exactly
   once, including under reflection. Preserve damage, scissor and paint order.
4. Contour masks keep their own coverage data. Quads and masks share paint
   evaluation. SDF shapes and compositing layers retain their existing
   semantics. A future arbitrary mesh needs an explicit contract. Never
   infer a quad from unrelated indexed triangles.

## Alternatives and evidence

- Changing compiler flags or selecting another WARP library would couple
  deployment to a particular runtime and leave the redundant geometry in
  place. Keep one optimized shader and test the system runtime directly.
- Rewriting individual branches or moving the layer stack did not make
  the original shader reliable on ARM64. The equivalent per-triangle work
  would still remain.
- CPU rasterization of image masks would add per-pixel work and transfer
  costs. Preparing the inverse mapping scales with the number of quads.
- Multiple compute passes would need intermediate storage and ordering
  across translucent geometry and nested layers. One pass preserves the
  existing per-pixel command order.
- Changing the public API, Vulkan vertex transport or the separate indexed
  geometry pass adds migration cost without improving the native stream.

## Consequences

The fixed packet cost for an ordinary quad falls from two 60-word records
to one per intersected damage area, before tile links. This is a storage
count. Actual frame cost also depends on pixel coverage and the adapter.
The encoder pays for a basis calculation per quad and the frontend must
preserve grouping. Rebuild native shaders and their host together under
[ADR-0220](0220-built-in-shader-distribution.md).

Check [quad ownership](../../libs/gfx/tests/canvas/test_quad_ownership.c)
against its integer coverage oracle, then run the independent
[offscreen cases](../../libs/gfx/tests/canvas/test_offscreen_composite.c)
and the full [platform suite](../dev/guides/testing.md). Software device
results do not establish physical GPU performance.

## References

- [Native GPU backends](0212-native-platform-gpu-backends-and-cross-native-shader-abi.md)
- [Indexed triangles](0232-portable-indexed-pass.md)
- [Decision process](../governance.md#decisions)
