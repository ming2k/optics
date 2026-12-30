#include "surface_images.h"

#include <math.h>
#include <stdckdint.h>
#include <string.h>

struct optics_gfx_readback {
    optics_gfx_device *device;
    optics_gfx_staging_buf *staging;
    VkFormat format;
    optics_gfx_readback_region region;
};

/* Bytes per pixel of the raw staging copy for a surface format. The
 * public readback contract stays tightly packed RGBA8; deep containers
 * are converted after the copy. */
static uint32_t surface_format_staging_bytes(VkFormat f) {
    return f == VK_FORMAT_R16G16B16A16_SFLOAT ? 8u : 4u;
}

static optics_gfx_result readback_staging_size(uint32_t width, uint32_t height, VkFormat format,
                                               size_t *out) {
    if (!width || !height)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    size_t needed;
    if (ckd_mul(&needed, (size_t)width, (size_t)height) ||
        ckd_mul(&needed, needed, surface_format_staging_bytes(format)))
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    *out = needed;
    return OPTICS_GFX_OK;
}

void optics_gfx_surface_release_readback(optics_gfx_surface *s) {
    if (s->readback_staging) {
        optics_gfx_vk_staging_release(s->device, s->readback_staging);
        s->readback_staging = nullptr;
    }
    s->last_readback_slot = UINT32_MAX;
    s->last_readback_completed = false;
    s->last_readback_region = (optics_gfx_readback_region){};
}

/* IEEE 754 binary16 -> binary32, for 16F readback conversion. */
static float half_to_float(uint16_t h) {
    const uint32_t sign = (uint32_t)(h & 0x8000u) << 16;
    const uint32_t exp = (h >> 10) & 0x1Fu;
    uint32_t mant = h & 0x3FFu;
    uint32_t bits;
    if (exp == 0) {
        if (mant == 0) {
            bits = sign; /* ±0 */
        } else {
            /* Subnormal: normalize the mantissa, then rebase the
             * exponent (value = 2^(-14-shifts) x 1.frac). */
            int shifts = 0;
            while (!(mant & 0x400u)) {
                mant <<= 1;
                ++shifts;
            }
            bits = sign | ((uint32_t)(113 - shifts) << 23) | ((mant & 0x3FFu) << 13);
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (mant << 13); /* inf/NaN */
    } else {
        bits = sign | ((exp + 112) << 23) | (mant << 13);
    }
    float out;
    memcpy(&out, &bits, sizeof(out));
    return out;
}

/* Convert raw staging texels into the public RGBA8 readback contract.
 * 10-bit and half-float containers quantize with clamping — readback is
 * a capture/test path, not a precision channel. */
static void readback_convert_pixels(VkFormat format, const uint8_t *restrict src,
                                    uint8_t *restrict dst, size_t pixels) {
    switch (format) {
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_SRGB:
        for (size_t i = 0; i < pixels; ++i) {
            dst[i * 4u + 0u] = src[i * 4u + 2u];
            dst[i * 4u + 1u] = src[i * 4u + 1u];
            dst[i * 4u + 2u] = src[i * 4u + 0u];
            dst[i * 4u + 3u] = src[i * 4u + 3u];
        }
        break;
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
        for (size_t i = 0; i < pixels; ++i) {
            uint32_t px;
            memcpy(&px, src + i * 4u, sizeof(px));
            dst[i * 4u + 0u] = (uint8_t)(((px & 0x3FFu) * 255u + 511u) / 1023u);
            dst[i * 4u + 1u] = (uint8_t)((((px >> 10) & 0x3FFu) * 255u + 511u) / 1023u);
            dst[i * 4u + 2u] = (uint8_t)((((px >> 20) & 0x3FFu) * 255u + 511u) / 1023u);
            dst[i * 4u + 3u] = (uint8_t)((px >> 30) * 85u);
        }
        break;
    case VK_FORMAT_R16G16B16A16_SFLOAT:
        for (size_t i = 0; i < pixels; ++i) {
            for (size_t ch = 0; ch < 4; ++ch) {
                uint16_t h;
                memcpy(&h, src + i * 8u + ch * 2u, sizeof(h));
                float v = half_to_float(h);
                if (!(v > 0.0f))
                    v = 0.0f; /* also NaN */
                else if (v > 1.0f)
                    v = 1.0f;
                dst[i * 4u + ch] = (uint8_t)lrintf(v * 255.0f);
            }
        }
        break;
    default: /* RGBA8 and any other 4-byte layout: verbatim */
        memcpy(dst, src, pixels * 4u);
        break;
    }
}

static optics_gfx_result readback_byte_size(uint32_t width, uint32_t height, size_t *out) {
    if (!width || !height)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    size_t needed;
    if (ckd_mul(&needed, (size_t)width, (size_t)height) || ckd_mul(&needed, needed, 4u))
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    *out = needed;
    return OPTICS_GFX_OK;
}

static optics_gfx_result ensure_readback_staging(optics_gfx_surface *s, uint32_t width,
                                                 uint32_t height) {
    if (!s)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (!s->readback_supported) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "surface images do not support transfer-source readback");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    if (!width || !height)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (width > s->extent.width || height > s->extent.height) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_RANGE, "readback extent exceeds surface extent");
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    }
    return optics_gfx_surface_reserve_readback(s, width, height, s->format);
}

optics_gfx_result optics_gfx_surface_reserve_readback(optics_gfx_surface *s, uint32_t width,
                                                      uint32_t height, VkFormat format) {
    size_t needed;
    optics_gfx_result r = readback_staging_size(width, height, format, &needed);
    if (r != OPTICS_GFX_OK)
        return r;
    if (s->readback_staging && s->readback_staging->capacity >= needed)
        return OPTICS_GFX_OK;

    /* Allocate first so allocation failure preserves the previous immutable
     * snapshot. A larger successful request replaces it only after its frame
     * fence proves the old staging is no longer referenced by the GPU. */
    optics_gfx_staging_buf *replacement = nullptr;
    r = optics_gfx_vk_staging_acquire(s->device, needed, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                      &replacement);
    if (r != OPTICS_GFX_OK)
        return r;
    if (s->readback_staging && s->last_readback_slot != UINT32_MAX && !s->last_readback_completed) {
        VkResult vr =
            vkWaitForFences(s->device->device, 1, &s->frames[s->last_readback_slot].in_flight,
                            VK_TRUE, OPTICS_GFX_DEFAULT_FRAME_TIMEOUT_NS);
        if (vr == VK_TIMEOUT) {
            optics_gfx_vk_staging_release(s->device, replacement);
            return OPTICS_GFX_ERROR_TIMEOUT;
        }
        if (vr != VK_SUCCESS) {
            optics_gfx_result wait_result = vr == VK_ERROR_DEVICE_LOST
                                                ? OPTICS_GFX_ERROR_DEVICE_LOST
                                                : OPTICS_GFX_ERROR_BACKEND_FAILURE;
            OPTICS_GFX_FAIL_VK(wait_result, "readback staging resize fence wait failed", vr);
            optics_gfx_vk_staging_release(s->device, replacement);
            return wait_result;
        }
    }
    optics_gfx_staging_buf *previous = s->readback_staging;
    s->readback_staging = replacement;
    if (previous) {
        optics_gfx_vk_staging_release(s->device, previous);
        s->last_readback_slot = UINT32_MAX;
        s->last_readback_completed = false;
        s->last_readback_region = (optics_gfx_readback_region){};
    }
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_surface_prepare_readback_region(optics_gfx_surface *s, uint32_t width,
                                                             uint32_t height) {
    if (s && s->offscreen_require_readback &&
        (width != s->extent.width || height != s->extent.height)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "region staging is unsupported on require_readback surfaces");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    return ensure_readback_staging(s, width, height);
}

optics_gfx_result optics_gfx_surface_prepare_readback(optics_gfx_surface *s) {
    if (!s)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    return ensure_readback_staging(s, s->extent.width, s->extent.height);
}

optics_gfx_result optics_gfx_surface_read_pixels_ready(optics_gfx_surface *s, bool *out_ready) {
    if (!s || !out_ready)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_ready = false;
    if (!s->readback_staging) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "surface has no persistent readback staging");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    if (s->last_readback_slot == UINT32_MAX) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "no frame has been captured for readback");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    if (s->last_readback_completed) {
        *out_ready = true;
        return OPTICS_GFX_OK;
    }
    VkResult vr = vkGetFenceStatus(s->device->device, s->frames[s->last_readback_slot].in_flight);
    if (vr == VK_SUCCESS) {
        s->last_readback_completed = true;
        *out_ready = true;
        return OPTICS_GFX_OK;
    }
    if (vr == VK_NOT_READY)
        return OPTICS_GFX_OK;
    optics_gfx_result r = vr == VK_ERROR_DEVICE_LOST ? OPTICS_GFX_ERROR_DEVICE_LOST
                                                     : OPTICS_GFX_ERROR_BACKEND_FAILURE;
    OPTICS_GFX_FAIL_VK(r, "read_pixels_ready fence query failed", vr);
    return r;
}

optics_gfx_result optics_gfx_surface_take_readback(optics_gfx_surface *s,
                                                   optics_gfx_readback **out) {
    if (!s || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (s->offscreen_require_readback) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "require_readback staging remains owned by its surface");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    if (s->frame_active && s->frame_slot.readback_requested) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE,
                        "cannot detach readback staging before the requesting frame is submitted");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    if (!s->readback_staging || s->last_readback_slot == UINT32_MAX) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "no captured frame is available to detach");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    if (!s->last_readback_completed) {
        VkResult vr =
            vkGetFenceStatus(s->device->device, s->frames[s->last_readback_slot].in_flight);
        if (vr == VK_NOT_READY) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "captured frame is not ready");
            return OPTICS_GFX_ERROR_INVALID_STATE;
        }
        if (vr != VK_SUCCESS) {
            optics_gfx_result r = vr == VK_ERROR_DEVICE_LOST ? OPTICS_GFX_ERROR_DEVICE_LOST
                                                             : OPTICS_GFX_ERROR_BACKEND_FAILURE;
            OPTICS_GFX_FAIL_VK(r, "captured frame fence query failed", vr);
            return r;
        }
    }

    optics_gfx_readback *readback = optics_gfx_internal_alloc(s->device, sizeof(*readback));
    if (!readback)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    *readback = (optics_gfx_readback){
        .device = optics_gfx_device_retain(s->device),
        .staging = s->readback_staging,
        .format = s->format,
        .region = s->last_readback_region,
    };
    s->readback_staging = nullptr;
    s->last_readback_slot = UINT32_MAX;
    s->last_readback_completed = false;
    s->last_readback_region = (optics_gfx_readback_region){};
    *out = readback;
    return OPTICS_GFX_OK;
}

static optics_gfx_result invalidate_readback_staging(optics_gfx_device *d,
                                                     const optics_gfx_staging_buf *staging) {
    if (staging->alloc.host_coherent)
        return OPTICS_GFX_OK;
    VkMappedMemoryRange range = {
        .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
        .memory = staging->alloc.memory,
        .offset = staging->alloc.offset,
        .size = staging->alloc.block ? staging->alloc.size : VK_WHOLE_SIZE,
    };
    VkResult vr = vkInvalidateMappedMemoryRanges(d->device, 1, &range);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                           "vkInvalidateMappedMemoryRanges failed for readback staging", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_readback_read_pixels(const optics_gfx_readback *readback, void *dst,
                                                  size_t bytes) {
    if (!readback || !dst)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    size_t needed;
    if (ckd_mul(&needed, (size_t)readback->region.width, (size_t)readback->region.height) ||
        ckd_mul(&needed, needed, 4u))
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    if (bytes < needed) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "dst too small for readback pixels");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    const uint8_t *src = readback->staging->alloc.mapped;
    if (!src) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BACKEND_FAILURE, "readback staging is not mapped");
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    optics_gfx_result inv = invalidate_readback_staging(readback->device, readback->staging);
    if (inv != OPTICS_GFX_OK)
        return inv;
    readback_convert_pixels(readback->format, src, dst,
                            (size_t)readback->region.width * readback->region.height);
    return OPTICS_GFX_OK;
}

void optics_gfx_readback_get_region(const optics_gfx_readback *readback,
                                    optics_gfx_readback_region *out_region) {
    if (!out_region)
        return;
    *out_region = readback ? readback->region : (optics_gfx_readback_region){};
}

void optics_gfx_readback_release(optics_gfx_readback *readback) {
    if (!readback)
        return;
    optics_gfx_device *device = readback->device;
    optics_gfx_vk_staging_release(device, readback->staging);
    optics_gfx_internal_free(device, readback);
    optics_gfx_device_release(device);
}

optics_gfx_result optics_gfx_surface_read_pixels(optics_gfx_surface *s, void *dst, size_t bytes) {
    if (!s || !dst)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    bool persistent_staging = s->readback_staging != nullptr;
    uint32_t slot = persistent_staging ? s->last_readback_slot : s->last_submitted_slot;
    if (slot == UINT32_MAX) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "no frame is available for readback");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    if (!persistent_staging && !s->offscreen) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "windowed readback requires optics_gfx_frame_request_readback");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    uint32_t read_width = persistent_staging ? s->last_readback_region.width : s->extent.width;
    uint32_t read_height = persistent_staging ? s->last_readback_region.height : s->extent.height;
    size_t needed;
    optics_gfx_result size_result = readback_byte_size(read_width, read_height, &needed);
    if (size_result != OPTICS_GFX_OK)
        return size_result;
    if (bytes < needed) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "dst too small for captured readback extent");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }

    optics_gfx_device *d = s->device;
    optics_gfx_per_frame *pf = &s->frames[slot];
    if (!persistent_staging && s->image_foreign_owned[slot]) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE,
                        "offscreen image is still owned by an external dma-buf consumer");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }

    /* optics_gfx_frame_submit's barrier left the image in TRANSFER_SRC_OPTIMAL;
     * the fence wait makes that write visible to this copy. When persistent
     * staging already retired on an earlier slot reuse, skip waiting on a
     * newer frame's fence. */
    VkResult vr = VK_SUCCESS;
    if (!persistent_staging || !s->last_readback_completed) {
        vr = vkWaitForFences(d->device, 1, &pf->in_flight, VK_TRUE,
                             OPTICS_GFX_DEFAULT_FRAME_TIMEOUT_NS);
        if (vr == VK_TIMEOUT)
            return OPTICS_GFX_ERROR_TIMEOUT;
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "read_pixels fence wait failed",
                               vr);
            return OPTICS_GFX_ERROR_BACKEND_FAILURE;
        }
        if (persistent_staging)
            s->last_readback_completed = true;
    }

    optics_gfx_staging_buf *staging = s->readback_staging;
    optics_gfx_result r = OPTICS_GFX_OK;
    if (!persistent_staging) {
        size_t staging_needed;
        optics_gfx_result staging_r =
            readback_staging_size(read_width, read_height, s->format, &staging_needed);
        if (staging_r != OPTICS_GFX_OK)
            return staging_r;
        r = optics_gfx_vk_staging_acquire(d, staging_needed, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                          &staging);
        if (r != OPTICS_GFX_OK)
            return r;
    }

    if (!staging->alloc.mapped) {
        OPTICS_GFX_FAIL(
            OPTICS_GFX_ERROR_BACKEND_FAILURE,
            "readback staging allocation came back un-mapped (allocator invariant violated)");
        r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
        goto out;
    }

    if (!persistent_staging) {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        vr = optics_gfx_vk_new_transient_cmd(d, d->graphics_family, &pool, &cmd);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "read_pixels cmd alloc failed",
                               vr);
            r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
            goto out;
        }

        VkBufferImageCopy region = {
            .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
            .imageExtent = {s->extent.width, s->extent.height, 1},
        };
        vkCmdCopyImageToBuffer(cmd, s->images[slot], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               staging->buffer, 1, &region);

        VkMemoryBarrier2 mb = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
            .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT,
        };
        VkDependencyInfo di = {
            .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
            .memoryBarrierCount = 1,
            .pMemoryBarriers = &mb,
        };
        vkCmdPipelineBarrier2(cmd, &di);

        vr = vkEndCommandBuffer(cmd);
        if (vr == VK_SUCCESS)
            vr = optics_gfx_vk_submit_one_shot_and_wait(d, cmd);
        optics_gfx_vk_cmd_object_destroyed(d, pool);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "read_pixels copy submit failed",
                               vr);
            r = (vr == VK_TIMEOUT) ? OPTICS_GFX_ERROR_TIMEOUT : OPTICS_GFX_ERROR_BACKEND_FAILURE;
            goto out;
        }
    }

    r = invalidate_readback_staging(d, staging);
    if (r != OPTICS_GFX_OK)
        goto out;
    readback_convert_pixels(s->format, staging->alloc.mapped, dst,
                            (size_t)read_width * read_height);
    r = OPTICS_GFX_OK;

out:
    if (!persistent_staging)
        optics_gfx_vk_staging_release(d, staging);
    return r;
}

optics_gfx_result optics_gfx_frame_request_readback(optics_gfx_frame *f) {
    if (!f || !f->surface || f->state != OPTICS_GFX_FRAME_STATE_RECORDING)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    optics_gfx_readback_region full = {
        .width = f->surface->extent.width,
        .height = f->surface->extent.height,
    };
    return optics_gfx_frame_request_readback_region(f, &full);
}

optics_gfx_result
optics_gfx_frame_request_readback_region(optics_gfx_frame *f,
                                         const optics_gfx_readback_region *region) {
    if (!f || !f->surface || f->state != OPTICS_GFX_FRAME_STATE_RECORDING)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    if (!region || !region->width || !region->height)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_surface *s = f->surface;
    if (region->x > s->extent.width || region->y > s->extent.height ||
        region->width > s->extent.width - region->x ||
        region->height > s->extent.height - region->y || region->x > INT32_MAX ||
        region->y > INT32_MAX) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_RANGE,
                        "readback region lies outside surface extent");
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    }
    /* A require_readback offscreen surface continuously snapshots the complete
     * image for its legacy surface-owned read_pixels API. It cannot expose a
     * detachable region snapshot without changing that contract. */
    if (s->offscreen_require_readback &&
        (region->x != 0 || region->y != 0 || region->width != s->extent.width ||
         region->height != s->extent.height)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "region capture is unsupported on require_readback surfaces");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    optics_gfx_result r =
        optics_gfx_surface_prepare_readback_region(s, region->width, region->height);
    if (r != OPTICS_GFX_OK)
        return r;
    f->readback_requested = true;
    f->readback_region = *region;
    return OPTICS_GFX_OK;
}
