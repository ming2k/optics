# How to write a custom image effect

Write your own GPU effect — a lens, a frost, a grade, anything that samples the
backdrop and writes pixels — without forking Optics and without importing a
surface look from a library.

Optics ships **mechanism**, not looks: a bindless descriptor heap, compute
pipelines, a deferred pass plan, an effect runtime, and a published
shader-visible contract. The look is yours. This guide is the whole path, and
[`examples/getting_started/custom_effect.c`](../../examples/getting_started/custom_effect.c)
is the same thing as a runnable program.

Three layers do the work, and you touch each exactly once
([ADR-0197](../adr/0197-shader-support-three-layer-contract-and-offline-compiler.md)):

| Layer | You use | You never do |
|---|---|---|
| **Contract** — `optics-gfx-shaders` | `#include` the installed snippets | type a binding number or a handle mask |
| **Toolchain** — `optics-sc` | one `custom_target` (or `build.rs`) | type `slangc`'s flags or the reflection path |
| **Runtime** — `liboptics_gfx` | pass the reflected constants to a pipeline descriptor | transcribe the push-block layout |

> **Why not a material library?** Named commercial OS surfaces are permanently
> out of scope ([ADR-0174](../adr/0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md)).
> The distinction is mechanical rather than stylistic: an *operator* is reusable
> without knowing the product, a *look* is the product's identity. Keep the
> identity in your own tree.
> [ADR-0182](../adr/0182-published-bindless-contract-and-custom-effect-seam.md)
> defines the seam you build on.

---

## 1. What you need

| Piece | Where it comes from |
|---|---|
| `optics-sc` | installed to `${bindir}` with the library; shipped by `meson install` |
| Slang compiler | `slangc`, on the **build machine** — `optics-sc` invokes it, you do not (never at runtime — ADR-0156) |
| Validator | `spirv-val`, also on the build machine; every artifact passes it before it reaches you |
| Shader contract | `pkg-config --variable=shaderdir optics-gfx-shaders` holds `optics_gfx_bindless.slang`, `optics_gfx_abi.h`, `optics_gfx_sdf.slang` and `optics_gfx_vector_eval.slang` |
| Push-constant budget | `OPTICS_GFX_PUSH_CONSTANT_BYTES` (160) on the host, `OPTICS_GFX_SHADER_PUSH_CONSTANT_BYTES` in a shader |
| Host accessors | `<optics/gfx/vulkan.h>`: `optics_gfx_image_bindless_handle`, `..._bindless_storage_handle`, `optics_gfx_bindless_handle_pack` |

`optics-sc` and `slangc` are **build** dependencies only. Installed
`liboptics_gfx` carries its own shaders as baked SPIR-V (C23 `#embed`), so
linking the library needs no compiler. Building shaders needs one extra native
executable and nothing else — no interpreter, no package manager; there is no
runtime-compile path and none will be added (ADR-0006, ADR-0156).

## 2. The shader-visible contract

`set = 0` is one descriptor set with four unbounded arrays. These binding
numbers are ABI:

| Binding | Shader type | Host registration |
|---|---|---|
| `0` | `Texture2D<float4> optics_gfx_bindless_sampled[]` | `optics_gfx_bindless_register_image` |
| `1` | `RWTexture2D<float4> optics_gfx_bindless_storage[]` | `optics_gfx_bindless_register_storage_image` |
| `2` | `SamplerState optics_gfx_bindless_samplers[]` | `optics_gfx_bindless_register_sampler` |
| `3` | `RWByteAddressBuffer optics_gfx_bindless_storage_buffers[]` | `optics_gfx_bindless_register_storage_buffer` |

A handle is `binding << 28 | slot`. The shader half ships as the installed
header; the host half ships as the accessors. Both are pinned against each other
by `tests/gfx/integration/test_bindless_contract.c`, so neither can drift.

**Storage-image format.** The storage array has one format per pipeline:
`rgba8` by default, `rgba16f` when you define
`OPTICS_GFX_BINDLESS_STORAGE_RGBA16F` before including the header (the way gfx's
own effects ship two SPIR-V variants, ADR-0069). One dispatch may only write
images of the matching format.

## 3. Write the shader

```slang
#include "optics_gfx_bindless.slang"

struct PushConstants {
    uint32_t input_handle;
    uint32_t sampler_handle;
    uint32_t output_handle;
    float    strength;
    uint32_t width;
    uint32_t height;
};

[[vk::push_constant]]
PushConstants pc;

[shader("compute")] [numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= pc.width || id.y >= pc.height)
        return;

    float2 uv = (float2(id.xy) + 0.5f) / float2(float(pc.width), float(pc.height));
    float4 src = optics_gfx_bindless_sample_level(pc.input_handle, pc.sampler_handle, uv, 0.0f);
    optics_gfx_bindless_store(pc.output_handle, int2(id.xy), src * pc.strength);
}
```

Use an explicit mip level in compute shaders. The example samples level 0
because the effect inputs are single-mip images. Fragment shaders can use
`optics_gfx_bindless_sample` for implicit derivative-based filtering.

The header also gives you `optics_gfx_bindless_fetch`,
`optics_gfx_bindless_slot`, and `optics_gfx_bindless_binding`. Two more installed
snippets are meant to be shared:

- `optics_gfx_sdf.slang` — the analytic rounded-rect / squircle field and its
  derivative, the same expression `<optics/gfx/sdf.h>` evaluates on the host. Use
  it instead of restating a distance field, so `test_sdf_parity` keeps you
  honest.
- `optics_gfx_vector_eval.slang` — the shared curve evaluation kernel.

## 4. Compile it in your build

`optics-sc build` owns the compiler flags, the reflection pass and the SPIR-V
validation. Your build names the source, the stage and the outputs:

```meson
optics_sc     = find_program('optics-sc')
slangc        = find_program('slangc')       # build machine
spirv_val     = find_program('spirv-val')    # build machine
shader_inc    = run_command('pkg-config', '--variable=shaderdir',
                            'optics-gfx-shaders', check : true).stdout().strip()
contract      = shader_inc / 'optics_gfx_abi.h'

custom_target('my_effect',
  input        : 'shaders/my_effect.comp.slang',
  output       : ['my_effect.comp.spv', 'my_effect.comp.shader.h'],
  depend_files : contract,        # editing the contract rebuilds the shader
  command      : [optics_sc, 'build',
                  '--slangc', slangc, '--spirv-val', spirv_val,
                  '--source', '@INPUT@', '--stage', 'compute', '--entry', 'main',
                  '--contract', contract,
                  '--out-spv', '@OUTPUT0@', '--out-c', '@OUTPUT1@',
                  '--include', shader_inc],
)
```

`optics-sc meson-fragment` prints exactly this fragment, with the flags taken
from the tool's own table, so a copy cannot drift. CMake or a hand-written build
calls the same executable; there is no second rule to learn.

A Cargo build script uses [`optics-build::compile_shader`](../how-to/use-optics-from-rust.md#6-compile-shaders-from-buildrs),
which discovers `optics-sc` and the contract through
`pkg-config optics-gfx-shaders` and passes `--out-rs` when you want the
generated `#[repr(C)]` push struct and `[u32; N]` bytecode on the Rust side.

Add `--debug` for a developable artifact: the tool then passes `-g -O0`, so a
captured frame shows shader source lines instead of SPIR-V assembly. Ship
without it.

Two more entry points are worth knowing:

```bash
optics-sc check --contract "$(pkg-config --variable=shaderdir optics-gfx-shaders)/optics_gfx_abi.h" \
                --spv my_effect.comp.spv --json my_effect.comp.shader.json
```

`check` re-validates an artifact against the *installed* contract — the gate for
a shipped binary built by someone else.

## 5. Create the pipeline

A pipeline takes a **shader module**, not bytes. The module is the bytecode plus
everything `optics-sc` reflected from it, and the generated header hands you a
ready-made descriptor for it:

```c
#include <optics/gfx/compute.h>
#include <optics/gfx/shader.h>
#include <optics/gfx/vulkan.h>
#include "my_effect.comp.shader.h"   /* generated by optics-sc; do not edit */

optics_gfx_shader_module *module = nullptr;
optics_gfx_shader_module_create(
    &(optics_gfx_shader_module_desc)MY_EFFECT_COMP_MODULE_DESC, &module);

optics_gfx_compute_pipeline *pipeline = nullptr;
optics_gfx_compute_pipeline_create(d, &(optics_gfx_compute_pipeline_desc){
        .type = OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC,
        .module = module,
    }, &pipeline);

/* The pipeline retained the module; drop your own reference when you no longer
 * need to name the module (a deferred pass does, below). */
```

The header also defines, for anything that wants the facts on their own:
`MY_EFFECT_COMP_PUSH_BYTES`, `_SPV_WORDS`, `_WORKGROUP_X/Y/Z` (size your dispatch
from them, not from a literal), `_STORAGE_FORMAT` (the image format the shader
writes), `_VERTEX_INPUT_COUNT` / `_COLOR_OUTPUT_COUNT`, `_CONTENT_HASH` and
`_CONTRACT_ABI` (asserted against the installed contract at C compile time).
For a vertex shader, each input also gets
`_VERTEX_INPUT_<NAME>_LOCATION` and `_VERTEX_INPUT_<NAME>_FORMAT`.
`my_effect_comp_push` is the shader's own
`PushConstants` block with `static_assert`s on its size and every field offset.

`optics_gfx_shader_module_create` is the last line of defence and it is all
named errors, not silence: unaligned bytecode, an empty module, an unknown stage,
a push block past `OPTICS_GFX_PUSH_CONSTANT_BYTES`, a storage format gfx cannot
bind, or an artifact built against another contract version
(`OPTICS_GFX_ERROR_UNSUPPORTED`).

Pipelines bind the device bindless set at slot 0 for you, and the pipeline cache
is shared, so a second pipeline with the same shader is nearly free.

### If you write a graphics pipeline instead

A graphics shader pair is supported through the same modules, with one extra
compile-time rule: the vertex shader's inputs are part of the artifact.
`optics-sc` reflects each input's location and float32 format into
`TRIANGLE_ATTR_VERT_VERTEX_INPUT_*` macros and
`optics_gfx_shader_info.vertex_attributes`. Your
`optics_gfx_vertex_binding` must provide exactly those locations and formats;
stride and byte offsets remain yours. A missing attribute, an extra one, a
different format or a duplicate location is an
`OPTICS_GFX_ERROR_INVALID_ARGUMENT` at pipeline creation, not a frame that reads
the wrong bytes.

**The colour format comes from the frame, not from a constant.** A pipeline
declares `color_format` and it must equal the attachment's, but the container is
a negotiation result: `optics_gfx_frame_get_target_info` reports the frame's
`format` and device-pixel extent, and that is what a pipeline built at run time
must use (ADR-0200). Hard-coding `BGRA8_UNORM` draws nothing on an RGB10A2 or
RGBA16F surface, and Vulkan will not tell you: a single-sample pass accepts a
mismatched pipeline format silently. A complete, runnable example is
[`examples/getting_started/shader_window.c`](../../examples/getting_started/shader_window.c).

Both stages of a graphics pipeline share one layout, so their push blocks must
have the **same extent**. Give the layout-owning stage the fields (and let
`optics-sc` emit the struct with its offset `static_assert`s) and compile the
other with `--no-push-struct`; a mismatch is otherwise a black frame, not a
diagnostic.

The fragment shader must write exactly one `SV_Target`; gfx exposes one colour
attachment. The vertex→fragment varyings are checked too: every fragment input
must have a vertex output at the same location with the same component count and
scalar class (`float32` / `sint32` / `uint32`). Extra vertex outputs are legal;
an extra fragment input is not. The manifest and the runnable
graphics-pipeline test live in
`tests/gfx/integration/test_graphics_pipeline.c`; the contract is
[ADR-0199](../adr/0199-shader-contract-completion-vertex-output-and-layout-ties.md).

---

## 6. Join the frame plan

Compute cannot be recorded inside a render pass, and an operator nothing samples
should cost no GPU time. Both are the deferred pass plan (ADR-0147):

```c
typedef struct my_pass_params {
    optics_gfx_compute_pipeline *pipeline;   /* borrowed, outlives the frame */
    my_push push;
} my_pass_params;

static void my_pass_record(void *raw, VkCommandBuffer cmd) {
    const my_pass_params *p = raw;
    optics_gfx_compute_dispatch(&(optics_gfx_compute_dispatch_opts){
        .cmd = cmd, .pipeline = p->pipeline,
        .push_constants = &p->push, .push_bytes = sizeof(p->push),
        .group_x = (p->push.width + 7u) / 8u,
        .group_y = (p->push.height + 7u) / 8u, .group_z = 1u,
    });
}
```

Then, at a pass boundary (after `optics_gfx_canvas_end`, before the pass that
samples your output):

```c
my_pass_params params = {.pipeline = pipeline, .push = push};   /* copied into the frame arena */

optics_gfx_deferred_pass_desc pass = OPTICS_GFX_DEFERRED_PASS_DESC_INIT;
pass.record       = my_pass_record;
pass.module       = module;   /* lets gfx check your output format for you */
pass.params       = &params;
pass.params_size  = sizeof params;
pass.label        = "my_effect";
pass.inputs[0]    = blurred;      /* your source */
pass.input_count  = 1u;
pass.outputs[0]   = output;       /* must be OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE */
pass.output_count = 1u;

optics_gfx_deferred_token *token = nullptr;
optics_gfx_frame_register_pass(frame, &pass, &token);
optics_gfx_frame_require_pass(frame, token);   /* or let a downstream draw require it */
```

Rules that matter:

- **Registration is bookkeeping.** Your output handle is valid immediately; the
  dispatches are built only when something requires the output. A pass nothing
  requires is pruned at submit and never touches the GPU.
- **Require it.** If neither a later pass names your output as an input nor you
  call `optics_gfx_frame_require_pass`, nothing needs your pixels and nothing
  runs.
- **Pass parameters are copied** into the frame's plan arena, so a stack
  temporary is fine. Don't put pointers to your own stack inside `params`.

## 7. Composite and present

```c
optics_gfx_color black = optics_gfx_color_rgba(0, 0, 0, 255);
optics_gfx_canvas_begin(canvas, &(optics_gfx_canvas_pass_desc){
        .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC, .frame = frame,
        .clear_color = &black});
optics_gfx_canvas_draw_image(canvas, output, (optics_gfx_rect){0, 0, (float)w, (float)h}, nullptr);
optics_gfx_canvas_end(canvas);
optics_gfx_frame_submit(frame);
optics_gfx_frame_present(frame);
```

`optics_gfx_canvas_begin` flushes every deferred pass the previous pass required
and every pass that *read* the image the new pass is about to overwrite, so you
never have to order them by hand.

## 8. The common shapes

| You want | Reach for |
|---|---|
| Blurred backdrop | `optics_gfx_blur_filter_create` + `..._apply` (frame-slot safe, deferred) |
| One-shot exact Gaussian | `optics_gfx_effect_blur` (transient pool, `optics_gfx_effect_reset` to reclaim) |
| Drop shadow from a mask | `optics_gfx_shadow_filter_apply` |
| Capture what is on screen | a canvas pass with `OPTICS_GFX_CANVAS_ATTACHMENT_IMAGE` |
| Per-dispatch table (bodies, instances) | `optics_gfx_bindless_register_storage_buffer` (descriptor) or `optics_gfx_buffer_device_address` (BDA) |
| Analytic shape field | `#include "optics_gfx_sdf.slang"` |

## 9. Troubleshooting

| Symptom | Cause |
|---|---|
| Output is last frame's content | The pass that writes it never ran: nothing required it. Call `optics_gfx_frame_require_pass` or sample it from a later pass. |
| `OPTICS_GFX_ERROR_INVALID_STATE` from a canvas draw | You sampled a still-pending deferred output inside a pass. Call `optics_gfx_frame_materialize_image(frame, output)` at a pass boundary first. |
| `OPTICS_GFX_ERROR_INVALID_ARGUMENT` from `..._pipeline_create` | The module is missing, or its stage is wrong for this factory (a fragment module handed to a compute pipeline), or a graphics pipeline got two modules with different push extents. All are named in the message. |
| `OPTICS_GFX_ERROR_UNSUPPORTED` from `shader_module_create` | The artifact was compiled against another `OPTICS_GFX_SHADER_ABI`. Rebuild it with the installed `optics-gfx-shaders`, and reload — a binary and an artifact from different contract versions cannot be mixed. |
| `OPTICS_GFX_ERROR_FORMAT_MISMATCH` from `frame_register_pass` | The fix landed: your module declares `storage_format` X and an output image is Y. Build the variant that matches the image (ADR-0069, ADR-0197). Without `pass.module` this check cannot run — gfx has nothing to compare against — so set it. |
| `OPTICS_GFX_ERROR_OUT_OF_RANGE` from `..._register_storage_buffer` | The descriptor window leaves the buffer. `range = 0` is *not* "the whole buffer" — `VK_WHOLE_SIZE` is. |
| `bindless release refused` in the log | The handle was already released, or it does not belong to this device (ADR-0131). |

## 10. Verify it

`custom_effect` in `examples/getting_started/` is this guide as a program:

```bash
meson setup build -Dexamples=true && meson compile -C build
./build/examples/getting_started/custom_effect /tmp/custom_effect.ppm
```

The build itself is the first check: `optics-sc` fails the build when the push
block outgrows the budget, when a push field has no unambiguous C layout, when
the reflection and the C layout disagree, or when `spirv-val` rejects the
module. `meson test -C build --suite gfx` then re-validates every artifact with
`optics-sc check`.

---

## See also

- [ADR-0197](../adr/0197-shader-support-three-layer-contract-and-offline-compiler.md) — the three layers this guide walks
- [`examples/getting_started/custom_effect.c`](../../examples/getting_started/custom_effect.c) — the runnable version of this guide
- [Effect reference](../reference/effect.md) — the built-in operators and their lifetimes
- [ADR-0182](../adr/0182-published-bindless-contract-and-custom-effect-seam.md) — the published seam
- [ADR-0147](../adr/0147-deferred-effect-passes.md) — the pass plan
- [ADR-0174](../adr/0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) — why looks are not in the core stack
