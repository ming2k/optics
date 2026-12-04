/*
 * optics_gfx_abi.h — the machine-readable shader-visible contract (ADR-0197).
 *
 * This header is the single source of truth for every number that both C and
 * Slang must agree on. It is deliberately preprocessor-only so a `.slang`
 * translation unit can include it; C consumers get the same values and tie them
 * to their typed enums with `static_assert`.
 *
 *   <optics/gfx/vulkan.h>                       static_asserts its enum against this
 *   <optics/gfx/shaders/optics_gfx_bindless.slang>  initialises its constants from this
 *   optics-sc                                   reads this file at build time
 *
 * ABI rules
 *   OPTICS_GFX_SHADER_ABI is an integer, never a date or a string. Bump it when
 *   a binding number, the handle layout or the push-constant budget changes; an
 *   artifact built against a different value is rejected at C compile time (the
 *   generated header asserts it) and at module creation.
 *
 *   Binding numbers are append-only. A retired binding's number is never reused,
 *   so an artifact compiled against an older contract either keeps working or
 *   fails loudly — it never silently addresses a different resource.
 */

#ifndef OPTICS_GFX_ABI_H
#define OPTICS_GFX_ABI_H

/* Contract version. Bump on any shader-visible change. */
#define OPTICS_GFX_SHADER_ABI 1

/* Set 0 is one descriptor set holding four unbounded arrays. These are the
 * shader-side binding numbers (ADR-0003, ADR-0182). */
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

/* Push-constant bytes guaranteed on every device gfx accepts. A shader may size
 * its push block to this figure and nothing larger (ADR-0182). */
#define OPTICS_GFX_SHADER_PUSH_CONSTANT_BYTES 160

#endif /* OPTICS_GFX_ABI_H */
