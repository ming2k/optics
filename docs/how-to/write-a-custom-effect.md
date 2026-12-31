# How to write a custom image effect

Write your own GPU effect — a lens, a frost, a grade, anything that samples the
backdrop and writes pixels — without forking Optics and without importing a
surface look from a library.

Optics ships **mechanism**, not looks: a bindless descriptor heap, compute and
graphics pipelines, a deferred pass plan, an effect runtime, and a
shader-language-agnostic Vulkan 1.3 SPIR-V boundary
([ADR-0210](../adr/0210-retire-optics-sc-and-pure-spirv-shader-boundary.md)).
The look and your shader toolchain are yours.
[`examples/getting_started/custom_effect.c`](../../examples/getting_started/custom_effect.c)
is the runnable version of this guide.

> **Why not a material library?** Named commercial OS surfaces are permanently
> out of scope ([ADR-0174](../adr/0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md)).
> Keep product looks in your own tree.

---

## 1. The shader-visible ABI (`<optics/gfx/shader_abi.h>`)

`liboptics_gfx` consumes validated Vulkan 1.3 SPIR-V bytecode directly and is
completely agnostic to the source language (Slang, GLSL, HLSL, WGSL, Rust-GPU).
`<optics/gfx/shader_abi.h>` is a preprocessor-only header that defines the
set-0 bindless descriptor bindings, handle bit-packing, and push-constant budget:

| Binding (`set = 0`) | Macro in `<optics/gfx/shader_abi.h>` | Resource | Host registration |
|---|---|---|---|
| `0` | `OPTICS_GFX_SHADER_BINDING_SAMPLED_IMAGE` | Sampled `Texture2D` array | `optics_gfx_bindless_register_image` |
| `1` | `OPTICS_GFX_SHADER_BINDING_STORAGE_IMAGE` | Storage `RWTexture2D` array | `optics_gfx_bindless_register_storage_image` |
| `2` | `OPTICS_GFX_SHADER_BINDING_SAMPLER` | `SamplerState` array | `optics_gfx_bindless_register_sampler` |
| `3` | `OPTICS_GFX_SHADER_BINDING_STORAGE_BUFFER` | Storage buffer array | `optics_gfx_bindless_register_storage_buffer` |

- **Handle packing**: `(binding << OPTICS_GFX_SHADER_SLOT_SHIFT) | slot`, where
  `OPTICS_GFX_SHADER_SLOT_MASK = 0x0fffffffu`.
- **Push constants**: guaranteed up to `OPTICS_GFX_SHADER_PUSH_CONSTANT_BYTES` (160 bytes; mirrored as `OPTICS_GFX_PUSH_CONSTANT_BYTES` in `<optics/gfx/core.h>`).
- **Storage-image format**: `rgba8` for 8-bit SDR targets, `rgba16f` for linear
  16F working-space targets (ADR-0069).

## 2. Write and compile your shader to SPIR-V

Use whichever shader language and build system your application prefers, and
compile to Vulkan 1.3 SPIR-V offline (Optics never compiles shaders at runtime,
ADR-0006). For example, with Slang:

```slang
#include "optics/gfx/shader_abi.h"

[[vk::binding(OPTICS_GFX_SHADER_BINDING_SAMPLED_IMAGE, 0)]]
Texture2D<float4> bindless_sampled[];
[[vk::binding(OPTICS_GFX_SHADER_BINDING_STORAGE_IMAGE, 0)]] [[vk::image_format("rgba8")]]
RWTexture2D<float4> bindless_storage[];
[[vk::binding(OPTICS_GFX_SHADER_BINDING_SAMPLER, 0)]]
SamplerState bindless_samplers[];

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
    uint32_t ih = pc.input_handle & OPTICS_GFX_SHADER_SLOT_MASK;
    uint32_t sh = pc.sampler_handle & OPTICS_GFX_SHADER_SLOT_MASK;
    uint32_t oh = pc.output_handle & OPTICS_GFX_SHADER_SLOT_MASK;
    float4 src = bindless_sampled[NonUniformResourceIndex(ih)].SampleLevel(
        bindless_samplers[NonUniformResourceIndex(sh)], uv, 0.0f);
    bindless_storage[NonUniformResourceIndex(oh)][int2(id.xy)] = src * pc.strength;
}
```

Compile to SPIR-V (`slangc`, `glslangValidator`, `dxc`, `naga`, etc.) and
validate with `spirv-val --target-env vulkan1.3`.

## 3. Create the pipeline

Pass 4-byte-aligned SPIR-V words directly to `optics_gfx_compute_pipeline_create`
(or `optics_gfx_graphics_pipeline_create`):

```c
#include <optics/gfx/compute.h>
#include <optics/gfx/vulkan.h>

alignas(uint32_t) static const unsigned char my_effect_spv[] = {
#embed "my_effect.comp.spv"
};

typedef struct my_push {
    uint32_t input_handle;
    uint32_t sampler_handle;
    uint32_t output_handle;
    float    strength;
    uint32_t width;
    uint32_t height;
} my_push;
static_assert(sizeof(my_push) <= OPTICS_GFX_PUSH_CONSTANT_BYTES,
              "push block exceeds OPTICS_GFX_PUSH_CONSTANT_BYTES");

optics_gfx_compute_pipeline *pipeline = nullptr;
optics_gfx_result result = optics_gfx_compute_pipeline_create(
    d,
    &(optics_gfx_compute_pipeline_desc){
        .type = OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC,
        .spirv = (const uint32_t *)my_effect_spv,
        .spirv_word_count = sizeof(my_effect_spv) / sizeof(uint32_t),
        .push_constant_bytes = sizeof(my_push),
    },
    &pipeline);
if (result != OPTICS_GFX_OK)
    return result;
```

For graphics pipelines, obtain the target format from
`optics_gfx_frame_get_target_info` (ADR-0200). See
[Portico's windowed shader example](https://github.com/formastack/portico/blob/main/examples/getting_started/shader_window.c).

## 4. Join the deferred frame plan

```c
typedef struct my_pass_params {
    optics_gfx_compute_pipeline *pipeline;
    my_push push;
} my_pass_params;

static void my_pass_record(void *raw, VkCommandBuffer cmd) {
    const my_pass_params *p = raw;
    optics_gfx_compute_dispatch(&(optics_gfx_compute_dispatch_opts){
        .cmd = cmd,
        .pipeline = p->pipeline,
        .push_constants = &p->push,
        .push_bytes = sizeof(p->push),
        .group_x = (p->push.width + 7u) / 8u,
        .group_y = (p->push.height + 7u) / 8u,
        .group_z = 1u,
    });
}
```

Register and require the pass at a pass boundary (ADR-0147):

```c
my_pass_params params = {.pipeline = pipeline, .push = push};
optics_gfx_deferred_pass_desc pass = OPTICS_GFX_DEFERRED_PASS_DESC_INIT;
pass.record       = my_pass_record;
pass.params       = &params;
pass.params_size  = sizeof params;
pass.label        = "my_effect";
pass.inputs[0]    = blurred;
pass.input_count  = 1u;
pass.outputs[0]   = output;
pass.output_count = 1u;

optics_gfx_deferred_token *token = nullptr;
result = optics_gfx_frame_register_pass(frame, &pass, &token);
if (result != OPTICS_GFX_OK)
    return result;
return optics_gfx_frame_require_pass(frame, token);
```

## 5. Verify it

```bash
meson setup build -Dexamples=true && meson compile -C build
./build/examples/getting_started/custom_effect /tmp/custom_effect.ppm
```

## See also

- [ADR-0210](../adr/0210-retire-optics-sc-and-pure-spirv-shader-boundary.md) — pure SPIR-V shader boundary
- [`examples/getting_started/custom_effect.c`](../../examples/getting_started/custom_effect.c)
- [Portico's windowed shader example](https://github.com/formastack/portico/blob/main/examples/getting_started/shader_window.c)
- [ADR-0182](../adr/0182-published-bindless-contract-and-custom-effect-seam.md)
- [ADR-0147](../adr/0147-deferred-effect-passes.md)
