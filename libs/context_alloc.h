/* Private context storage shared by text and UI. The device owns allocator
 * selection and accounts for each successful allocation exactly once. */
#ifndef OPTICS_CONTEXT_ALLOC_H
#define OPTICS_CONTEXT_ALLOC_H

#include <optics/gfx/core.h>

[[nodiscard]] static inline void *optics_context_alloc(optics_gfx_device *device, size_t bytes,
                                                       const char *owner, const char *kind) {
    const optics_gfx_device_alloc_opts opts = {
        .type = OPTICS_GFX_TYPE_DEVICE_ALLOC_OPTS,
        .bytes = bytes,
        .owner = owner,
        .kind = kind,
        .scope = OPTICS_GFX_SCOPE_CONTEXT,
    };
    void *ptr = nullptr;
    return optics_gfx_device_alloc(device, &opts, &ptr) == OPTICS_GFX_OK ? ptr : nullptr;
}

static inline void optics_context_free(optics_gfx_device *device, void *ptr, const char *owner,
                                       const char *kind) {
    const optics_gfx_device_free_opts opts = {
        .type = OPTICS_GFX_TYPE_DEVICE_FREE_OPTS,
        .ptr = ptr,
        .owner = owner,
        .kind = kind,
        .scope = OPTICS_GFX_SCOPE_CONTEXT,
    };
    optics_gfx_device_free(device, &opts);
}

#endif
