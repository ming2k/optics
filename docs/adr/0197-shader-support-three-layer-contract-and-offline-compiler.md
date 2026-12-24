---
id: ADR-0197
title: "Shader support is three layers — contract, offline compiler, runtime artifact consumer"
status: superseded
date: 2026-12-05
scope: [gfx, build-system, tools, docs, examples, tests]
amends: [ADR-0182, ADR-0156, ADR-0173]
superseded_by: ADR-0210
negative_knowledge: true
---

# ADR-0197: Shader support is three layers — contract, offline compiler, runtime artifact consumer

- Status: Superseded by [ADR-0210](0210-retire-optics-sc-and-pure-spirv-shader-boundary.md)
- Date: 2026-12-05
- Deciders: Optics Architecture Working Group
- Consulted: `libs/gfx` (RHI, compute, effect, canvas), build system, tooling,
  Rust bindings (`crates/optics-build`, `crates/optics-gfx-sys`)
- Informed: Core Engineering
- Amends: [ADR-0182](0182-published-bindless-contract-and-custom-effect-seam.md)
  (the published seam gains a machine-readable contract and a compiler driver),
  [ADR-0156](0156-slang-first-shader-architecture.md) (one compiler authority,
  now also one *driver* authority), [ADR-0173](0173-retire-vault-and-compat-scaffolding-strokes-as-contours.md) (the generated-header
  fallback stays retired; the generated header this ADR adds is a *reflection*
  artifact, not a `#embed` substitute)
- Depends on: [ADR-0006](0006-no-runtime-rhi.md), [ADR-0147](0147-deferred-effect-passes.md),
  [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md),
  [ADR-0183](0183-retired-capability-claims.md)

---

## Context and Problem Statement

Optics supports custom shaders today in the sense that a caller *can* write one.
What it does not do is make writing one a supported product surface. The shader
path is three artifacts and a paragraph of prose:

1. **A published contract with no machine-readable form.**
   `optics_gfx_bindless.slang` restates the four binding numbers, the handle mask
   and the storage-image format as `static const` values
   (`libs/gfx/include/optics/gfx/shaders/optics_gfx_bindless.slang:45-63`), while
   the same numbers exist a second time as a C enum
   (`libs/gfx/include/optics/gfx/vulkan.h:119-133`) and a third time as
   `OPTICS_GFX_PUSH_CONSTANT_BYTES` (`libs/gfx/include/optics/gfx/core.h:1460`).
   Nothing links the three. "Append only, never renumber" is a comment.

2. **A pipeline factory that receives untyped bytes.**
   `optics_gfx_compute_pipeline_create` takes `const uint32_t *spirv` plus
   `spirv_word_count`, `entry_point` and `push_constant_bytes`
   (`libs/gfx/include/optics/gfx/compute.h:29-35`); the graphics variant takes
   four more shader fields (`vulkan.h:328-359`). Three of those values are
   derivable from the bytes and one — the storage-image format — is not
   derivable at all. A mismatch is therefore invisible until it is a black
   frame, which the how-to documents as a troubleshooting row
   (`docs/how-to/write-a-custom-effect.md:230`).

3. **A build recipe published as prose.** The only way to compile a custom
   effect is to copy eighteen lines of Meson out of the how-to
   (`docs/how-to/write-a-custom-effect.md:100-117`), including
   `-target spirv -profile spirv_1_6 -Wno-41012` and two `-I` paths. The
   in-tree example carries a *third* copy of the same recipe
   (`examples/getting_started/meson.build:19-38`), and `libs/gfx` a fourth
   (`libs/gfx/meson.build:92-149`). Four copies of one rule is four places for
   it to drift.

The consequences are measurable rather than stylistic:

- **The push-constant layout is transcribed by hand, twice.** The author writes
  a Slang `struct PushConstants`, then re-types it in C and pins the result with
  `static_assert`/`offsetof` (`libs/gfx/src/canvas/internal.h:630-683` is gfx's
  own version of that ritual). Nothing detects a transposed field of the same
  type until pixels are wrong.
- **Variants are a filename convention.** `effect_blur_16f.comp.spv` exists
  because a macro was defined for a second `custom_target`
  (`libs/gfx/meson.build:130-133`), selected at runtime by re-deriving intent
  (`libs/gfx/src/effect/effect.c:32-45`). Each new variant is a new file name, a
  new `#embed`, a new array and a new `if`.
- **Embedding boilerplate is hand-written ~20 times** across
  `libs/gfx/src/canvas/renderer.c:20-59` and `libs/gfx/src/effect/effect.c:32-45`.
  Adding one shader edits four places.
- **Cross-language consumers pay a defect tax.** A Rust consumer that reaches for
  `include_bytes!` gets an `align 1` array and hands gfx a misaligned pointer;
  `crates/optics-build` is a link/pkg-config helper only and offers no shader
  path at all (`crates/optics-build/src/lib.rs:1-7`).
- **The documentation has already rotted in exactly this area.**
  `docs/dev/cross-platform.md:24` still advertises `-Dshader_embed=auto` and an
  automatic generated-header fallback; the option no longer exists in
  `meson_options.txt` and ADR-0173 deleted the mechanism. A contract that lives
  in prose decays silently — this ADR's reason for existing is to stop repeating
  that.

The ordinary shader debug loop is also absent: `libs/gfx/meson.build:93` compiles
every shader without `-g`, so a captured frame shows SPIR-V assembly in a
debugger, not source lines.

---

## Decision Drivers

1. **A shader's product is an artifact, not a file.** The unit that must be
   maintained together is `{bytecode, push layout, workgroup, storage format,
   contract version}`. Producing them separately is the defect.
2. **One rule, one implementation.** Today that rule exists four times. It must
   exist once and be *called* by Meson, Cargo, CMake and hand-written builds.
3. **The runtime library stays a runtime library.** No compiler, no reflection,
   no file I/O in `liboptics_gfx` (ADR-0006). Whatever the build can prove must
   not be re-proved at run time, and whatever the build proves must not require
   a parser in C to read.
4. **Every claim is checkable by a machine.** A binding number, a budget, a
   layout or a format is enforced by `static_assert`, by a validation gate, or by
   a test — never by a paragraph a reader has to remember (ADR-0183).
5. **Zero extra dependencies for a downstream project.** If a project can link
   `liboptics_gfx`, it has a C23 compiler; a shader toolchain must not add a
   language runtime on top of that.
6. **Fail at the earliest possible phase.** Compile time before link time, link
   time before pipeline creation, pipeline creation before the first frame,
   first frame before a black screen.

---

## Decision

Shader support is three layers with one-directional dependencies. The runtime
never knows about the other two.

```text
┌── Contract ────────────────────────────────────────────────────────┐
│ pkg-config module `optics-gfx-shaders` — NOT a library, NO .a       │
│   <optics/gfx/shaders/optics_gfx_abi.h>   preprocessor-only numbers │
│   optics_gfx_bindless.slang               the four arrays + helpers │
│   optics_gfx_sdf.slang                    shared analytic field      │
│   optics_gfx_vector_eval.slang            shared curve kernel        │
│   pkg-config variables: shaderdir, shader_abi, push_constant_bytes,  │
│                         optics_sc                                    │
└────────────────────────────────────────────────────────────────────┘
        │ read at build time                       │ #include in shaders
┌── Toolchain ───────────────────────────────────────────────────────┐
│ `optics-sc` — one native C23 executable, installed to bindir        │
│   compile (the only place slangc is invoked)                        │
│   reflect (slangc -reflection-json + spirv-val)                     │
│   emit    (.spv + .shader.h + optional .rs + .shader.json sidecar)  │
│   check   (validates a shipped artifact against installed contract) │
│ Calls: slangc, spirv-val. Depends on: libc. Nothing else.            │
└────────────────────────────────────────────────────────────────────┘
        │ produced artifacts
┌── Runtime ─────────────────────────────────────────────────────────┐
│ liboptics_gfx — consumes typed, self-describing artifacts           │
│   optics_gfx_shader_module  (bytecode + reflected facts, validated)  │
│   pipeline factories take modules, not pointers                      │
│ No compiler. No reflection. No source paths. No file I/O.            │
└────────────────────────────────────────────────────────────────────┘
```

### 1. The contract is a pkg-config module, not a third library

`optics-gfx-shaders` publishes headers and variables; it links nothing. A
library would put an empty node on the dependency graph that ADR-0170/0177 make
authoritative, and would force every consumer's `Requires.private` to name
something with no code.

`optics_gfx_abi.h` is preprocessor-only so both C and Slang can include it
(fragment in bold is the whole idea):

```c
#define OPTICS_GFX_SHADER_ABI                     1
#define OPTICS_GFX_SHADER_BINDING_SAMPLED_IMAGE   0
#define OPTICS_GFX_SHADER_BINDING_STORAGE_IMAGE   1
#define OPTICS_GFX_SHADER_BINDING_SAMPLER         2
#define OPTICS_GFX_SHADER_BINDING_STORAGE_BUFFER  3
#define OPTICS_GFX_SHADER_BINDING_COUNT           4
#define OPTICS_GFX_SHADER_SLOT_SHIFT              28
#define OPTICS_GFX_SHADER_SLOT_MASK               0x0fffffffu
#define OPTICS_GFX_SHADER_PUSH_CONSTANT_BYTES     160
```

The C enum in `vulkan.h` and the `static const` values in
`optics_gfx_bindless.slang` keep their spellings and stop holding the numbers:
the enum is `static_assert`-ed equal to the macro, and the Slang constants are
initialised from it. One number, two aliases, two compile-time ties.

`shader_abi` is bumped whenever a binding, a handle layout or the push budget
changes. It travels three ways: as a `.pc` variable, as the macro the generated
header asserts against, and as `optics_gfx_shader_module.info.contract_abi`.

### 2. `optics-sc` is the only driver, and it is a native C23 executable

Chosen over a script so that a downstream project needs exactly one toolchain:
the C compiler it already uses to link the library. No Python, no Cargo, no
Node — the same reasoning that makes `wayland-scanner` a native binary rather
than a Python package.

```text
optics-sc build  --slangc P --source S --stage {vertex|fragment|compute}
                 --entry main --contract ABII_H
                 --out-spv F --out-c F [--out-rs F] [--out-json F]
                 [--define D]... [--include DIR]... [--debug] [--variant NAME]
optics-sc check  --contract ABII_H --spv F [--json F]
optics-sc version
```

`build` fixes internally what a caller must never choose:
`-target spirv -profile spirv_1_6 -Wno-41012`, the debug pair (`-g -O0`) when
`--debug` is passed, and `-reflection-json` into a temporary file.

Validation is not optional: `spirv-val --target-env vulkan1.3` runs on every
artifact, and the tool fails if `spirv-val` is missing rather than skipping the
gate (ADR-0156's no-fallback stance). The tool reads the *installed*
`optics_gfx_abi.h`, not a copy of the numbers, so a stale tool cannot bless a
stale contract.

### 3. The artifact is a static header, never a parsed container

Reflection is compiled into the language the consumer writes, not into a runtime
format the C library must parse:

```c
/* custom_effect.comp.shader.h — generated, do not edit */
#define CUSTOM_EFFECT_COMP_SPV_WORDS      1034u
#define CUSTOM_EFFECT_COMP_CONTRACT_ABI   1u
#define CUSTOM_EFFECT_COMP_PUSH_BYTES     40u
#define CUSTOM_EFFECT_COMP_WORKGROUP      8u, 8u, 1u
#define CUSTOM_EFFECT_COMP_STORAGE_FORMAT OPTICS_GFX_FORMAT_RGBA8_UNORM

alignas(uint32_t) static const unsigned char custom_effect_comp_spv[] = {
#embed "custom_effect.comp.spv"
};

typedef struct custom_effect_comp_push {
    uint32_t input_handle;   /* offset 0 */
    /* … generated from reflection, scalar and vec2/vec4 fields only … */
} custom_effect_comp_push;
static_assert(sizeof(custom_effect_comp_push) == 40, "reflected push layout");
static_assert(offsetof(custom_effect_comp_push, width) == 32, "reflected push layout");
static_assert(OPTICS_GFX_SHADER_ABI == CUSTOM_EFFECT_COMP_CONTRACT_ABI,
              "shader built against a different contract");
```

Five properties follow, each replacing a documented pitfall:

| Property | Replaces |
| --- | --- |
| `push_constant_bytes` is a reflected constant | the number re-typed at every call site |
| the C push struct is generated with `static_assert`ed offsets | hand-transcription + the `static_assert`/`offsetof` ritual |
| the SPIR-V array is `uint32_t`-aligned by construction | `include_bytes!` `align 1` corruption in Rust |
| the contract ABI is asserted by the C compiler | a silent load of a v1 artifact into a v2 library |
| the storage format is a constant next to the bytes | the "black output" troubleshooting row |

The same facts are emitted as a `#[repr(C)]` Rust struct plus
`pub static SPIRV: [u32; N]` under `--out-rs`, so the Rust side has no
attribute-marking ritual either.

**Where a push struct is *not* generated, and why.** Ten canvas pipelines read
one shared push block: `optics_gfx_canvas_push` in `libs/gfx/src/canvas/internal.h`
is a struct-of-unions carrying every canvas draw's fields at fixed offsets,
because a single pipeline layout serves all of them and only the selected
fragment shader interprets the union. Generating a per-shader struct there would
produce ten disagreeing descriptions of one block. Those rows pass
`--no-push-struct`: the header states the extent (so the budget gate still runs,
and `push_constant_bytes` still comes from reflection rather than a literal) and
names the shaders' storage format, but the layout stays hand-owned and
`internal.h` keeps pinning every offset it uses. Unifying that is phase-3 work:
it needs a layout checker that compares reflection against the union, not a
second struct.

**`#embed`, not a generated byte literal.** ADR-0173 retired the generated-header
fallback for embedding; nothing here revives it. The generated header `#embed`s
the `.spv` that sits beside it in the build directory, so the bytes exist once
and the header stays small. This header is a *reflection* artifact — the thing
ADR-0173 legitimately removed was a second way to get bytes into the binary.

### 4. Variants are an index, not a suffix

```meson
effect_blur = shader_artifact('effect_blur', 'effect_blur.comp.slang',
  variants : {'rgba8' : [], 'rgba16f' : ['OPTICS_GFX_BINDLESS_STORAGE_RGBA16F']})
```

One table per shader, indexed by storage class, returns the matching artifact;
the consumer selects by format, never by file name. The second `#embed`, the
second byte array and every `is16f ? a : b` at a call site disappear.

The build still needs a distinct output stem per variant (`effect_blur` and
`effect_blur_16f`), because two artifacts are two files. What the `_16f` no
longer does is *select* anything at run time: `libs/gfx/src/effect/effect.c`
holds `effect_shader effect_blur_shaders[2]` and indexes it with the variant the
caller's input format resolved to. A `static_assert` pins index 0 to
`OPTICS_GFX_FORMAT_RGBA8_UNORM` and index 1 to `OPTICS_GFX_FORMAT_RGBA16_SFLOAT`
using each artifact's reflected `_STORAGE_FORMAT`, so swapping the two `-D`
defines in the build table is a compile error instead of a black frame.

### 5. The runtime consequence: modules, not bytes

Phase 3 lands the one public noun this ADR adds:

```c
typedef struct optics_gfx_shader_info {
    uint32_t contract_abi;
    optics_gfx_format storage_format;   /* UNDEFINED when the shader writes none */
    uint16_t push_constant_bytes;
    uint16_t workgroup[3];
    uint32_t content_hash;              /* pipeline-cache identity */
} optics_gfx_shader_info;

typedef struct optics_gfx_shader_module_desc {
    optics_gfx_struct_type type;        /* OPTICS_GFX_TYPE_SHADER_MODULE_DESC */
    const void *next;
    const uint32_t *spirv;
    size_t spirv_word_count;
    const char *entry_point;            /* nullptr ⇒ "main" */
    optics_gfx_shader_stage stage;
    optics_gfx_shader_info info;
} optics_gfx_shader_module_desc;

OPTICS_GFX_NODISCARD OPTICS_GFX_API optics_gfx_result
optics_gfx_shader_module_create(const optics_gfx_shader_module_desc *desc,
                                optics_gfx_shader_module **out);
```

`push_constant_bytes` leaves the pipeline descriptors
(`compute.h:29-35`, `vulkan.h:328-359`) and becomes a module property;
`frame_register_pass` gains one check — a module that declares
`storage_format` and an output image of a different format is
`OPTICS_GFX_ERROR_FORMAT_MISMATCH`, a new value appended to
`core.h:89-100`.

Landed in `libs/gfx/include/optics/gfx/shader.h`, `src/core/shader.c` and the two
factories; `optics-sc` also emits `<STEM>_MODULE_DESC` so no reflected fact is
re-typed at a call site.

**The declared push extent is `round_up(last_field_end, block_alignment)`, not
`last_field_end`.** Reflection reports each field's own alignment, so the block's
alignment is derivable, and rounding to it is exactly what C's `sizeof` produces
for the same fields. The difference is not cosmetic: a host pushes its whole
struct (`push_bytes = sizeof(my_push)`), and a range one padding byte short
rejects that push at `optics_gfx_compute_dispatch`. `canvas_tile_raster` is the
case that caught it — 68 bytes of fields, 72 in C. Declaring 72 accepts both, and
declaring 68 would have made a *correct* caller fail. Two variants of one shader
therefore also agree on the extent, which the effect module asserts.

### 6. Pruning is observable through counters, not warnings

A pass that nothing requires is pruned; that is correct (ADR-0147). Warning on
every culled pass would cry wolf, because conditional rendering prunes legally
on most frames. The seam is a counter:

```c
typedef struct optics_gfx_frame_plan_counters {
    uint32_t registered, executed, culled, fallbacks;
} optics_gfx_frame_plan_counters;
OPTICS_GFX_API optics_gfx_result
optics_gfx_frame_plan_stats(const optics_gfx_frame *f, optics_gfx_frame_plan_counters *out);
```

*A design-time correction*: this seam already existed when the phase was
scheduled — `optics_gfx_frame_plan_counters` and `optics_gfx_frame_plan_stats`
are shipped API, asserted today in `tests/gfx/integration/test_plan_prune.c`
(`stats.registered`, `stats.fallbacks`, and the 64/32 exact-pruning cases). The
phase therefore adds nothing here; what it adds is the format check below, which
removes the case that actually produced a silent wrong frame. A caller that
cannot sample a pending output also still gets a named error, not silence
(`vulkan.h:655-700`).

### 6b. The CPU oracle is a gate, not a claim

`tests/gfx/integration/test_canvas_consistency.c:1-16` already calls the CPU
backend "the rendering oracle". That sentence is only true while every fragment
pipeline is actually compared against it, so the scene now carries a manifest and
`tools/check_canvas_parity.py` (`lint`) enforces it:

```c
PARITY_COVERED(solid)     /* a draw in this scene uses this pipeline */
PARITY_EXEMPTED(image, "tests/gfx/integration/test_canvas_render.c",
                "the CPU backend has no host image source, so no oracle exists")
```

The gate fails on a pipeline that is uncovered, an exemption whose
`path::symbol` does not resolve, a pipeline that is both covered and exempted,
and a manifest row naming a pipeline the library does not have. The glyph
pipeline was *uncovered* until this gate existed: it is the one pipeline whose
two backends take different inputs (a sampled atlas versus host coverage), so it
is exactly where a disagreement hides. It is now covered by three
uniform-coverage cells, which keeps the probe tolerance tight — an edge inside a
quad would compare two antialiasing models rather than two backends.

The two exemptions are argued, not asserted: the image pipeline has no CPU
implementation at all (`backend_cpu.c`: "textured image draws unsupported on
CPU"), and the output pipeline is a full-screen resolve that the CPU oracle folds
into its readback, so comparing them through one scene would compare mechanisms.

### 6c. GPU objects cannot leak or vanish without being reported

While adding the swap test it was claimed that "a leaked `VkPipeline` is not
observable through any portable API". That is true of the *driver's* memory and
false of the *object*: gfx knows every handle it asks for, so it can account for
them. Two defects made it unobservable in practice:

1. **The `vk_pipeline` row tracked the wrapper, not the object.** It was acquired
   on pipeline creation and released in `*_pipeline_release`, so the row returned
   to zero *before* the retire queue destroyed anything. A `VkPipeline` destroyed
   inline (a use-after-free) and a `VkPipeline` never destroyed (a leak) were both
   invisible, and the two were indistinguishable from each other.
2. **Compute and canvas pipelines were not counted at all.** Only
   `optics_gfx_graphics_pipeline_create` acquired the row.

Both are fixed by moving every `VkPipeline` through one pair of calls
(`optics_gfx_pipeline_object_created` / `..._destroyed`, the latter also doing the
`vkDestroyPipeline`), so a factory cannot create one without accounting for it and
no teardown path can destroy one without clearing it. The row now spans exactly
the object's lifetime: acquire at creation, release when the retire queue (or the
canvas cache teardown) actually destroys it.

That makes three failure modes reportable at the device drain, where they
previously produced nothing:

| Mistake | Evidence |
| --- | --- |
| Wrapper released, object never parked (inline destroy) | the row stays live through `*_pipeline_release` — asserted between the two calls |
| Object destroyed without clearing its row | the drain report names `kind=vk_pipeline` |
| Object never destroyed at all | the same report, one row per object |

Four things the first pass got wrong, kept here because each is a shape that
recurs:

1. **It fixed an instance, not the class.** `VkPipelineLayout` has the identical
   lifecycle — three create sites, five destroy sites, zero accounting — so a
   leaked layout was exactly as invisible as a leaked pipeline had been. It now
   has its own row (`vk_pipeline_layout`) and its own chokepoint pair, created
   once per object: the canvas layout is counted in `build_canvas_layout`, not in
   the per-pipeline builder that receives it as a parameter, because one layout
   serves an entry's whole pipeline × blend matrix.
2. **A grep is not a gate.** Moving the accountancy by hand proved it *today*.
   `tools/check_gpu_object_ledger.py` (`lint`) now enforces the invariant
   mechanically, in two rules: a create call is legal only in a function that
   also calls its accountant, and a destroy call is legal only inside the
   chokepoint helper (which must call both the raw `vkDestroy*` and the ledger
   release). Both rules are self-tested on synthetic sources, because a gate that
   cannot fail is indistinguishable from no gate.
3. **The error paths each repeated their own cleanup.** Both pipeline factories
   destroyed their `VkShaderModule` temporaries by hand at every `goto fail`,
   which guarantees the next error path forgets one. They are hoisted and one
   epilogue owns them.
4. **A "defensive" branch leaked.** `pipeline_object_destroyed` returned silently
   for a null device — which would have leaked the handle *and* left the row live,
   the opposite of defending. No caller passes null, so the guard is gone and the
   signature says what it requires.
5. **Failure paths destroyed handles Vulkan never defined.** All three factories
   passed `&p->pipeline` / `&slot->layout` straight to the create call; on failure
   Vulkan leaves that output *undefined*, so the "destroy it anyway, a null handle
   is a no-op" reasoning was only true when the driver happened not to write. They
   now create into a local and assign on success, which removes the undefined
   handle from the epilogue entirely rather than reasoning about what a driver
   might leave behind.

Six: **it duplicated a published kind.** The fix above minted `vk_pipeline_layout`,
but `<optics/gfx/observe.h>` already declares `vk_layout` as "VkPipelineLayout /
VkDescriptorSetLayout". Two names for one row splits the ledger in two and is
precisely the anti-inflation rule ADR-0129 exists to enforce. The row is
`vk_layout`.

That mistake was only findable by a human reading a comment block, which is what
made it worth more than the fix: the gate now parses the closed vocabulary out of
`observe.h` and fails on any gfx kind literal that is not in it. Running it over
the tree found pre-existing rot it had never been able to see:

- three kinds in real use and absent from the vocabulary — `vk_target`,
  `vk_staging`, `vk_memory_external` — now declared;
- four kinds declared and recorded by nothing — `vk_shader`, `vk_cmd`,
  `vk_fence`, `vk_surface` — now marked `[unaccounted]` in the vocabulary, which
  makes the debt greppable and gate-enforced instead of implied;
- `ADR-0130`'s `tools/check_leaks.py`, `tools/config/leak-lanes.toml` and
  `leak-exempt.toml` do not exist, while
  `docs/dev/architecture-implementation-status.md` claimed them landed and
  restored. That row is corrected to Not landed. It is also why nothing caught a
  duplicate kind in the first place: the gate that was supposed to own this
  question was absent, and its absence was documented as its presence.

Two limits are stated rather than papered over. The rows count **objects, not
bytes**: the driver owns the objects' memory and does not report its size, so a
byte figure there would be invented (byte accounting stays on `VkDeviceMemory`).
And a row is only reported at all if the caller chained
`optics_gfx_observe_opts` with a logger — a device given only
`device_desc.log` counts leaks and reports none, which is exactly the mistake the
first version of the test made.

### 7. Hot reload is a dev-only target

`liboptics_gfx` gains no reload API in a shipped build. Replacing a pipeline
already works with what exists: create the new one, publish the pointer, release
the old one — its GPU objects retire after their submitted work completes
(`vulkan.h:369-372`). The developer loop is `-Ddev_shader_reload=true`, which
compiles `libs/gfx/src/dev/reload.c` into the library and exports exactly one
symbol (`optics_gfx_dev_module_reload`: read a `.spv` from disk, create a module
from the *generated header's* reflected facts). Everything else stays the
caller's three lines.

*Why compiled in, not a separate archive.* A separate `liboptics_gfx_dev.a`
cannot work: it needs the module's internal ownership constructor for staged
bytecode, and the library's internal symbols are hidden
(`gnu_symbol_visibility: hidden`), so the archive would either fail to link or
duplicate the module implementation. A compile-time gate inside the library is
also the mechanism the tree already uses for DevTools (ADR-0195), so there is one
pattern rather than two. The header lives at `libs/gfx/dev/reload.h` — not under
`include/` — because a public header `meson install` does not ship is a broken
include tree, which the purity gate rejects.

*Validation.* `tests/gfx/integration/test_pipeline_swap.c` is the assertion the
(a)-claim needed, and it is mutation-checked: replacing either factory's
`optics_gfx_vk_retire_pipeline` call with an inline `vkDestroyPipeline` fails it
(per-half parked counts), and `tests/gfx/integration/test_dev_shader_reload.c`
pins the helper itself — including that a same-length text file is refused by the
SPIR-V magic check rather than accepted as an empty module, which the first
version of the helper did.

### 8. What the layers may not do

| Layer | May | May not |
| --- | --- | --- |
| `text` | hand the canvas an `optics_gfx_image` | name a shader, a stage or `Vk*` |
| `window` | own surfaces and pacing | name a shader |
| `ui` | ask for "an image produced by this filter" | name a shader |
| `app` | assemble | name a shader |
| `gfx` | everything shader-shaped | carry a look (ADR-0174) |
| Canvas | draw an image produced by compute | accept an injected pipeline |

`tools/check_library_purity.py` extends its existing `.slang`-aware scan
(`tools/check_library_purity.py:27-30`) to fail on `slang` / `spirv` /
`shader_module` / `Vk` appearing under `libs/{text,window,ui,app}/include`.

---

## Consequences

### Positive

- One rule for shader compilation exists once and is called from Meson, Cargo,
  CMake and hand-written builds; the four copies collapse to one.
- Four documented pitfalls become compile-time impossibility: unresolvable push
  size, transcribed layout, misaligned bytecode, format/bytecode mismatch.
- Every canvas pipeline now has a declared relationship with the CPU oracle
  (`tests/gfx/integration/test_canvas_consistency.c:1-16`), enforced rather than
  asserted.
- A downstream project needs exactly one extra executable, built by the
  toolchain it already has.
- Shaders are debuggable: `-g -O0` in debug builds.
- `meson install` ships a consumer-usable toolchain, so the documented path is
  the path that is exercised.

### Negative & Trade-offs

- **Source and ABI break, once, pre-1.0.** `compute_pipeline_desc` and
  `graphics_pipeline_desc` lose fields; every in-tree caller migrates in the
  same commit series. No compatibility shim: a shim would let the old
  "bytes with no metadata" path live on, which is the whole problem.
- **A new tool to maintain.** ~1.5k lines of C23 plus a minimal JSON scanner.
  Accepted over a script because the alternative pushes a language runtime into
  every downstream build (see negative knowledge 1).
- **`optics-sc` is a build-time dependency of `libs/gfx`.** Building from source
  now requires `slangc`, `spirv-val` and the tool; building *against* an
  installed tree still requires none of them.
- **Push-block field support is deliberately narrow**: scalars and vec2/vec4.
  A vec3 is rejected with an explanatory error rather than silently emitted with
  a layout that disagrees with `std140`.
- `OPTICS_GFX_SHADER_ABI` must be bumped by hand when the contract changes. The
  bump is gate-checked (`tools/check_versions.py` cross-checks the header, the
  `.pc` variable and `OPTICS_GFX_PUSH_CONSTANT_BYTES`), but the decision to bump
  is human.

### Neutral

- `#embed` remains the only way bytes enter a binary (ADR-0173 unchanged).
- The three shared `.slang` snippets keep their existing names and split.
- A sidecar `.shader.json` is still written, for inspectors, docs and `check`.
  It is never read by the runtime.

---

## Rejected Alternatives & Negative Knowledge

### 1. A Python 3 implementation of `optics-sc`

- **Why considered**: Meson guarantees a Python 3 interpreter, the reflection
  JSON is trivial to read with `json.load`, and the emitting logic is string
  formatting. A ~400-line script would have been faster to write than the C
  version and easier to extend.
- **Why rejected**: Python is guaranteed *to Meson*, not to the downstream
  project. A Cargo or CMake consumer building shaders would inherit an
  interpreter requirement in its build contract, and a `build.rs` that shells
  out to Python is a portability liability on Windows CI images and minimal
  containers. Worse, the tool's own correctness would then depend on a specific
  `python3` being first on `PATH`, which is a *runtime* dependency of a *build*
  contract. Since a project that links `liboptics_gfx` provably has a C23
  compiler, the C23 tool adds zero prerequisites and is the only version that
  can be called "zero extra dependencies".
- **Cost accepted**: a hand-written JSON scanner (~350 lines) instead of
  `json.load`, and manual string building instead of f-strings.

### 2. A runtime container format (`.osdr`) parsed by `liboptics_gfx`

- **Why considered**: a single self-describing artifact is the natural answer to
  "the runtime cannot tell rgba8 from rgba16f", and it makes the artifact
  self-contained and inspectable.
- **Why rejected**: it puts a **format parser** in the runtime library to deliver
  four constants that were fixed at build time. That is length prefixes, bounds
  checking, error branches and a version negotiation path in C — permanent
  runtime cost and permanent attack surface, paid per pipeline creation, for
  information the compiler already knows. Generating typed constants instead
  moves the same knowledge to `static_assert`, where a mismatch is a build
  failure rather than a runtime branch.

### 3. Publishing a Meson module (`import('optics_shader')`)

- **Why considered**: the cleanest possible Meson integration — no
  `custom_target` boilerplate at all.
- **Why rejected**: Meson only resolves `import()` against
  `mesonbuild.modules.*` (`interpreter.py:662-665`); there is no supported way to
  publish a module from a project. Promising a plugin that cannot be delivered
  is precisely the "claim nobody can verify" failure ADR-0183 names. `optics-sc`
  prints a filled-in `custom_target` fragment instead, and that fragment is
  generated from its own flag set, so it cannot drift.

### 4. `optics_gfx_pipeline_reload(handle, bytes)` in the core library

- **Why considered**: a one-call reload is what a shader author wants, and the
  repository already has generation-tagged handles in the canvas cache
  (`canvas.h:666-675`).
- **Why rejected**: reload over a *raw pointer* API is three lines the caller
  already writes, while reload over a *handle* API requires converting every gfx
  object from pointer to generation-tagged handle — a full ABI redesign whose
  justification would be "saves the caller three lines". Additionally the
  library has no file I/O by contract, so the API would be handed new bytecode by
  a process that already had to read a file. The mechanism (create, publish,
  release-with-deferred-destruction) is complete today; only a test proving it
  under frames in flight is missing, and that test is added.

### 4b. A separate `liboptics_gfx_dev` archive

- **Why considered**: the first shape of dev reload was its own static library,
  so `-Ddev_shader_reload=false` would simply not build it.
- **Why rejected**: a separate archive needs the module's internal ownership
  constructor for staged bytecode, while the library's internal symbols are
  hidden (`gnu_symbol_visibility: hidden`) — it either fails to link or has to
  duplicate the module implementation, and two copies of one struct layout is
  exactly the drift this ADR exists to remove. Compiling the helper *into* the
  library behind the option, and exporting one symbol only in that build, is one
  pattern (the same one ADR-0195 uses for DevTools) and one copy of the code.

### 5. Warning on every culled pass

- **Why considered**: "your pass did not run" is the diagnosis a caller needs
  when the picture freezes on the previous frame.
- **Why rejected**: conditional rendering culls legally most frames, so the
  warning fires constantly and gets muted. A muted diagnostic is worse than none
  because it certifies silence as health. Counters plus an opt-in log line
  answer the same question without training the reader to ignore stderr.

### 6. A shader-injection hook on the canvas

- **Why considered**: the shortest path to "I want my own fill shader".
- **Why rejected**: unchanged from ADR-0174/ADR-0182 — an injectable pipeline
  makes batching, pipeline state caching and draw ordering the caller's problem
  in exchange for a capability the compose path already provides. The supported
  route is a compute artifact composited with `optics_gfx_canvas_draw_image`,
  optionally wrapped in a helper that owns the offscreen texture lifetime.

### 7. SPIRV-Cross / multi-backend abstraction at runtime

- **Why considered**: native Metal/DX12 would remove MoltenVK from the macOS
  dependency list.
- **Why rejected**: a runtime translator is a heavyweight dependency, a second
  failure surface and a per-frame cost. Slang is already the multi-backend
  front-end; if a second backend is ever required, `optics-sc` emits its bytecode
  at build time and the runtime keeps one clean abstraction.

### 8. Slang's `import` module system instead of `#include`

- **Why considered**: real modules, no include-guard discipline, better
  dependency graphs.
- **Why rejected**: distributable Slang modules are pre-compiled artifacts pinned
  to a `slangc` version, which adds a second versioned artifact family to install
  and validate. The `#include` + include-guard snippets already satisfy
  "no runtime, no ABI fragility" and ship today.

### 9. One shared object per shader

- **Why considered**: independent versioning per shader.
- **Why rejected**: N dlopen paths, N ABIs, N lifetime bugs. Artifacts are data.

---

## Validation

Every claim above is pinned by something that fails when it stops being true:

| Claim | Pinned by | Status |
| --- | --- | --- |
| The three copies of the bindless numbers cannot disagree | `static_assert` in `vulkan.h` against `optics_gfx_abi.h`; `tests/gfx/integration/test_bindless_contract.c` dispatches the shader half against the host half | landed |
| `shader_abi`, the `.pc` variable and the header agree | `tools/check_versions.py` (extended with the contract check) | landed |
| A generated header's push layout matches the shader's | `static_assert(sizeof)` / `offsetof` emitted into the header; `optics-sc check` re-validates a shipped artifact | landed |
| The artifacts the tree ships satisfy their contract | `tests/gfx` suite `shader_artifact_*` runs `optics-sc check` over every fixture (`tests/gfx/meson.build`) | landed |
| Every shader in the tree is built by the one rule | `libs/gfx/meson.build` and `tests/gfx/meson.build` each hold a single artifact table; `grep -r '#embed' libs tests examples` finds only comments | landed, gate below |
| No hand-written byte embedding can return | `tools/check_library_purity.py` rule 5 (`lint` suite): `#embed` in `libs/`, `tests/` or `examples/` fails the tree | landed |
| Two variants of one shader cannot be swapped | `static_assert` on each artifact's reflected `_STORAGE_FORMAT` in `libs/gfx/src/effect/effect.c`, plus a run-time format check in `ensure_pipeline` for the case the assert cannot see (a swapped table row) | landed |
| Regenerating the tree changes no bytecode | 27 artifacts (21 library + 6 test) regenerated byte-identical under the new rule | verified once at landing; nothing re-checks it, by design — the inputs are identical by construction |
| The published seam is the seam consumers get | an out-of-tree consumer that compiles a shader from an installed prefix only | landed (phase 4, see below) |
| Debug builds are debuggable | `-g -O0` reachable through `optics-sc build --debug` | landed |
| The storage format cannot silently mismatch the output | `OPTICS_GFX_ERROR_FORMAT_MISMATCH` from `frame_register_pass` when `desc.module` is set; `tests/gfx/integration/test_plan_prune.c` §12 asserts the mismatch, the matching format, `UNDEFINED` compatibility and the wrong-stage rejection | landed |
| A module rejects what it cannot honour, by name | `tests/gfx/integration/test_compute.c`: alignment, emptiness, stage, budget, storage format, contract ABI | landed |
| `push_constant_bytes` cannot exceed the budget at run time | `optics-sc` rejects it at build time, and `shader_module_create` rejects a descriptor claiming more — so an oversized pipeline cannot be expressed | landed |
| Pruning is observable | `optics_gfx_frame_plan_stats` asserted in `tests/gfx/integration/test_plan_prune.c` | already shipped before this ADR; corrected above |
| A pipeline can be replaced with frames in flight | `tests/gfx/integration/test_pipeline_swap.c`: per-half parked-count deltas around each release (catches an inline destroy in either factory), FIFO drained after idle, wrapper ledger balanced, zero validation errors when the layer is installed | landed |
| A `VkPipeline` or `VkPipelineLayout` cannot leak or vanish unreported | `tests/gfx/integration/test_resource_leak.c`: a live pipeline *and* its layout appear in `optics_gfx_observe_report_emit` with an actionable site, a balanced device reports neither, and the compute lane's parked assertion proves the compute factory is counted at all | landed, mutation-checked |
| The object ledger is total | `tools/check_gpu_object_ledger.py` (`lint` + 11-case self-test) checks four things: a create must be paired with its accountant in the same function; destroys may exist only inside the chokepoint, which must keep both its raw call and its ledger call; **all 49 Vulkan ownership entry points in `libs/` are classified**; and every gfx kind literal is in the vocabulary parsed from `observe.h`, with unimplemented kinds marked `[unaccounted]` | landed, 6 tree mutations verified |
| Error paths cannot forget a resource | both pipeline factories clean up in one `fail:` epilogue; the shader-module temporaries are hoisted so the epilogue sees them | landed |
| New canvas pipelines stay consistent with the CPU oracle | `tools/check_canvas_parity.py` (`lint` suite): every `CANVAS_PIPE_*` must be witnessed in the parity manifest or exempted with a live `path::symbol` reference | landed |
| The published seam is the seam a consumer gets | `tests/gfx/integration/test_external_consumer.sh` (`tooling` suite, `--uninstalled`) and the `--prefix` variant run by CI after `meson install`; it writes its own shader and its own C file | landed |
| The dev loop exists without widening the shipped library | `-Ddev_shader_reload=true` compiles `src/dev/reload.c` into the library and exports one symbol; an ordinary build has no such symbol (`nm -D` on the release library shows none) | landed, verified both ways |

Phases (each independently testable; later phases do not start before the
previous one is green):

1. **Contract + tool + example migration.** *(landed)* `optics_gfx_abi.h`,
   `pkg-config optics-gfx-shaders`, `optics-sc build/check/version`, the
   generated header, and `examples/getting_started` moved onto it. The how-to's
   Meson section shrinks to the generated fragment.
2. **In-tree shaders.** *(landed)* All 20 hand-written `#embed` sites in
   `libs/gfx` moved to generated artifacts, and the ten in `tests/` with them, so
   the tree contains no hand-written byte embedding at all. `effect_*_16f`
   became a variant-table index. Acceptance was byte-identical output: 27
   artifacts compared against the previous rule, all identical. The effect push
   blocks are now the generated structs; the canvas blocks stay hand-owned (see
   "Where a push struct is *not* generated").
3. **Runtime nouns.** *(landed)* `optics_gfx_shader_module`, the
   pipeline-descriptor field change, `FORMAT_MISMATCH`, the generated
   `_MODULE_DESC`, and the in-tree migration of compute, effect, canvas tile
   kernels, the example and every test fixture. The renderer's own
   `VkShaderModule` construction stays (it builds `VkPipeline`s directly for
   canvas blend variants, not through the public factories) but its facts come
   from the same artifacts.
4. **Gates and docs.** *(landed)* The parity gate plus real glyph coverage in
   the parity scene, the external-consumer script (both modes), the pipeline-swap
   test with mutation-checked assertions, and the dev-only reload helper as a
   compile-time-gated file inside the library. The purity extension and the
   `cross-platform.md` ghost option were done in phases 2 and 1; plan counters
   were already shipped.

---

## Links

- Amends: [ADR-0182](0182-published-bindless-contract-and-custom-effect-seam.md),
  [ADR-0156](0156-slang-first-shader-architecture.md)
- Depends on: [ADR-0006](0006-no-runtime-rhi.md), [ADR-0003](0003-bindless-handle-packing.md),
  [ADR-0147](0147-deferred-effect-passes.md), [ADR-0170](0170-semantic-module-naming-and-optics-namespace.md),
  [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md)
- Related: [ADR-0173](0173-retire-vault-and-compat-scaffolding-strokes-as-contours.md) (`#embed` is the only byte-embedding path),
  [ADR-0183](0183-retired-capability-claims.md) (claims must be checkable)
- Guide: [`docs/how-to/write-a-custom-effect.md`](../how-to/write-a-custom-effect.md)
- ADR Index: [ADR Index](index.md)
