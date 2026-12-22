/*
 * shader_abi.h — the shader-visible bindless and push-constant ABI.
 *
 * Preprocessor-only header so both C/C++ host code and any shader language with
 * a C preprocessor (GLSL, HLSL, Slang) can share one source of truth for the
 * set-0 bindless binding numbers, handle bit-packing, and push-constant budget.
 *
 *   <optics/gfx/vulkan.h>  static_asserts its bindless enum against these values
 *   <optics/gfx/core.h>    static_asserts OPTICS_GFX_PUSH_CONSTANT_BYTES against this
 *
 * ABI rules:
 *   - Binding numbers are append-only. A retired binding number is never reused.
 *   - Optics runtime consumes Vulkan 1.3 SPIR-V bytecode directly and is
 *     completely shader-language agnostic.
 */

#ifndef OPTICS_GFX_SHADER_ABI_H
#define OPTICS_GFX_SHADER_ABI_H

/* Contract version. Bump on any shader-visible ABI change. */
#define OPTICS_GFX_SHADER_ABI 1

/* Set 0 is one descriptor set holding four unbounded arrays (ADR-0003, ADR-0182). */
#define OPTICS_GFX_SHADER_BINDING_SAMPLED_IMAGE 0
#define OPTICS_GFX_SHADER_BINDING_STORAGE_IMAGE 1
#define OPTICS_GFX_SHADER_BINDING_SAMPLER 2
#define OPTICS_GFX_SHADER_BINDING_STORAGE_BUFFER 3
#define OPTICS_GFX_SHADER_BINDING_COUNT 4

/* A handle packs the binding in the high bits and the array slot in the low
 * 28. Shaders mask with OPTICS_GFX_SHADER_SLOT_MASK; the host packs and
 * unpacks with optics_gfx_bindless_handle_*. */
#define OPTICS_GFX_SHADER_SLOT_SHIFT 28
#define OPTICS_GFX_SHADER_SLOT_MASK 0x0fffffffu

/* Push-constant bytes guaranteed on every device gfx accepts (ADR-0182). */
#define OPTICS_GFX_SHADER_PUSH_CONSTANT_BYTES 160

#endif /* OPTICS_GFX_SHADER_ABI_H */
