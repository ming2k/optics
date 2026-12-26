#ifndef OPTICS_GFX_VULKAN_SPIRV_H
#define OPTICS_GFX_VULKAN_SPIRV_H

#include "../core/internal.h"

/* Compile-time guard for #embed-baked SPIR-V byte arrays. */
#define OPTICS_GFX_ASSERT_SPV_SIZE(a)                                                              \
    static_assert((sizeof(a) % sizeof(uint32_t)) == 0 && sizeof(a) >= 20,                          \
                  #a " must be valid 4-byte-aligned SPIR-V")

/* Shared SPIR-V bytecode validation for compute and graphics pipeline factories. */
static inline bool optics_gfx_validate_spirv(const uint32_t *words, size_t count,
                                             const char *stage_name) {
    if (!words || count == 0) {
        OPTICS_GFX_FAILF(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "%s SPIR-V bytecode is null or empty",
                         stage_name);
        return false;
    }
    if (((uintptr_t)words % alignof(uint32_t)) != 0) {
        OPTICS_GFX_FAILF(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                         "%s SPIR-V pointer is not 4-byte aligned", stage_name);
        return false;
    }
    if (count < 5u || words[0] != 0x07230203u) {
        OPTICS_GFX_FAILF(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                         "%s SPIR-V is not a valid SPIR-V module (missing magic/header)",
                         stage_name);
        return false;
    }
    return true;
}

#endif /* OPTICS_GFX_VULKAN_SPIRV_H */
