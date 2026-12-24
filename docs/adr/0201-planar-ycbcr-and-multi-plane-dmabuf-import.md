---
id: ADR-0201
title: "Planar YCbCr and multi-plane dma-buf import: import-only formats, a matrix named by the content primaries, one owned import in Rust"
status: accepted
date: 2026-12-06
scope: [gfx, crates/optics-gfx, tests, docs]
superseded_by: null
negative_knowledge: true
---

# ADR-0201: Planar YCbCr and multi-plane dma-buf import

- Status: Accepted
- Date: 2026-12-06
- Deciders: Optics Architecture Working Group
- Consulted: `libs/gfx` (dma-buf import, image, canvas image shader, retire
  queue), `crates/optics-gfx`
- Informed: Core Engineering
- Depends on: [ADR-0052](0052-flux-platform-layer-and-dmabuf-gate.md),
  [ADR-0069](0069-color-management.md),
  [ADR-0168](0168-exported-dmabuf-image-leases.md)

---

## Context and Problem Statement

`optics_gfx_image_import_dmabuf` accepted exactly one plane. That excludes the
two buffer shapes a compositor or video client meets first:

1. **Video frames.** Hardware decoders (VA-API, V4L2) and cameras produce
   2-plane 4:2:0 Y'CbCr — `DRM_FORMAT_NV12` at 8 bits, `DRM_FORMAT_P010` at 10.
   A host had to convert on the CPU, or in its own pipeline, before gfx could
   sample a frame it already held on the GPU.
2. **Multi-plane modifiers.** Compressed tiling modifiers carry metadata planes
   beside the colour plane; a client that allocates with them hands over more
   than one plane even for RGB.

A first implementation of both landed in the working tree without an ADR, and
the inspection before release found it fighting the framework in five places:

- `NV12`/`P010` were added to the shared `optics_gfx_format_to_vk`, so every
  path that translates a format — render targets, `target.c`, graphics-pipeline
  colour/depth attachments, vertex attributes — accepted a multi-planar format
  and would have created an invalid Vulkan object instead of returning
  `OPTICS_GFX_ERROR_UNSUPPORTED`.
- The decode matrix was chosen by "the format is P010 **and** the image carries
  any colour tag", so an sRGB-tagged P010 frame decoded as BT.2020 and an
  untagged HDR10 frame decoded as BT.709.
- Disjoint planes (one buffer per plane) were bound with
  `VK_IMAGE_CREATE_DISJOINT_BIT` without checking the modifier's
  `VK_FORMAT_FEATURE_DISJOINT_BIT`: on the development driver that is invalid
  usage, not an error code.
- The internals grew variant twins — `optics_gfx_device_retire_image_multi`
  beside `_retire_image`, `optics_gfx_vk_upload_to_image_strided` beside
  `_upload_to_image` — and a hard-coded `imported_memory_extra[3]` beside
  `imported_memory`.
- The Rust binding gained a sixth `Image::import_dmabuf*` spelling, and one of
  the existing five (`import_dmabuf_borrowed`) promised the caller kept its fd,
  while the C import has always closed plane fds on success: a double close.

---

## Decision Drivers

1. **A format that only one path supports must be unreachable on the others.**
   The rejection should be the same `UNSUPPORTED` every other unknown format
   gets, not a per-path special case.
2. **The decode follows the content, not the container.** The matrix is a
   property of how the producer encoded the frame.
3. **A probe approves only what the import can create.** Capability queries and
   the import use the same creation flags.
4. **One mechanism per job** (descriptor rule; no `_ex`-style twins, internal or
   public).
5. **Every claim has a pixel test** that fails when the claim does.

---

## Architectural Decisions

### 1. `OPTICS_GFX_FORMAT_NV12` and `OPTICS_GFX_FORMAT_P010` are import-only

The two enumerators are public (a host names them in
`optics_gfx_dmabuf_image_desc.format`, Rust `Format::Nv12`/`Format::P010`), but
`optics_gfx_format_to_vk` maps them to `VK_FORMAT_UNDEFINED`. Only `dmabuf.c`
translates them (`dmabuf_vk_format`). Every other creation path therefore
rejects them through the check it already had. `optics_gfx_format_is_ycbcr`
(internal) names the set.

### 2. The matrix is chosen once, at import, from the content primaries

`optics_gfx_image_init_color` resolves the import's colour space (untagged,
parametric tag, or ICC) and, for a YCbCr format, stores a typed
`optics_gfx_ycbcr_matrix` on the image: `BT2020` when the primaries are
BT.2020 (HDR10, HLG), `BT709` otherwise. Range is limited (studio swing), the
only range either fourcc carries in practice. The canvas reads that enum; it
does not re-derive anything from the format.

Sampling uses one view per plane — luma as `R8`/`R16`, CbCr as `RG8`/`RG16` —
each registered in the bindless heap; the image shader converts. No
`VkSamplerYcbcrConversion` is used, so the bindless heap stays a heap of plain
2D views and no immutable-sampler pipeline variant is needed.

### 3. One buffer or one per plane, decided by dma-buf identity

Planes whose fds name the same dma-buf (same fd, or same `st_dev`/`st_ino`)
share one allocation. Planes in distinct buffers import as a disjoint image,
accepted only when the modifier reports `VK_FORMAT_FEATURE_DISJOINT_BIT`;
otherwise the import returns `UNSUPPORTED` and the caller keeps its fds.
`dmabuf_create_flags` computes the creation flags (`MUTABLE_FORMAT` +
`EXTENDED_USAGE` for per-plane views, `DISJOINT`) for both the capability
probes and `vkCreateImage`.

Lavapipe returns `UNSUPPORTED` for disjoint DMA-BUF imports before any
allocation or binding. Mesa 26.1.3 passes the DRM memory-plane aspect through
`lvp_image_aspects_to_plane`, which maps the DRM aspects to plane zero and
can leave the subsequent plane unbound. Smaller buffers can be rejected at
allocation and hide the sampling crash. Lift the driver guard when a Mesa
fix and the padded-buffer pixel regression establish a working version.
[Mesa 26.1.3 sources](https://archive.mesa3d.org/mesa-26.1.3.tar.xz)

Create the views, bindless slots and colour state before submitting the
acquire transition. Failed setup then unwinds while the image is idle. After
a successful submit, the pending batch owns the acquire semaphore.

### 4. One internal mechanism per job

- `optics_gfx_vk_image_parts` (+ `OPTICS_GFX_VK_IMAGE_PARTS_INIT`) describes
  everything a released image owns; `optics_gfx_device_retire_image` takes it.
  The `_multi` twin is gone, and so are the never-read resource mirrors on
  `optics_gfx_image_shared`.
- `optics_gfx_vk_upload_src` describes CPU rows (`data`, `bytes`, `row_bytes`,
  `premultiply`); `optics_gfx_vk_upload_to_image` packs them straight into the
  mapped staging buffer. The `_strided` twin and the scratch allocation of
  `optics_gfx_image_update_region` are gone.
- `imported_memory[OPTICS_GFX_VK_MAX_MEMORY_PLANES]`, pinned to
  `OPTICS_GFX_DMABUF_MAX_PLANES` by a `static_assert`, replaces the `[0]` +
  `extra[3]` split.

### 5. Rust: one owned import

`Image::import_dmabuf(&Device, DmabufImage)` replaces `import_dmabuf`,
`import_dmabuf_borrowed`, `import_dmabuf_with_acquire_fence`,
`import_dmabuf_with_color_space` and `import_dmabuf_planes`. `DmabufImage`
mirrors the C descriptor, including the `ownership` lease
([ADR-0168](0168-exported-dmabuf-image-leases.md)) the binding never exposed.
Every descriptor is an `OwnedFd`: consumed on success, dropped (closed) on
error. A caller that must keep its fd passes a duplicate. The unused
`DMABUF_DEVICE_EXTENSIONS` / `DMABUF_SYNC_DEVICE_EXTENSIONS` constants, kept
"for compatibility" after `DeviceFeatures` replaced them, are deleted.

### 6. Enforcement

`tests/gfx/integration/test_dmabuf_ycbcr.c` writes an NV12 frame into a
memfd-backed `/dev/udmabuf`, imports it, draws it with the canvas, and compares
every pixel with an RGBA8 image holding the BT.709 decode of the same triple,
drawn through the same path. The triple sits >= 8/255 away from its BT.2020
decode. Mutation-checked: forcing BT.2020, or binding the luma view as chroma,
turns the test red. The test also asserts that `optics_gfx_format_to_vk` and
`optics_gfx_image_create` refuse the planar formats, that a one-plane NV12
descriptor is `INVALID_ARGUMENT`, and that a disjoint import either succeeds
with identical pixels or is `UNSUPPORTED` with the caller's fds still open.

---

## Consequences

### Positive

- A compositor or video client samples decoder output with no CPU conversion
  and no host-side pipeline.
- A format the rest of gfx cannot use is refused everywhere by construction.
- One retire function, one upload function, one Rust import.

### Negative & Trade-offs

- **Scaffolding, not landed.** No non-test caller in this tree imports a
  dma-buf; the consumer is an out-of-tree compositor. The ledger says so.
- The BT.2020 path is selected by test-visible state but not pixel-asserted:
  a BT.2020-tagged import also takes the colour-params decode, whose expected
  output the test would have to re-derive. The BT.709 path, the plane binding
  and the matrix switch (through the mutation) are pinned.
- The disjoint path is untested on the development driver (Intel ARL, Mesa),
  which refuses `DISJOINT` for linear NV12; the test accepts that refusal.
- Full-range YCbCr and BT.601 are not expressible. A producer that needs them
  is a new descriptor field, not an inference.
- `samplerYcbcrConversion` is not enabled. Per-plane views of a multi-planar
  image do not require it; this was not re-verified under validation layers,
  which are not installed on the development machine.

---

## Rejected Alternatives & Negative Knowledge

### 1. `VkSamplerYcbcrConversion`
- **Why considered**: The hardware does the conversion and chroma
  reconstruction.
- **Why rejected**: A conversion must be an immutable sampler baked into the
  descriptor set layout, which the single bindless heap does not have. It would
  add a pipeline variant per conversion for one image class.

### 2. Map the planar formats in `optics_gfx_format_to_vk`
- **Why considered**: One table.
- **Why rejected**: It made every unrelated path accept them (see Context). The
  table answers "which VkFormat is this single-plane format"; planar formats
  have no such answer.

### 3. Pick the matrix from the format (P010 ⇒ BT.2020)
- **Why considered**: Most P010 content is HDR10.
- **Why rejected**: 10-bit SDR BT.709 exists, and NV12 BT.2020 exists. The
  producer already states the gamut in the colour tag the import takes.

### 4. Keep the Rust variants and add `import_dmabuf_planes`
- **Why considered**: No caller breaks.
- **Why rejected**: Six spellings of one C call, one of them wrong about fd
  ownership. The descriptor rule applies to bindings too.

---

## Links

- Related Standards: [Architecture](../dev/standards/architecture.md),
  [API design](../dev/standards/api-design.md), [Testing](../dev/guides/testing.md)
- Header: `libs/gfx/include/optics/gfx/dmabuf.h`
- ADR Index: [ADR Index](index.md)
