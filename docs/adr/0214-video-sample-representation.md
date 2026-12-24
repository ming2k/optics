---
id: ADR-0214
title: "Explicit sample representation for planar video"
status: accepted
date: 2026-12-24
scope: [gfx]
amends: [ADR-0069]
superseded_by: null
negative_knowledge: true
---

# 0214. Explicit sample representation for planar video

- Status: Accepted
- Date: 2026-12-24

## Context and Problem Statement

Video producers can describe YCbCr coefficients and signal range
independently from RGB primaries and transfer. The earlier NV12 and P010
path assumed studio swing and inferred the conversion matrix from the
primaries. This produces different samples when explicit metadata differs.
P010 also uses the high ten bits of a normalized sixteen-bit texture.

## Architectural Decisions

Chain an optional `optics_gfx_image_ycbcr_desc` on DMA-BUF import. A
single explicit BT.601, BT.709 or BT.2020 NCL matrix and range take
precedence. Reject duplicate tags, invalid matrices and tags on RGB.
Without a tag preserve limited range and the existing primaries-based
selection. The content color descriptor remains independently applicable.

`libs/gfx/src/canvas/image.c` resolves immutable image state. The renderer
and shaders share [push flags](../../libs/gfx/src/canvas/shaders/canvas_image_flags.h)
for matrix, range and storage precision. Direct draws and vector patterns
use [one conversion](../../libs/gfx/src/canvas/shaders/canvas_image_common.slang)
that reconstructs NV12 and P010 code values, removes the luma pedestal
and neutral chroma offset, then applies the matrix before RGB decoding.
The Rust import wrapper preserves the original call for untagged users.

## Rejected Alternatives & Negative Knowledge

Inferring the matrix from RGB primaries loses producer information.
A CPU conversion adds copies and breaks the GPU import path.
A new mandatory field in the base descriptor breaks existing callers.
A compositor-specific shader would leave other canvas users inconsistent.

## Consequences

The ABI gains a descriptor tag and retains the base descriptor layout.
Graphics hosts must preserve representation metadata in image cache keys.
The integration test compares all twelve format, matrix and range
combinations with an independent RGB reference on capable hardware.
Malformed extension chains must leave the caller's descriptors open.
Chroma siting and tone mapping remain independent concerns.

## References

- [0069](0069-color-management.md)
- [0070](0070-icc-in-tree-parser.md)
- [Integration test](../../tests/gfx/integration/test_dmabuf_ycbcr.c)
