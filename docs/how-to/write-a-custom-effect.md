# How to write a custom image effect

Write your own GPU effect — a lens, a frost, a grade, anything that samples the
backdrop and writes pixels — without forking Optics and without importing a
surface look from a library.

Optics ships **mechanism**, not looks: a bindless descriptor heap, compute
pipelines, a deferred pass plan, an effect runtime, and a published
shader-visible contract. The look is yours. This guide is the whole path, and
[`examples/getting_started/custom_effect.c`](../../examples/getting_started/custom_effect.c)
is the same thing as a runnable program.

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
| Slang compiler | `slangc`, at **your** build time (never at runtime — ADR-0156) |
| Shader contract header | `<optics/gfx/shaders/optics_gfx_bindless.slang>`, installed by `meson install` |
| Push-constant budget | `OPTICS_GFX_PUSH_CONSTANT_BYTES` (160), guaranteed on every device gfx accepts |
| Host accessors | `<optics/gfx/vulkan.h>`: `optics_gfx_image_bindless_handle`, `..._bindless_storage_handle`, `optics_gfx_bindless_handle_pack` |

`slangc` is a **build** dependency only. Installed `liboptics_gfx` carries its
own shaders as baked SPIR-V (C23 `#embed`), so linking the library needs no
compiler. Compiling from source needs `slangc`; there is no runtime-compile path
and none will be added (ADR-0006, ADR-0156).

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
    float4 src = optics_gfx_bindless_sample(pc.input_handle, pc.sampler_handle, uv);
    optics_gfx_bindless_store(pc.output_handle, int2(id.xy), src * pc.strength);
}
```

The header also gives you `optics_gfx_bindless_fetch`,
`optics_gfx_bindless_slot`, and `optics_gfx_bindless_binding`. Two more installed
snippets are meant to be shared:

- `optics_gfx_sdf.slang` — the analytic rounded-rect / squircle field and its
  derivative, the same expression `<optics/gfx/sdf.h>` evaluates on the host. Use
  it instead of restating a distance field, so `test_sdf_parity` keeps you
  honest.
- `optics_gfx_vector_eval.slang` — the shared curve evaluation kernel.

## 4. Compile it in your build

```meson
slangc = find_program('slangc', required : true)
gfx_inc = dependency('optics-gfx').get_variable(pkgconfig : 'includedir')

# Declare the contract header as a dependency: editing it must invalidate your
# SPIR-V, not leave a stale byproduct.
bindless_contract = gfx_inc / 'optics/gfx/shaders/optics_gfx_bindless.slang'

effect_spv = custom_target('my_effect.comp.spv',
  input        : 'shaders/my_effect.comp.slang',
  output       : 'my_effect.comp.spv',
  depend_files : bindless_contract,
  command      : [slangc, '-target', 'spirv', '-profile', 'spirv_1_6',
                  '-I', gfx_inc,
                  '-I', gfx_inc / 'optics/gfx/shaders',
                  '-entry', 'main', '-stage', 'compute', '@INPUT@', '-o', '@OUTPUT@'],
)
```

If you use plain `pkg-config` instead, `pkg-config --variable=includedir optics-gfx`
returns the same directory.

## 5. Create the pipeline

```c
#include <optics/gfx/compute.h>
#include <optics/gfx/vulkan.h>

optics_gfx_compute_pipeline *pipeline = nullptr;
optics_gfx_compute_pipeline_create(d, &(optics_gfx_compute_pipeline_desc){
        .type = OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC,
        .spirv = (const uint32_t *)my_effect_spv,
        .spirv_word_count = sizeof(my_effect_spv) / sizeof(uint32_t),
        .entry_point = "main",
        .push_constant_bytes = sizeof(my_push),   /* <= OPTICS_GFX_PUSH_CONSTANT_BYTES */
    }, &pipeline);
```

Pipelines bind the device bindless set at slot 0 for you, and the pipeline cache
is shared, so a second pipeline with the same shader is nearly free.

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
| `OPTICS_GFX_ERROR_INVALID_ARGUMENT` from `..._pipeline_create` | `push_constant_bytes` above `OPTICS_GFX_PUSH_CONSTANT_BYTES`, or a SPIR-V/entry-point mismatch. |
| Black output with a valid pipeline | Storage-image format mismatch: an `rgba16f`-declared pipeline writing an `RGBA8_UNORM` image (or the reverse). |
| `OPTICS_GFX_ERROR_OUT_OF_RANGE` from `..._register_storage_buffer` | The descriptor window leaves the buffer. `range = 0` is *not* "the whole buffer" — `VK_WHOLE_SIZE` is. |
| `bindless release refused` in the log | The handle was already released, or it does not belong to this device (ADR-0131). |

## 10. Verify it

`custom_effect` in `examples/getting_started/` is this guide as a program:

```bash
meson setup build -Dexamples=true && meson compile -C build
./build/examples/getting_started/custom_effect /tmp/custom_effect.ppm
```

---

## See also

- [`examples/getting_started/custom_effect.c`](../../examples/getting_started/custom_effect.c) — the runnable version of this guide
- [Effect reference](../reference/effect.md) — the built-in operators and their lifetimes
- [ADR-0182](../adr/0182-published-bindless-contract-and-custom-effect-seam.md) — the published seam
- [ADR-0147](../adr/0147-deferred-effect-passes.md) — the pass plan
- [ADR-0174](../adr/0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) — why looks are not in the core stack
