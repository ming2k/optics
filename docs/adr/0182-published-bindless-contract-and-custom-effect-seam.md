---
id: ADR-0182
title: "Publish the bindless descriptor contract and the custom-effect seam"
status: accepted
date: 2026-11-29
scope: [gfx, docs, examples, tests]
amends: [ADR-0174]
superseded_by: null
negative_knowledge: true
---

# ADR-0182: Publish the bindless descriptor contract and the custom-effect seam

- Status: Accepted
- Date: 2026-11-29
- Deciders: Optics Architecture Working Group
- Consulted: gfx core, gfx effect, docs, examples
- Informed: Core Engineering
- Amends: [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) (consequence 1: "compose custom effects outside the core stack" is now specified and demonstrated, not merely asserted)
- Depends on: [ADR-0003](0003-bindless-handle-packing.md), [ADR-0008](0008-image-effect-pipeline.md), [ADR-0069](0069-color-management.md), [ADR-0147](0147-deferred-effect-passes.md), [ADR-0156](0156-slang-first-shader-architecture.md)

## Context

ADR-0174 retired the branded surface materials and left gfx as mechanism: a
bindless heap, compute pipelines, a frame pass plan, and the effect runtime. Its
consequence section promised that "callers can compose custom effects outside the
core stack". Four things made that promise unkeepable in practice.

1. **The shader-visible contract was private.** The four descriptor bindings
   lived in `libs/gfx/src/core/internal.h` as
   `OPTICS_GFX_BINDLESS_BIND_*` — an internal header, never installed. Every
   shader in the tree hardcoded `[[vk::binding(0, 0)]] Texture2D u_sampled[]` and
   masked handles with the literal `0x0FFFFFFF`. A caller writing a custom effect
   could only learn the contract by reading gfx's source and copying a shipped
   shader. The host accessors that publish the *packing* rule
   (`optics_gfx_bindless_handle_pack` and friends) did not exist at all.

2. **Binding 3 was unreachable.** The heap declares four bindings, the third of
   which is `STORAGE_BUFFER` with 4096 slots. The public API exposed registration
   for sampled images, storage images, and samplers — but **not** for buffers.
   A caller wanting a per-dispatch table (bodies, instances, a palette) had to
   invent a buffer-device-address path, because the descriptor path gfx itself
   sized for was closed.

3. **The push-constant budget was private.** `OPTICS_GFX_DEVICE_REQUIRED_PUSH_BYTES`
   (160) lives in `internal.h`, yet `optics_gfx_device_create` rejects any host
   that reports less. A shader could therefore rely on 160 bytes on every device
   gfx accepts, and had no way to know the number.

4. **Nothing in the tree demonstrated the seam.** `optics_gfx_frame_register_pass`
   had exactly one caller class: gfx's own effects, plus the tests that exercise
   them. The former `examples/getting_started/compute_pass.c` (subsequently
   retired in favour of `custom_effect.c`) recorded one-shot compute into
   its own command buffer and never joined the frame plan. There was no
   `docs/how-to/` guide for writing an effect. So "compose custom effects outside
   the core stack" was a claim with no executable example and no stated contract —
   the definition of a declaration without teeth
   (`docs/dev/standards/adr.md`, "Status Claims Must Be Checkable").

The observable consequence: the only two answers available to a caller who wants
a surface look were "reintroduce a retired library" (forbidden by ADR-0174) or
"reverse-engineer gfx's internals" (not a contract). Both are failures of this
repository, not of the caller.

## Decision

### 1. The bindless descriptor contract is public ABI

`<optics/gfx/vulkan.h>` publishes:

- `optics_gfx_bindless_binding` — the four binding numbers as a typed enum
  (`SAMPLED_IMAGE = 0`, `STORAGE_IMAGE = 1`, `SAMPLER = 2`,
  `STORAGE_BUFFER = 3`, `COUNT = 4`), plus `NONE` as the "no binding" sentinel.
  Values are ABI: append only, never renumber.
- `OPTICS_GFX_BINDLESS_BINDING_SHIFT` (28), `OPTICS_GFX_BINDLESS_SLOT_MASK`
  (`0x0fffffff`), `OPTICS_GFX_BINDLESS_SLOT_LIMIT`.
- `optics_gfx_bindless_handle_pack`, `..._handle_binding`, `..._handle_slot` —
  the host half of the packing rule the shaders implement.

`<optics/gfx/core.h>` publishes `OPTICS_GFX_PUSH_CONSTANT_BYTES` (160), the
figure `optics_gfx_device_create` enforces. `OPTICS_GFX_DEVICE_REQUIRED_PUSH_BYTES`
becomes an alias of it with a `static_assert` pinning the value, so the internal
name and the public guarantee cannot diverge.

Internal code names bindings through the public enum. A renumbering attempt now
fails to compile everywhere at once instead of silently disagreeing with every
shader.

### 2. The shader half ships as an installed header

`<optics/gfx/shaders/optics_gfx_bindless.slang>` declares the four arrays,
`OPTICS_GFX_BINDLESS_SLOT_MASK`, and the helper functions
`optics_gfx_bindless_sample` / `_fetch` / `_store` / `_slot` / `_binding`.
It is installed alongside `optics_gfx_sdf.slang` and
`optics_gfx_vector_eval.slang`, for the same reason ADR-0118 installed those:
one definition, consumed by in-tree and out-of-tree shaders alike.

The storage array carries ONE format per pipeline — `rgba8` by default,
`rgba16f` under `OPTICS_GFX_BINDLESS_STORAGE_RGBA16F` — mirroring the two SPIR-V
variants every gfx effect already ships (ADR-0069). Mixing formats in one
pipeline stays undefined, and the guide says so.

Every in-tree shader now includes this header instead of restating bindings and
masks: the canvas fragment shaders, the glyph run shader, and the three effect
kernels. The tree no longer contains a second copy of the contract to drift.

### 3. Binding 3 becomes reachable

`optics_gfx_bindless_register_storage_buffer(d, desc, out)` with
`optics_gfx_bindless_storage_buffer_desc` (`type`/`next`, `buffer`, `offset`,
`range`). It validates:

- `sType` and a null `next`;
- a non-null, non-empty buffer;
- `offset` inside the buffer;
- `range == VK_WHOLE_SIZE`, or a non-zero range that stays inside the buffer.

Out-of-window requests return `OPTICS_GFX_ERROR_OUT_OF_RANGE` rather than writing
a descriptor the driver may accept and the shader then read out of bounds.
`range = 0` is **not** "the whole buffer" — `VK_WHOLE_SIZE` is.

`optics_gfx_bindless_release` now reports a handle that names no binding
(`OPTICS_GFX_ERROR_INVALID_ARGUMENT` in the thread-local slot) instead of
returning silently, matching the refuse-and-log rule ADR-0131 established for
double releases.

### 4. One conformance test pins both halves

`tests/gfx/integration/test_bindless_contract.c` dispatches
`optics_gfx_bindless.slang` — the installed header, nothing else — against the
published host accessors in one submission:

- the accessors match the documented packing, checked against literals rather
  than against each other;
- `OPTICS_GFX_PUSH_CONSTANT_BYTES` is a legal pipeline layout, and one byte past
  the device's actual limit is refused;
- a kernel that reads binding 0 through binding 2 and writes binding 1 lands
  its pixels where the contract says;
- binding 3 is reachable and its window validation refuses every out-of-range
  shape.

A change to either half alone fails this test.

### 5. The seam is demonstrated, not asserted

- `examples/getting_started/custom_effect.c` — capture → blur → a caller-owned
  compute effect registered with `optics_gfx_frame_register_pass` and required
  with `optics_gfx_frame_require_pass` → composite → PPM. Headless, ~330 lines,
  no private headers.
- `docs/how-to/write-a-custom-effect.md` — the whole path, the contract tables,
  the failure modes, and a troubleshooting table keyed to the error codes the
  API actually returns.

### 6. `optics_gfx_effect.h` states the operator/look boundary

The header comment now says what the module is (mechanism: blur, shadow), names
the published seam a caller's look uses, states the push-constant budget, and
records that named commercial OS surfaces are permanently out of scope. The
stale "Intended consumers: material … ADR-0063" text and the phantom `tone-map`
are gone.

## Consequences

### Positive

- A caller can write a surface look without reading gfx's source: the binding
  numbers, the mask, the helper functions, and the budget are all installed.
- Binding 3 stops being a dead 4096-slot allocation, and the descriptor path
  exists as an alternative to BDA for per-dispatch tables.
- The contract has a mechanical pin (`bindless_contract`), so it is a guarantee
  rather than a description. This is exactly what ADR-0174's consequence 1
  needed and lacked.
- Every in-tree shader gets simpler: no duplicated mask literals, no duplicated
  binding declarations.
- `library_purity`'s install-header rule now covers the new snippet
  automatically, so it cannot be added without being installed.

### Negative & Trade-offs

- **The binding numbers are ABI forever.** Renumbering is now a breaking change
  for every out-of-tree shader, not just for gfx. The enum and the explicit
  "append only" comment are the mechanism; there is no version negotiation on a
  shader-side constant.
- `vulkan.h` grew by ~60 lines of contract. Callers who never write a shader pay
  for documentation they don't need — accepted, because the alternative was
  leaving the contract unstated.
- The storage-image format rule (one format per pipeline) is a real restriction
  on a custom effect: a caller wanting both 8-bit and 16F outputs needs two
  pipelines. This mirrors gfx's own arrangement and is documented rather than
  hidden.
- `optics_gfx_bindless_register_storage_buffer` borrows the buffer; gfx cannot
  know when the caller releases it. Releasing the underlying buffer while a
  submission may still index the handle remains the caller's responsibility,
  stated on the descriptor.

## Rejected Alternatives & Negative Knowledge

### 1. Keep the bindings internal and point callers at a shipped shader to copy

- **Why considered**: zero API surface, no ABI commitment, no new install rule.
- **Why rejected**: it makes "copy `effect_blur.comp.slang`" the contract. Any
  change to a shipped shader then silently changes what a copy-paste contract
  means, and there is no way to state which parts of that file are contract and
  which are implementation. It also fails the ADR-0174 test: an out-of-tree
  consumer cannot verify anything, because the numbers have no published source.

### 2. Expose the bindless `VkDescriptorSetLayout` and let callers write their own shaders against it

- **Why considered**: no new constants at all — `optics_gfx_device_bindless_layout`
  already exists.
- **Why rejected**: a `VkDescriptorSetLayout` is opaque at shader-authoring time.
  The binding numbers are already fixed by the layout; publishing the layout
  without publishing the numbers leaves the caller to dump SPIR-V or guess.
  Publishing the numbers *is* the information, and it costs four `#define`s.

Since ADR-0063 moved the material library out of gfx, the layout has been the
de-facto ABI; ADR-0182 only makes that explicit. Nothing here changes what a
running shader sees.

### 3. Add a general "custom pass" wrapper object that owns pipelines and slots

- **Why considered**: a `optics_gfx_custom_effect` handle with `create`/`apply`
  would hide `frame_register_pass`'s descriptor plumbing.
- **Why rejected**: it would be a second effect runtime — a filter object that
  owns a pipeline, a per-slot output, and a plan registration — duplicating
  `optics_gfx_blur_filter`'s ownership model for every possible look, while
  encoding no look. Every cost of the retired material library (slot management,
  pipeline pre-warm policy, pitch about output formats) with none of its value.
  The seam stays three public calls: create a pipeline, register a pass, require
  it.

### 4. Restore a material library so the look has a home

- **Why considered**: it is the shortest path to a pixel on screen.
- **Why rejected**: ADR-0174 retired it for a reason that has not changed, and
  `tools/check_library_purity.py` rejects the directory. The look is the
  product's identity; the library is the mechanism. ADR-0182 is what makes the
  second sentence actionable.

### 5. Publish `OPTICS_GFX_DEVICE_REQUIRED_PUSH_BYTES` as-is and keep the internal name

- **Why considered**: one less alias.
- **Why rejected**: `REQUIRED_…_BYTES` describes what gfx demands of a device,
  which is library-implementation language. A shader author needs "the budget you
  may size to". Two names for one number is acceptable *only* with a
  `static_assert` tying them together, which is what landed: the internal macros
  is now defined as the public one, and the value cannot drift.

## Links

- Related Standards: [Architecture](../dev/standards/architecture.md), [API Design](../dev/standards/api-design.md)
- Related: [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md), [ADR-0147](0147-deferred-effect-passes.md), [ADR-0003](0003-bindless-handle-packing.md)
- How-To: [Write a custom image effect](../how-to/write-a-custom-effect.md)
- Example: `examples/getting_started/custom_effect.c`
- Test: `tests/gfx/integration/test_bindless_contract.c`
- ADR Index: [ADR Index](index.md)
