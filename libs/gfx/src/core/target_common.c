#include "backend.h"
#include <stdlib.h>

optics_gfx_result optics_gfx_target_create_cpu(const optics_gfx_cpu_target_desc *desc,
                                               optics_gfx_target **out) {
    if (out)
        *out = nullptr;
    if (!desc || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (desc->type != OPTICS_GFX_TYPE_CPU_TARGET_DESC) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "desc->type != OPTICS_GFX_TYPE_CPU_TARGET_DESC");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->width == 0 || desc->height == 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "target width/height is 0");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->format != OPTICS_GFX_FORMAT_UNDEFINED &&
        desc->format != OPTICS_GFX_FORMAT_RGBA8_UNORM) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "CPU targets require RGBA8_UNORM");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    size_t stride = desc->stride_bytes ? desc->stride_bytes : (size_t)desc->width * 4;
    if (desc->width > UINT32_MAX / 4 || stride < (size_t)desc->width * 4 || stride > UINT32_MAX ||
        desc->height > SIZE_MAX / stride) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_RANGE, "CPU target stride or extent overflow");
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    }
    if (desc->user_buffer &&
        desc->buffer_bytes < (size_t)(desc->height - 1) * stride + (size_t)desc->width * 4) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_RANGE, "CPU target external buffer is too small");
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    }
    *out = nullptr;

    optics_gfx_target *t = calloc(1, sizeof(*t));
    if (!t)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    atomic_init(&t->ref_count, 1u);
    t->is_cpu = true;
    t->width = desc->width;
    t->height = desc->height;
    t->usage = OPTICS_GFX_TARGET_COLOR;
    t->cpu_stride = desc->stride_bytes ? desc->stride_bytes : (size_t)desc->width * 4u;

    if (desc->user_buffer) {
        t->cpu_buffer = (uint8_t *)desc->user_buffer;
        t->owns_cpu_buffer = false;
    } else {
        t->cpu_buffer = calloc(t->height, t->cpu_stride);
        if (!t->cpu_buffer) {
            free(t);
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        }
        t->owns_cpu_buffer = true;
    }
    *out = t;
    return OPTICS_GFX_OK;
}

const uint8_t *optics_gfx_target_cpu_pixels(const optics_gfx_target *t, uint32_t *out_width,
                                            uint32_t *out_height, uint32_t *out_stride) {
    if (!t || !t->is_cpu || t->in_use)
        return nullptr;
    if (out_width)
        *out_width = t->width;
    if (out_height)
        *out_height = t->height;
    if (out_stride)
        *out_stride = (uint32_t)t->cpu_stride;
    return t->cpu_buffer;
}

optics_gfx_target *optics_gfx_target_retain(optics_gfx_target *t) {
    if (t)
        atomic_fetch_add_explicit(&t->ref_count, 1u, memory_order_relaxed);
    return t;
}

uint32_t optics_gfx_target_width(const optics_gfx_target *t) {
    return t ? t->width : 0;
}
uint32_t optics_gfx_target_height(const optics_gfx_target *t) {
    return t ? t->height : 0;
}

optics_gfx_device *optics_gfx_surface_device(const optics_gfx_surface *s) {
    return s ? s->device : nullptr;
}
