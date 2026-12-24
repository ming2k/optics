---
id: ADR-0199
title: "Shader contracts are complete: vertex inputs, colour outputs, and every layout is tied to the artifact"
status: superseded
date: 2026-12-04
scope: [gfx, tools, crates/optics-build, tests, docs]
amends: [ADR-0197]
superseded_by: ADR-0210
negative_knowledge: true
---

# ADR-0199: Shader contracts are complete: vertex inputs, colour outputs, and every layout is tied to the artifact

- Status: Superseded by [ADR-0210](0210-retire-optics-sc-and-pure-spirv-shader-boundary.md)
- Date: 2026-12-04
- Deciders: Optics Architecture Working Group
- Consulted: `libs/gfx` (shader modules, graphics pipeline, canvas, tile compute),
  `tools/optics-sc`, `crates/optics-build`, `crates/optics-gfx-sys`
- Informed: Core Engineering
- Amends: [ADR-0197](0197-shader-support-three-layer-contract-and-offline-compiler.md)
  (the offline artifact now carries the graphics interface and proves its push
  offsets against SPIR-V)
- Depends on: [ADR-0156](0156-slang-first-shader-architecture.md),
  [ADR-0182](0182-published-bindless-contract-and-custom-effect-seam.md),
  [ADR-0183](0183-retired-capability-claims.md)

---

## Context and Problem Statement

ADR-0197 made the compute seam complete: bindings, push extent, workgroup,
storage format and contract ABI are reflected into a generated header, and a
pipeline takes a validated module instead of untyped bytes. Three silent
mismatches survived that design, and one of them was a real defect rather than a
theoretical one.

1. **A graphics pipeline's vertex interface was outside the contract.**
   `optics-sc` reflected descriptor bindings and push constants but not the
   vertex shader's inputs or the vertex→fragment varyings.
   `optics_gfx_graphics_pipeline_desc.vertex_binding` was transcribed by hand,
   and a shader reading location 0 as `float2` could be paired with a pipeline
   declaring location 0 as `float3`, or with no binding at all. A fragment
   shader could consume a location the vertex shader never wrote, or consume it
   at a different width. The first frame then read whatever the driver happened
   to fetch.

2. **A fragment shader's colour outputs were outside the contract.**
   gfx exposes one colour attachment. A fragment shader writing zero or several
   `SV_Target` values was accepted until `vkCreateGraphicsPipelines` or, worse,
   produced a frame whose extra outputs were silently ignored.

3. **Host-owned push layouts had no mechanical tie.**
   The ten canvas draw shaders share `optics_gfx_canvas_push`, so ADR-0197
   deliberately did not generate ten disagreeing structs. The generated header
   stated only the extent, which meant a shader field could move while the C
   union kept its old offsets. The opposite was also true: tile compute shaders
   own their blocks, yet their hosts still transcribed the struct by hand
   (`test_tile_gpu_compute.c` carried a copy of `canvas_tile_raster.comp`'s push
   block).

4. **Reflection is not the bytecode.**
   While adding the canvas offset ties, `canvas_sdf.frag.slang` used
   `[[vk::offset(32)]]` on a pointer field. Slang's reflection JSON reported
   offset 0 while the emitted SPIR-V correctly carried offset 32. The tool
   believed the JSON, so the artifact's declared push extent was 8 bytes instead
   of 40. Nothing failed, because this shader's layout was host-owned and the
   host never read the declared offset. A generated struct would have been
   wrong in exactly the same way with no diagnostic.

5. **The Rust path was claimed but not exercised.**
   `optics-sc --out-rs` existed, but no build or test used it. Its first
   generated literal was `0u`, which is not Rust; `optics-build` offered no
   shader helper at all, and `optics-gfx-sys` did not bind `<optics/gfx/shader.h>`.

---

## Decision

### 1. Reflection owns the graphics interface

`tools/optics-sc/reflect.c` now extracts:

- every vertex input: `binding.index` is the location and the type is mapped to
  one of `OPTICS_GFX_FORMAT_R32/RG32/RGB32/RGBA32_SFLOAT`. A non-float32 input
  is rejected by name; gfx exposes no integer vertex format to disagree about.
  The list is sorted by location, and a duplicate location is a build error.
- the fragment colour-output count. A single returned value is one output; a
  struct counts its `SV_TARGET*` / `varyingOutput` fields and ignores
  `SV_Depth`. Exactly one is required, because a gfx graphics pipeline has one
  colour attachment.

The same pass collects the stage-boundary interface: every vertex output and
fragment input is reflected with its location, component count and scalar class
(`float32`, `sint32`, `uint32`). A graphics pipeline requires every fragment
input to have a vertex output at the same location, with the same component
count and scalar class; extra vertex outputs are legal, an extra fragment input
is not.

The generated header carries `_VERTEX_INPUT_COUNT`, `_COLOR_OUTPUT_COUNT`,
`_VERTEX_OUTPUT_COUNT`, `_FRAGMENT_INPUT_COUNT`, per-variable location/format/
component/scalar macros, and the same facts inside `_MODULE_DESC`'s `info`.
`optics_gfx_shader_info` gained `vertex_input_count`,
`vertex_attributes[]`, `color_output_count`, `vertex_output_count`,
`fragment_input_count`, `vertex_outputs[]` and `fragment_inputs[]`;
`optics_gfx_shader_module_create` validates their shape and stage, and
`optics_gfx_graphics_pipeline_create` compares the vertex inputs with
`vertex_binding` and the two varying lists with each other.

The comparison is exact set equality over locations and component counts: a
zero-input shader must receive no binding, a binding with an extra attribute is
rejected, and a location whose format supplies a different number of components
is rejected. A narrower packed format with the same component count is legal
(for example `RGBA8_UNORM` for a `float4` input), because Vulkan converts it;
stride and byte offsets remain the caller's.

### 2. Every push layout is tied, even when the host owns it

For the shared canvas block, `optics-sc` emits the reflected offset of every
field even under `--no-push-struct`. `libs/gfx/src/canvas/renderer.c` includes
the generated headers and `static_assert`s the union members against them:
`grad_from`, `stops`, `color_params_address`, `image_dst`, `vector.tile_dispatch`,
`sdf`, and the output resolve's separate struct. A shader field that moves now
fails the C build.

For blocks a shader owns (the tile compute kernels and the effects),
`push_struct` is enabled and the host uses the generated struct. The tile
raster test and the tile dispatch sites in `backend_vk.c` no longer declare a
second copy.

### 3. SPIR-V is the authority for offsets

`optics-sc` parses `OpVariable` (PushConstant), `OpTypePointer`, `OpTypeStruct`
and `OpMemberDecorate Offset` from the bytecode it already reads, and compares
the result with the reflection offsets before emitting anything. A disagreement
names the field and tells the author to spell padding as explicit fields. The
one in-tree use of `[[vk::offset]]` on a pointer is replaced by four padding
fields, which both reflection and SPIR-V describe identically.

`--no-spirv-val` is removed. ADR-0156 and ADR-0197 both said validation is not
optional; an escape hatch is an escape hatch from the claim, not from the
problem.

### 4. The Rust path is a first-class caller

`crates/optics-build` gains `compile_shader`, `ShaderCompile`, `ShaderStage`,
`shader_tool`, `shader_dir` and `shader_contract`. It discovers
`optics-gfx-shaders` through `pkg-config`, falls back to an
`OPTICS_BUILD_DIR`/source-checkout Meson tree, emits `cargo:rerun-if-changed`
for the source and contract, and returns `optics-sc`'s diagnostics verbatim.
`--out-rs` now emits valid Rust (`usize`, `u32`, `[u32; 3]` without C's `u`
suffix), and `optics-gfx-sys` binds `<optics/gfx/shader.h>`.

---

## Alternatives Considered

- **Keep the vertex binding hand-written.** Rejected: the interface is exactly
  the kind of fact the build already knows. A hand-written binding is a second
  description of the shader, and the only feedback is a wrong pixel.
- **Validate only missing attributes, not extra ones.** Rejected: an extra
  attribute is a caller who believes the shader reads something it does not.
  Set equality is the only rule that needs no explanation.
- **Generate per-shader structs for canvas too.** Rejected in ADR-0197 and
  again here: ten structs would be ten descriptions of one block. Offset macros
  plus host `static_assert`s tie the same bytes without pretending the shader
  structs are independent.
- **Parse `internal.h` in the tool.** Rejected: a C parser in a build tool is a
  larger dependency and a second source of truth. The C compiler already checks
  `offsetof`; the tool only has to emit the number.
- **Trust `slangc -reflection-json`.** Rejected by the defect above. The
  reflection JSON is convenient, but the driver reads SPIR-V; the two are now
  compared at build time.
- **Keep `--no-spirv-val` for broken environments.** Rejected: a build that
  cannot validate should say so and stop, not bless an unvalidated module.

---

## Consequences

### Positive

- A graphics pipeline cannot silently disagree with its vertex shader about
  location or component count, or with its fragment shader about colour outputs.
- Canvas shader fields and the shared C union cannot drift without a compile
  error.
- The tile compute push blocks are generated, so their tests and dispatch sites
  stop keeping a second copy.
- A `slangc` reflection defect is caught by the tool before it becomes a
  pipeline layout.
- A Cargo consumer can compile a shader with the same rule Meson uses, and the
  generated Rust actually compiles.

### Negative & Trade-offs

- `optics_gfx_shader_info` grows by 16 vertex attributes and 32 varying entries
  (16 vertex outputs, 16 fragment inputs). That is host-side state copied with a
  module; it does not touch the shader ABI.
- Vertex attributes are float32 only. This is a gfx format limitation, and the
  tool now says so instead of silently emitting an impossible expectation.
- A zero- or multi-output fragment shader is rejected at build time. When gfx
  gains multiple render targets, the tool's rule changes with the pipeline API,
  not around it.
- `optics-sc` now knows four SPIR-V instruction shapes. They are the four that
  describe a push block, and the alternative is trusting a source that has
  already lied once.
- `OPTICS_GFX_SHADER_ABI` is unchanged: bindings, handle layout and the push
  budget did not move. The artifact schema and the host struct grew, which is a
  rebuild, not a contract bump.

---

## Validation

| Claim | Pinned by | Status |
| --- | --- | --- |
| Vertex inputs are reflected with location and float32 format | `tools/optics-sc/reflect.c`; `TRIANGLE_ATTR_VERT` header in `tests/gfx/integration/test_graphics_pipeline.c` | landed |
| A pipeline binding must equal the shader's inputs | `test_graphics_pipeline.c`: correct binding, packed RGBA8 for float4, missing binding, wrong component count, extra attribute | landed |
| A fragment shader must write exactly one colour output | `reflect_fragment_outputs`; `graphics_pipeline_create`; `test_graphics_pipeline.c` info assertion | landed |
| Every fragment input has a matching vertex output by location, components and scalar class | `reflect_vertex_outputs` / `reflect_fragment_inputs`; `varyings_match`; `test_graphics_pipeline.c` missing-output, wrong-component and wrong-scalar cases | landed |
| Canvas union offsets are tied to every generated header | `renderer.c` `static_assert`s over 20 reflected fields | landed |
| Tile compute push blocks are generated, not transcribed | `push_struct : true` in `libs/gfx/meson.build`; `backend_vk.c`; `test_tile_gpu_compute.c` | landed |
| Reflection and SPIR-V cannot disagree about a push offset | `spirv_push_layout` / `check_push_layout_against_spirv`; every in-tree shader is rebuilt by it | landed |
| Validation cannot be skipped | `--no-spirv-val` removed from `optics-sc` | landed |
| `--out-rs` is valid Rust | `tests/gfx/integration/test_rust_shader_artifact.sh` includes it in a module and compiles it with `rustc --edition 2024` (`shader_rust_artifact` in the `tooling` suite) | landed |
| A Cargo build script can compile a shader without restating flags | `crates/optics-build/src/shader.rs`; `cargo test -p optics-build` | landed |

---

## References

- Amends: [ADR-0197](0197-shader-support-three-layer-contract-and-offline-compiler.md)
- Depends on: [ADR-0156](0156-slang-first-shader-architecture.md),
  [ADR-0182](0182-published-bindless-contract-and-custom-effect-seam.md),
  [ADR-0183](0183-retired-capability-claims.md)
- Guide: [`docs/how-to/write-a-custom-effect.md`](../how-to/write-a-custom-effect.md)
- ADR Index: [ADR Index](index.md)
