---
id: ADR-0237
title: "Sample independent DMA-BUF colour planes as one logical image"
status: draft
date: 2026-12-31
scope: [gfx, tests, docs]
amends: [ADR-0201]
superseded_by: null
negative_knowledge: true
---

# 0237. Sample independent DMA-BUF colour planes as one logical image

- Status: Draft
- Date: 2026-12-31
- Decider: Pending
- Decision record: Pending

## Context and problem statement

A producer can allocate Y and CbCr independently. On Intel ARL with Mesa
26.1.3 the NV12 Linear, X-tiled and 4-tiled modifiers all lack
`VK_FORMAT_FEATURE_DISJOINT_BIT`. The same device can import each allocation
as an ordinary sampled image. The canvas already consumes two descriptors.
Requiring a single multi-planar Vulkan image forces an unnecessary producer
copy on this configuration.

## Decision

Amend [ADR-0201 §3](0201-planar-ycbcr-and-multi-plane-dmabuf-import.md#3-one-buffer-or-one-per-plane-decided-by-dma-buf-identity)
for exactly two distinct DMA-BUF allocations holding NV12 or P010 colour
planes. Keep the shared-allocation path, native disjoint binding when supported,
and the Lavapipe rejection guard. Choose the representation before importing
descriptors or submitting work. A failed import does not trigger a second
attempt.

If native disjoint import is unavailable, accept independent images only
for DRM linear, Intel X-tiled and Intel 4-tiled layouts. Check each plane's
own format, single memory plane, modifier, sampled usage, external import
support and extent. Use R8 and RG8 for NV12 or R16 and RG16 for P010, all
UNORM. Use the supplied offsets and row pitches. Require even width and
height for every NV12 and P010 import. Native 4:2:0 images require both
(VUID-VkImageCreateInfo-format-04712 and 04713). The storage topology
must not change which dimensions the API accepts.
Require independent layout evidence before adding a modifier. Auxiliary
metadata is never a colour plane.

Keep the C and Rust ownership contract. Publish one immutable logical image
after the views, colour conversion and acquire submission succeed. Retain
the same owner for an exclusive snapshot. Transfer both images together
on acquire and release, wait once per producer fence and retire both at the
same graphics completion point. A failed import leaves the caller's file
descriptors untouched. The Vulkan escape hatch exposes the primary image
and its sampled view. The canvas owns the two-plane interpretation.

## Alternatives and evidence

- Forcing the disjoint bit violates the modifier's advertised features.
  The [importer](../../libs/gfx/src/vulkan/dmabuf.c) only uses it with
  native support. A multi-planar view and a separate colour image use
  different aspect masks.
- A producer can repack into one allocation. That succeeded on all three
  NV12 layouts, with extra memory traffic and another synchronization point.
  Optics does not silently copy pixels.
- Probing arbitrary modifiers by number alone cannot prove compatible
  addressing across formats. Explicit layout restrictions keep unknown
  compression and metadata schemes out of the independent path.

## Consequences

The independent representation uses two images, two dedicated allocations
and one ownership state. The public descriptor, shader and modifier
enumeration stay unchanged. Enumeration describes the native allocation
format. Import still validates the actual storage topology.

Verify capability refusal, exact-once cleanup, descriptor ownership and
the single acquire wait with [fault injection](../../libs/gfx/tests/vulkan/test_dmabuf_unwind.c).
Use the [hardware producer check](../dev/guides/release.md#linux-dma-buf-zero-copy-gate)
for each deployed device and layout. Reuse the buffers across frames,
change both planes, compare pixels and verify GPU waits and ownership
transfers. The Intel results cannot establish support on other drivers.

## References

- [DMA-BUF API](../../libs/gfx/include/optics/gfx/dmabuf.h)
- [Frame resource ownership](../../libs/gfx/src/vulkan/frame_resources.c)
- [Decision process](../governance.md#decisions)
