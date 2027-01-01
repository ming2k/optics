#include <optics/gfx/storage_kernel.h>

#ifdef _WIN32
#include "../native/state.h"
struct optics_gfx_storage_kernel {
    optics_gfx_device *device;
    native_kernel *gpu;
    size_t words;
};
#endif

bool optics_gfx_storage_kernel_supported(const optics_gfx_device *d,
                                         optics_gfx_kernel_format format) {
#ifdef _WIN32
    return d && d->gpu && format == OPTICS_GFX_KERNEL_DXIL &&
           native_device_status(d->gpu) == OPTICS_GFX_OK;
#else
    (void)d;
    (void)format;
    return false;
#endif
}

optics_gfx_result optics_gfx_storage_kernel_create(optics_gfx_device *d,
                                                   const optics_gfx_storage_kernel_desc *desc,
                                                   optics_gfx_storage_kernel **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!d || !desc || desc->type != OPTICS_GFX_TYPE_STORAGE_KERNEL_DESC || !desc->code ||
        !desc->code_bytes || !desc->word_count)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (desc->word_count > UINT32_MAX / sizeof(uint32_t))
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    if (desc->next || desc->format != OPTICS_GFX_KERNEL_DXIL)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
#ifdef _WIN32
    if (native_device_status(d->gpu) != OPTICS_GFX_OK)
        return OPTICS_GFX_ERROR_DEVICE_LOST;
    optics_gfx_storage_kernel *k = optics_gfx_internal_alloc(d, sizeof *k);
    if (!k)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    const optics_gfx_result result = native_kernel_create(
        d->gpu, desc->code, desc->code_bytes, desc->word_count * sizeof(uint32_t), &k->gpu);
    if (result != OPTICS_GFX_OK) {
        optics_gfx_internal_free(d, k);
        return result;
    }
    k->words = desc->word_count;
    k->device = optics_gfx_device_retain(d);
    *out = k;
    return OPTICS_GFX_OK;
#else
    return OPTICS_GFX_ERROR_UNSUPPORTED;
#endif
}

optics_gfx_result optics_gfx_storage_kernel_dispatch(optics_gfx_storage_kernel *k,
                                                     const optics_gfx_storage_dispatch_opts *opts) {
    if (!k || !opts || opts->type != OPTICS_GFX_TYPE_STORAGE_DISPATCH_OPTS || !opts->words ||
        !opts->word_count)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (opts->next)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    for (unsigned i = 0; i < 3; ++i)
        if (!opts->groups[i] || opts->groups[i] > UINT16_MAX)
            return OPTICS_GFX_ERROR_OUT_OF_RANGE;
#ifdef _WIN32
    if (opts->word_count != k->words)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    /* Presentation and compute share the direct queue and fence serial. */
    optics_gfx_platform_mutex_lock(&k->device->lock);
    const optics_gfx_result result = native_kernel_dispatch(k->gpu, opts->words, opts->groups);
    optics_gfx_platform_mutex_unlock(&k->device->lock);
    return result;
#else
    return OPTICS_GFX_ERROR_UNSUPPORTED;
#endif
}

void optics_gfx_storage_kernel_release(optics_gfx_storage_kernel *k) {
#ifdef _WIN32
    if (k) {
        optics_gfx_device *d = k->device;
        native_kernel_destroy(k->gpu);
        optics_gfx_internal_free(d, k);
        optics_gfx_device_release(d);
    }
#else
    (void)k;
#endif
}
