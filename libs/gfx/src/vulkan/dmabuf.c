/*
 * gfx/dmabuf.c - import a Linux dma-buf as a sampled optics_gfx_image.
 *
 * Uses VK_EXT_image_drm_format_modifier to create a VkImage whose memory
 * layout matches the producer's DRM modifier, VK_KHR_external_memory_fd to
 * import the plane's file descriptor, and a dedicated allocation bound to it.
 * An optional Linux sync_file acquire fence can be imported as an external
 * semaphore and waited by the foreign-queue acquire. The image is then
 * registered in the bindless heap, so the canvas samples it like any other
 * optics_gfx_image.
 *
 * Shared, native disjoint and independent-plane imports all publish one image.
 * The producer supplies an acquire fence or completes its writes before import.
 *
 * This is a core-level facility: device.c / surface.c / frame.c call the
 * acquire-semaphore pool helpers and optics_gfx_dmabuf_supported unconditionally
 * (ADR-0052: no #ifdef at call sites), so meson compiles this file (or its
 * non-Linux stub) regardless of the canvas module gate. The one entry point
 * that genuinely needs canvas internals, optics_gfx_canvas_wait_dmabuf_acquire,
 * lives in src/canvas/vulkan/dmabuf_acquire.c.
 */

#include "frame.h"
#include "image_internal.h"
#include <optics/gfx/dmabuf.h>

#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static_assert(OPTICS_GFX_DMABUF_MAX_PLANES == OPTICS_GFX_VK_MAX_MEMORY_PLANES,
              "an image must hold one VkDeviceMemory per dma-buf plane");

/* The Vulkan format of a dma-buf: the shared mapping plus the planar YCbCr
 * formats, which only an import may name (see optics_gfx_format_is_ycbcr). */
static VkFormat dmabuf_vk_format(optics_gfx_format f) {
    switch (f) {
    case OPTICS_GFX_FORMAT_NV12:
        return VK_FORMAT_G8_B8R8_2PLANE_420_UNORM;
    case OPTICS_GFX_FORMAT_P010:
        return VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16;
    default:
        return optics_gfx_format_to_vk(f);
    }
}

/* Mutable DRM images require a view format list both at capability query
 * and creation. These are also the exact formats bound for sampling. */
static VkImageFormatListCreateInfo dmabuf_view_formats(VkFormat format) {
    static const VkFormat nv12[] = {VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM};
    static const VkFormat p010[] = {VK_FORMAT_R16_UNORM, VK_FORMAT_R16G16_UNORM};
    VkImageFormatListCreateInfo list = {.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO};
    if (format == VK_FORMAT_G8_B8R8_2PLANE_420_UNORM)
        list.pViewFormats = nv12;
    else if (format == VK_FORMAT_G10X6_B10X6R10X6_2PLANE_420_UNORM_3PACK16)
        list.pViewFormats = p010;
    list.viewFormatCount = list.pViewFormats ? 2u : 0u;
    return list;
}

/* Creation flags an import needs: a YCbCr image is sampled through one view
 * per plane, each reinterpreting its plane (MUTABLE_FORMAT, EXTENDED_USAGE);
 * separately allocated planes bind one memory each (DISJOINT). The capability
 * probes take the same flags, so a probe never approves an image the import
 * then cannot create. */
static VkImageCreateFlags dmabuf_create_flags(optics_gfx_format f, bool disjoint) {
    VkImageCreateFlags flags = 0;
    if (optics_gfx_format_is_ycbcr(f))
        flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
    if (disjoint)
        flags |= VK_IMAGE_CREATE_DISJOINT_BIT;
    return flags;
}

static bool disjoint_dmabuf_binding_is_broken(optics_gfx_device *d) {
    VkPhysicalDeviceDriverProperties driver = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES,
    };
    VkPhysicalDeviceProperties2 props = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
        .pNext = &driver,
    };
    vkGetPhysicalDeviceProperties2(d->physical_device, &props);

    /* Lavapipe can advertise disjoint DRM images while binding every
     * VK_IMAGE_ASPECT_MEMORY_PLANE_* bit to plane zero (reproduced on
     * Mesa 26.1.3). Sampling the remaining unbound plane can crash.
     * Re-enable after an upstream fix passes the padded-plane pixel test. */
    return driver.driverID == VK_DRIVER_ID_MESA_LLVMPIPE;
}

static uint32_t dmabuf_min_bytes_per_pixel(optics_gfx_format f) {
    switch (f) {
    case OPTICS_GFX_FORMAT_R8_UNORM:
    case OPTICS_GFX_FORMAT_NV12:
        return 1;
    case OPTICS_GFX_FORMAT_P010:
        return 2;
    case OPTICS_GFX_FORMAT_RGBA8_UNORM:
    case OPTICS_GFX_FORMAT_BGRA8_UNORM:
    case OPTICS_GFX_FORMAT_RGBA8_SRGB:
    case OPTICS_GFX_FORMAT_BGRA8_SRGB:
    case OPTICS_GFX_FORMAT_RGB10A2_UNORM:
        return 4;
    case OPTICS_GFX_FORMAT_RGBA16_SFLOAT:
        return 8;
    case OPTICS_GFX_FORMAT_R32_SFLOAT:
        return 4;
    case OPTICS_GFX_FORMAT_RG32_SFLOAT:
        return 8;
    case OPTICS_GFX_FORMAT_RGB32_SFLOAT:
        return 12;
    case OPTICS_GFX_FORMAT_RGBA32_SFLOAT:
        return 16;
    default:
        return 0;
    }
}

static VkFormatFeatureFlags dmabuf_modifier_features(optics_gfx_device *d, VkFormat format,
                                                     uint64_t modifier, uint32_t plane_count) {
    VkDrmFormatModifierPropertiesListEXT list = {
        .sType = VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT,
    };
    VkFormatProperties2 props = {
        .sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2,
        .pNext = &list,
    };
    vkGetPhysicalDeviceFormatProperties2(d->physical_device, format, &props);
    if (list.drmFormatModifierCount == 0)
        return 0;

    VkDrmFormatModifierPropertiesEXT stack_mods[64] = {};
    VkDrmFormatModifierPropertiesEXT *mods = stack_mods;
    /* Capacity of `mods`. The second query below reports the real count again,
     * and a driver is allowed to report more than the first query asked for;
     * iterating that larger count would read past the array. Pin the loop bound
     * to what was actually allocated. */
    const uint32_t capacity = list.drmFormatModifierCount;
    if (capacity > 64u) {
        mods = optics_gfx_internal_alloc(d, sizeof(*mods) * capacity);
        if (!mods)
            return 0;
    }

    list.pDrmFormatModifierProperties = mods;
    list.drmFormatModifierCount = capacity;
    vkGetPhysicalDeviceFormatProperties2(d->physical_device, format, &props);
    if (list.drmFormatModifierCount > capacity)
        list.drmFormatModifierCount = capacity;

    VkFormatFeatureFlags features = 0;
    for (uint32_t i = 0; i < list.drmFormatModifierCount; ++i) {
        const VkDrmFormatModifierPropertiesEXT *m = &mods[i];
        if (m->drmFormatModifier == modifier && m->drmFormatModifierPlaneCount == plane_count) {
            features = m->drmFormatModifierTilingFeatures;
            break;
        }
    }

    if (mods != stack_mods)
        optics_gfx_internal_free(d, mods);
    return features;
}

static bool external_image_importable(optics_gfx_device *d, VkFormat format,
                                      VkImageCreateFlags flags, uint64_t modifier, uint32_t width,
                                      uint32_t height) {
    const VkImageFormatListCreateInfo views = dmabuf_view_formats(format);
    VkPhysicalDeviceExternalImageFormatInfo external_info = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,
        .pNext = views.viewFormatCount ? &views : nullptr,
        .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
    };
    VkPhysicalDeviceImageDrmFormatModifierInfoEXT modifier_info = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_DRM_FORMAT_MODIFIER_INFO_EXT,
        .pNext = &external_info,
        .drmFormatModifier = modifier,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .queueFamilyIndexCount = 0,
        .pQueueFamilyIndices = nullptr,
    };
    VkPhysicalDeviceImageFormatInfo2 info = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
        .pNext = &modifier_info,
        .format = format,
        .type = VK_IMAGE_TYPE_2D,
        .tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
        .usage = VK_IMAGE_USAGE_SAMPLED_BIT,
        .flags = flags,
    };
    VkExternalImageFormatProperties external_props = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES,
    };
    VkImageFormatProperties2 props = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,
        .pNext = &external_props,
    };
    VkResult vr = vkGetPhysicalDeviceImageFormatProperties2(d->physical_device, &info, &props);
    if (vr != VK_SUCCESS)
        return false;
    if ((external_props.externalMemoryProperties.externalMemoryFeatures &
         VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) == 0) {
        return false;
    }
    return width <= props.imageFormatProperties.maxExtent.width &&
           height <= props.imageFormatProperties.maxExtent.height;
}

/* Whether a modifier of `format` is one a buffer may be allocated with: the
 * device samples it with 1..=OPTICS_GFX_DMABUF_MAX_PLANES planes and imports it
 * as dma-buf memory. Dimensions are negotiated separately by clients, so the
 * probe uses 2x2, the smallest extent valid for 4:2:0 chroma as well as RGB. */
static bool modifier_qualifies(optics_gfx_device *d, optics_gfx_format format, VkFormat vfmt,
                               const VkDrmFormatModifierPropertiesEXT *m) {
    if ((m->drmFormatModifierTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) == 0)
        return false;
    if (m->drmFormatModifierPlaneCount == 0 ||
        m->drmFormatModifierPlaneCount > OPTICS_GFX_DMABUF_MAX_PLANES)
        return false;
    return external_image_importable(d, vfmt, dmabuf_create_flags(format, false),
                                     m->drmFormatModifier, 2, 2);
}

/* Enumerate the DRM modifiers a buffer of `format` may use to be both
 * sampleable and importable as external dma-buf memory: the set a compositor
 * should advertise so clients allocate GPU-optimal layouts instead of falling
 * back to DRM_FORMAT_MOD_LINEAR. Reuses the same two property queries that
 * validate a concrete import. */
static optics_gfx_result dmabuf_enum_sampleable_importable_modifiers(optics_gfx_device *d,
                                                                     optics_gfx_format format,
                                                                     VkFormat vfmt, uint64_t *out,
                                                                     uint32_t *inout_count) {
    if (!out && *inout_count != 0)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    VkDrmFormatModifierPropertiesListEXT list = {
        .sType = VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT,
    };
    VkFormatProperties2 props = {
        .sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2,
        .pNext = &list,
    };
    vkGetPhysicalDeviceFormatProperties2(d->physical_device, vfmt, &props);
    if (list.drmFormatModifierCount == 0) {
        *inout_count = 0;
        return OPTICS_GFX_OK;
    }

    const uint32_t capacity = list.drmFormatModifierCount;
    VkDrmFormatModifierPropertiesEXT *mods = optics_gfx_internal_alloc(d, sizeof(*mods) * capacity);
    if (!mods)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    list.pDrmFormatModifierProperties = mods;
    vkGetPhysicalDeviceFormatProperties2(d->physical_device, vfmt, &props);

    /* Compact in place so each modifier needs only one importability query.
     * Leave the caller's buffer untouched if it cannot hold the result. */
    uint32_t qualified = 0;
    for (uint32_t i = 0; i < list.drmFormatModifierCount && i < capacity; ++i) {
        if (modifier_qualifies(d, format, vfmt, &mods[i]))
            mods[qualified++] = mods[i];
    }

    const uint32_t available = *inout_count;
    *inout_count = qualified;
    if (available < qualified) {
        optics_gfx_internal_free(d, mods);
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (out) {
        for (uint32_t i = 0; i < qualified; ++i)
            out[i] = mods[i].drmFormatModifier;
    }
    optics_gfx_internal_free(d, mods);
    return OPTICS_GFX_OK;
}

static VkSemaphore create_sync_fd_semaphore(optics_gfx_device *d) {
    VkExportSemaphoreCreateInfo export_info = {
        .sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    VkSemaphoreCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = &export_info,
    };
    VkSemaphore semaphore = VK_NULL_HANDLE;
    VkResult vr = optics_gfx_vk_create_semaphore(d, &sci, &semaphore);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                           "dma-buf acquire semaphore create failed", vr);
        return VK_NULL_HANDLE;
    }
    return semaphore;
}

static VkSemaphore take_acquire_semaphore(optics_gfx_device *d) {
    VkSemaphore semaphore = VK_NULL_HANDLE;
    if (d->dmabuf_acquire_pool_lock_initialized) {
        optics_gfx_platform_mutex_lock(&d->dmabuf_acquire_pool_lock);
        if (d->dmabuf_acquire_pool_count > 0)
            semaphore = d->dmabuf_acquire_pool[--d->dmabuf_acquire_pool_count];
        optics_gfx_platform_mutex_unlock(&d->dmabuf_acquire_pool_lock);
    }
    return semaphore ? semaphore : create_sync_fd_semaphore(d);
}

void optics_gfx_dmabuf_acquire_semaphore_recycle(optics_gfx_device *d, VkSemaphore semaphore) {
    if (!d || !d->device || !semaphore)
        return;
    if (!d->dmabuf_acquire_pool_lock_initialized) {
        optics_gfx_vk_semaphore_object_destroyed(d, semaphore);
        return;
    }

    optics_gfx_platform_mutex_lock(&d->dmabuf_acquire_pool_lock);
    if (d->dmabuf_acquire_pool_count == d->dmabuf_acquire_pool_capacity) {
        uint32_t next_capacity =
            d->dmabuf_acquire_pool_capacity ? d->dmabuf_acquire_pool_capacity * 2u : 8u;
        VkSemaphore *grown = optics_gfx_internal_alloc(
            d, (size_t)next_capacity * sizeof(*grown)); // NOLINT(bugprone-sizeof-expression)

        if (grown) {
            if (d->dmabuf_acquire_pool_count > 0)
                memcpy(grown, d->dmabuf_acquire_pool,
                       (size_t)d->dmabuf_acquire_pool_count *
                           sizeof(*grown)); // NOLINT(bugprone-sizeof-expression)
            optics_gfx_internal_free(d, d->dmabuf_acquire_pool);
            d->dmabuf_acquire_pool = grown;
            d->dmabuf_acquire_pool_capacity = next_capacity;
        }
    }
    if (d->dmabuf_acquire_pool_count < d->dmabuf_acquire_pool_capacity) {
        d->dmabuf_acquire_pool[d->dmabuf_acquire_pool_count++] = semaphore;
        semaphore = VK_NULL_HANDLE;
    }
    optics_gfx_platform_mutex_unlock(&d->dmabuf_acquire_pool_lock);

    if (semaphore)
        optics_gfx_vk_semaphore_object_destroyed(d, semaphore);
}

void optics_gfx_dmabuf_acquire_semaphore_pool_destroy(optics_gfx_device *d) {
    if (!d)
        return;
    if (d->dmabuf_acquire_pool_lock_initialized)
        optics_gfx_platform_mutex_lock(&d->dmabuf_acquire_pool_lock);
    VkSemaphore *pool = d->dmabuf_acquire_pool;
    uint32_t count = d->dmabuf_acquire_pool_count;
    d->dmabuf_acquire_pool = nullptr;
    d->dmabuf_acquire_pool_count = 0;
    d->dmabuf_acquire_pool_capacity = 0;
    if (d->dmabuf_acquire_pool_lock_initialized)
        optics_gfx_platform_mutex_unlock(&d->dmabuf_acquire_pool_lock);

    if (d->device) {
        for (uint32_t i = 0; i < count; ++i)
            optics_gfx_vk_semaphore_object_destroyed(d, pool[i]);
    }
    optics_gfx_internal_free(d, pool);
}

static optics_gfx_result import_sync_fd_payload(optics_gfx_device *d, int acquire_sync_fd,
                                                VkSemaphore semaphore) {
    int import_fd = fcntl(acquire_sync_fd, F_DUPFD_CLOEXEC, 0);
    if (import_fd < 0) {
        optics_gfx_result dr =
            (errno == EBADF) ? OPTICS_GFX_ERROR_INVALID_ARGUMENT : OPTICS_GFX_ERROR_BACKEND_FAILURE;
        OPTICS_GFX_FAIL(dr, "failed to duplicate acquire_sync_fd for Vulkan import");
        return dr;
    }

    PFN_vkImportSemaphoreFdKHR pImportSemaphoreFd =
        (PFN_vkImportSemaphoreFdKHR)vkGetDeviceProcAddr(d->device, "vkImportSemaphoreFdKHR");
    if (!pImportSemaphoreFd) {
        close(import_fd);
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "VK_KHR_external_semaphore_fd entry point missing");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }

    VkImportSemaphoreFdInfoKHR import_info = {
        .sType = VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,
        .semaphore = semaphore,
        .flags = VK_SEMAPHORE_IMPORT_TEMPORARY_BIT,
        .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
        .fd = import_fd,
    };
    VkResult vr = pImportSemaphoreFd(d->device, &import_info);
    if (vr != VK_SUCCESS) {
        close(import_fd);
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                           "dma-buf acquire semaphore import failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    /* A successful SYNC_FD import transfers ownership of import_fd. */
    return OPTICS_GFX_OK;
}

static optics_gfx_result import_sync_fd_semaphore(optics_gfx_device *d, int acquire_sync_fd,
                                                  VkSemaphore *out) {
    *out = VK_NULL_HANDLE;
    VkSemaphore semaphore = create_sync_fd_semaphore(d);
    if (!semaphore)
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    optics_gfx_result r = import_sync_fd_payload(d, acquire_sync_fd, semaphore);
    if (r != OPTICS_GFX_OK) {
        optics_gfx_vk_semaphore_object_destroyed(d, semaphore);
        return r;
    }
    *out = semaphore;
    return OPTICS_GFX_OK;
}

/* Cross-TU body for the canvas-level optics_gfx_canvas_wait_dmabuf_acquire
 * (src/canvas/vulkan/dmabuf_acquire.c): import `acquire_sync_fd` as a temporary
 * SYNC_FD payload on a pooled semaphore. The stub twin reports
 * OPTICS_GFX_ERROR_UNSUPPORTED so the canvas file stays platform-neutral. */
optics_gfx_result optics_gfx_dmabuf_import_acquire_semaphore(optics_gfx_device *d,
                                                             int acquire_sync_fd,
                                                             VkSemaphore *out) {
    *out = take_acquire_semaphore(d);
    if (!*out)
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    optics_gfx_result r = import_sync_fd_payload(d, acquire_sync_fd, *out);
    if (r != OPTICS_GFX_OK) {
        /* The import did not install a temporary payload, so this handle is
         * safe to destroy immediately. */
        optics_gfx_vk_semaphore_object_destroyed(d, *out);
        *out = VK_NULL_HANDLE;
    }
    return r;
}

void optics_gfx_dmabuf_close_fd(int fd) {
    close(fd);
}

/* The FOREIGN -> graphics-family acquire transition is submitted
 * deferred: the batch waits on acquire_sem GPU-side, so the calling
 * thread never blocks on the producer's fence, and later same-queue
 * work (the frame that samples this image) is ordered after the
 * transition by queue submission order alone. On success the parked
 * pending entry owns both the command pool and acquire_sem, recycled
 * once the batch's fence signals. */
static optics_gfx_result dmabuf_transition_image_layout(optics_gfx_device *d,
                                                        const optics_gfx_image *im,
                                                        VkSemaphore acquire_sem) {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkResult vr = optics_gfx_vk_new_transient_cmd(d, d->graphics_family, &pool, &cmd);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "dma-buf transition begin failed", vr);
        goto fail;
    }

    optics_gfx_vk_foreign_transfer(cmd, im, true);

    vr = vkEndCommandBuffer(cmd);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "dma-buf transition end failed", vr);
        goto fail;
    }

    {
        VkFence fence = VK_NULL_HANDLE;
        uint64_t serial = 0;
        vr = optics_gfx_vk_submit_upload(d, d->graphics_queue, cmd, acquire_sem,
                                         VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_NULL_HANDLE, 0,
                                         &fence, &serial);
        if (vr == VK_SUCCESS) {
            /* Ownership of the command pool, command buffer, and acquire_sem
             * moves to the pending entry; the pool is recycled back to the
             * graphics-family transient pool cache when the batch retires. */
            optics_gfx_vk_upload_pending_park_families(d, fence, pool, d->graphics_family, cmd,
                                                       VK_NULL_HANDLE, UINT32_MAX, VK_NULL_HANDLE,
                                                       acquire_sem, nullptr, serial);
            return OPTICS_GFX_OK;
        }
    }

fail:
    if (pool)
        optics_gfx_vk_cmd_object_destroyed(d, pool);
    optics_gfx_result r = vr == VK_TIMEOUT             ? OPTICS_GFX_ERROR_TIMEOUT
                          : vr == VK_ERROR_DEVICE_LOST ? OPTICS_GFX_ERROR_DEVICE_LOST
                                                       : OPTICS_GFX_ERROR_BACKEND_FAILURE;
    OPTICS_GFX_FAIL_VK(r, "dma-buf transition submit failed", vr);
    return r;
}

bool optics_gfx_dmabuf_supported(const optics_gfx_device *d) {
    return d && (d->enabled_features & OPTICS_GFX_DEVICE_FEATURE_DMABUF) != 0;
}

bool optics_gfx_dmabuf_sync_supported(const optics_gfx_device *d) {
    return d && (d->enabled_features & OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE) != 0;
}

optics_gfx_result
optics_gfx_dmabuf_format_modifiers(optics_gfx_device *d,
                                   const optics_gfx_dmabuf_format_modifiers_opts *opts) {
    if (!d || !opts || !opts->inout_count)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_format format = opts->format;
    uint64_t *out_modifiers = opts->out_modifiers;
    uint32_t *inout_count = opts->inout_count;
    if (!out_modifiers && *inout_count != 0)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    /* A device without dma-buf enabled has no importable modifiers to
     * report; surface the empty set rather than a capability error so a caller
     * advertising formats still degrades to "no dmabuf" cleanly. */
    if (!optics_gfx_dmabuf_supported(d)) {
        *inout_count = 0;
        return OPTICS_GFX_OK;
    }
    VkFormat vfmt = dmabuf_vk_format(format);
    if (vfmt == VK_FORMAT_UNDEFINED)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    return dmabuf_enum_sampleable_importable_modifiers(d, format, vfmt, out_modifiers, inout_count);
}

/* Create a sampled view of `aspect` and register it in the bindless heap. On
 * failure whatever was created is left in *out_view / *out_bindless for the
 * caller's unwind. */
static optics_gfx_result dmabuf_plane_view(optics_gfx_device *d, VkImage image, VkFormat format,
                                           VkImageAspectFlags aspect, VkImageView *out_view,
                                           optics_gfx_bindless_handle *out_bindless) {
    VkImageViewCreateInfo ivci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = format,
        .subresourceRange = {.aspectMask = aspect, .levelCount = 1, .layerCount = 1},
    };
    VkResult vr = optics_gfx_vk_create_image_view(d->device, &ivci, out_view);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "dma-buf vkCreateImageView failed",
                           vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    return optics_gfx_bindless_register_image(
        d, *out_view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, out_bindless);
}

/* One allocation may hold every DRM plane. A native disjoint VkImage
 * binds several allocations. Only two independent colour planes can be
 * represented by a pair of ordinary images (ADR-0237). */
typedef struct {
    VkFormat format;
    VkImageCreateFlags flags;
    uint32_t width, height;
    uint32_t plane_count;
    const VkSubresourceLayout *layouts;
} dmabuf_image_spec;

static bool can_import_image(optics_gfx_device *d, const dmabuf_image_spec *spec,
                             uint64_t modifier) {
    const VkFormatFeatureFlags features =
        dmabuf_modifier_features(d, spec->format, modifier, spec->plane_count);
    if (!(features & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
        return false;
    if ((spec->flags & VK_IMAGE_CREATE_DISJOINT_BIT) &&
        !(features & VK_FORMAT_FEATURE_DISJOINT_BIT))
        return false;
    return external_image_importable(d, spec->format, spec->flags, modifier, spec->width,
                                     spec->height);
}

/* A modifier is opaque in general: support for the same number on three
 * formats does not imply identical plane layouts. These Linux drm_fourcc.h
 * layouts define independent, uncompressed planes. Reject unknown layouts
 * and auxiliary memory planes rather than guessing at their addressing. */
static bool independent_plane_layout(uint64_t modifier) {
    constexpr uint64_t linear = 0;
    constexpr uint64_t intel_x_tiled = UINT64_C(0x0100000000000001);
    constexpr uint64_t intel_4_tiled = UINT64_C(0x0100000000000009);
    return modifier == linear || modifier == intel_x_tiled || modifier == intel_4_tiled;
}

static VkResult create_import_image(optics_gfx_device *d, const dmabuf_image_spec *spec,
                                    uint64_t modifier, VkImage *out) {
    const VkImageFormatListCreateInfo views = dmabuf_view_formats(spec->format);
    VkImageDrmFormatModifierExplicitCreateInfoEXT mod_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT,
        .pNext = views.viewFormatCount ? &views : nullptr,
        .drmFormatModifier = modifier,
        .drmFormatModifierPlaneCount = spec->plane_count,
        .pPlaneLayouts = spec->layouts,
    };
    VkExternalMemoryImageCreateInfo ext_info = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
        .pNext = &mod_info,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
    };
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = &ext_info,
        .flags = spec->flags,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = spec->format,
        .extent = {spec->width, spec->height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
        .usage = VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    return optics_gfx_vk_create_image(d->device, &ici, out);
}

optics_gfx_result optics_gfx_image_import_dmabuf(optics_gfx_device *d,
                                                 const optics_gfx_dmabuf_image_desc *desc,
                                                 optics_gfx_image **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!d || !desc)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (desc->type != OPTICS_GFX_TYPE_DMABUF_IMAGE_DESC) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "desc->type != OPTICS_GFX_TYPE_DMABUF_IMAGE_DESC");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->width == 0 || desc->height == 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "dmabuf image zero-extent");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->plane_count == 0 || desc->plane_count > OPTICS_GFX_DMABUF_MAX_PLANES) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "dma-buf plane_count must be in 1..=OPTICS_GFX_DMABUF_MAX_PLANES");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->ownership != OPTICS_GFX_DMABUF_OWNERSHIP_BORROWED &&
        desc->ownership != OPTICS_GFX_DMABUF_OWNERSHIP_EXCLUSIVE) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "dma-buf ownership value is invalid");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->has_acquire_sync_fd && desc->acquire_sync_fd < 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "dma-buf acquire_sync_fd is invalid");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    for (uint32_t i = 0; i < desc->plane_count; ++i) {
        if (desc->planes[i].fd < 0) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "dma-buf plane fd is invalid");
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        }
        if (desc->has_acquire_sync_fd && desc->planes[i].fd == desc->acquire_sync_fd) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                            "dma-buf plane and acquire sync file must use different fds");
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        }
        if (desc->planes[i].stride == 0) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "dma-buf plane stride is zero");
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        }
    }
    VkFormat vfmt = dmabuf_vk_format(desc->format);
    if (vfmt == VK_FORMAT_UNDEFINED) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "unsupported dma-buf pixel format");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    const bool ycbcr = optics_gfx_format_is_ycbcr(desc->format);
    if (ycbcr && desc->plane_count < 2u) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "a 2-plane YCbCr dma-buf needs at least 2 planes");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    /* Keep the native 4:2:0 extent contract for every storage topology. */
    if (ycbcr && (desc->width % 2 || desc->height % 2)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "NV12 and P010 dma-buf dimensions must both be even");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    uint32_t min_bpp = dmabuf_min_bytes_per_pixel(desc->format);
    if (min_bpp == 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "unsupported dma-buf sampled format");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    if (desc->planes[0].stride / min_bpp < desc->width) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "dma-buf stride is smaller than width * pixel size");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    /* 4:2:0 chroma: half the luma extent, two components per texel. */
    const uint32_t uv_width = desc->width / 2;
    const uint32_t uv_height = desc->height / 2;
    if (ycbcr && desc->planes[1].stride / (min_bpp * 2u) < uv_width) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "dma-buf chroma stride is smaller than the subsampled width");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }

    /* Planes in one buffer (the usual VA-API / Mesa export, often the same
     * fd repeated) share one allocation; planes in distinct buffers are a
     * separate allocation per plane. Distinct fd numbers can
     * still name one buffer, so identity is the dma-buf inode. */
    bool separate = false;
    struct stat first = {};
    for (uint32_t i = 0; i < desc->plane_count; ++i) {
        if (i != 0 && desc->planes[i].fd == desc->planes[0].fd)
            continue;
        struct stat st = {};
        if (fstat(desc->planes[i].fd, &st) != 0) {
            optics_gfx_result error = errno == EBADF ? OPTICS_GFX_ERROR_INVALID_ARGUMENT
                                                     : OPTICS_GFX_ERROR_BACKEND_FAILURE;
            OPTICS_GFX_FAIL(error, "could not identify dma-buf plane fd");
            return error;
        }
        if (i == 0)
            first = st;
        else if (st.st_dev != first.st_dev || st.st_ino != first.st_ino)
            separate = true;
    }
    if (separate && disjoint_dmabuf_binding_is_broken(d)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "Lavapipe cannot safely bind disjoint DMA-BUF memory planes");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    /* Reject invalid descriptors and unsafe plane bindings independently
     * of optional external-memory support, before any import operation. */
    if (!optics_gfx_dmabuf_supported(d)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "dma-buf import requires OPTICS_GFX_DEVICE_FEATURE_DMABUF");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    if (desc->has_acquire_sync_fd && !optics_gfx_dmabuf_sync_supported(d)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "acquire_sync_fd requires OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    VkSubresourceLayout layouts[OPTICS_GFX_DMABUF_MAX_PLANES] = {};
    for (uint32_t i = 0; i < desc->plane_count; ++i) {
        layouts[i].offset = desc->planes[i].offset;
        layouts[i].rowPitch = desc->planes[i].stride;
    }
    const VkImageFormatListCreateInfo views = dmabuf_view_formats(vfmt);
    dmabuf_image_spec primary = {.format = vfmt,
                                 .flags = dmabuf_create_flags(desc->format, separate),
                                 .width = desc->width,
                                 .height = desc->height,
                                 .plane_count = desc->plane_count,
                                 .layouts = layouts};
    dmabuf_image_spec chroma = {};
    if (!can_import_image(d, &primary, desc->modifier)) {
        if (!separate || !ycbcr || desc->plane_count != 2 ||
            !independent_plane_layout(desc->modifier)) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "unsupported dma-buf format or modifier");
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        }
        primary = (dmabuf_image_spec){.format = views.pViewFormats[0],
                                      .width = desc->width,
                                      .height = desc->height,
                                      .plane_count = 1,
                                      .layouts = &layouts[0]};
        chroma = (dmabuf_image_spec){.format = views.pViewFormats[1],
                                     .width = uv_width,
                                     .height = uv_height,
                                     .plane_count = 1,
                                     .layouts = &layouts[1]};
        if (!can_import_image(d, &primary, desc->modifier) ||
            !can_import_image(d, &chroma, desc->modifier)) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "unsupported dma-buf plane layout");
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        }
    }
    const bool split = chroma.plane_count != 0;
    const bool disjoint = separate && !split;

    optics_gfx_result r = OPTICS_GFX_OK;
    VkSemaphore acquire_sem = VK_NULL_HANDLE;
    if (desc->has_acquire_sync_fd) {
        r = import_sync_fd_semaphore(d, desc->acquire_sync_fd, &acquire_sem);
        if (r != OPTICS_GFX_OK)
            return r;
    }

    const uint32_t mem_count = separate ? desc->plane_count : 1u;
    int import_fd = -1;
    PFN_vkGetMemoryFdPropertiesKHR pGetMemoryFdProperties =
        (PFN_vkGetMemoryFdPropertiesKHR)vkGetDeviceProcAddr(d->device,
                                                            "vkGetMemoryFdPropertiesKHR");
    if (!pGetMemoryFdProperties) {
        if (acquire_sem)
            optics_gfx_vk_semaphore_object_destroyed(d, acquire_sem);
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "VK_KHR_external_memory_fd entry point missing");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }

    optics_gfx_image *im = optics_gfx_internal_alloc(d, sizeof(*im));
    if (!im) {
        if (acquire_sem)
            optics_gfx_vk_semaphore_object_destroyed(d, acquire_sem);
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    atomic_init(&im->ref_count, 1u);
    im->shared = nullptr;
    im->mutable = false;
    im->imported = true;
    im->snapshot_allowed = desc->ownership == OPTICS_GFX_DMABUF_OWNERSHIP_EXCLUSIVE;
    im->color = nullptr;
    im->device = optics_gfx_device_retain(d);
    im->width = desc->width;
    im->height = desc->height;
    im->format = desc->format;
    im->bindless = OPTICS_GFX_BINDLESS_INVALID;
    im->bindless_chroma = OPTICS_GFX_BINDLESS_INVALID;
    im->bindless_storage = OPTICS_GFX_BINDLESS_INVALID;
    im->current_layout = VK_IMAGE_LAYOUT_UNDEFINED;

    VkResult vr = create_import_image(d, &primary, desc->modifier, &im->image);
    if (vr == VK_SUCCESS && split)
        vr = create_import_image(d, &chroma, desc->modifier, &im->image_chroma);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "dma-buf vkCreateImage failed", vr);
        r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
        goto fail;
    }

    static const VkImageAspectFlagBits mem_plane_aspects[OPTICS_GFX_DMABUF_MAX_PLANES] = {
        VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT,
        VK_IMAGE_ASPECT_MEMORY_PLANE_1_BIT_EXT,
        VK_IMAGE_ASPECT_MEMORY_PLANE_2_BIT_EXT,
        VK_IMAGE_ASPECT_MEMORY_PLANE_3_BIT_EXT,
    };

    VkDeviceSize total_imported_size = 0;
    VkBindImageMemoryInfo binds[OPTICS_GFX_DMABUF_MAX_PLANES] = {};
    VkBindImagePlaneMemoryInfo plane_binds[OPTICS_GFX_DMABUF_MAX_PLANES] = {};

    for (uint32_t i = 0; i < mem_count; ++i) {
        /* Only the current duplicate can still belong to us. Vulkan owns
         * every previous one, and the caller keeps the originals until success. */
        import_fd = fcntl(desc->planes[i].fd, F_DUPFD_CLOEXEC, 0);
        if (import_fd < 0) {
            r = errno == EBADF ? OPTICS_GFX_ERROR_INVALID_ARGUMENT
                               : OPTICS_GFX_ERROR_BACKEND_FAILURE;
            OPTICS_GFX_FAIL(r, "failed to duplicate dma-buf fd for Vulkan import");
            goto fail;
        }
        VkMemoryFdPropertiesKHR fd_props = {.sType = VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR};
        vr = pGetMemoryFdProperties(d->device, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
                                    import_fd, &fd_props);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                               "vkGetMemoryFdPropertiesKHR failed", vr);
            r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
            goto fail;
        }

        const VkImage target = split && i == 1 ? im->image_chroma : im->image;
        VkImagePlaneMemoryRequirementsInfo plane_mri = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_PLANE_MEMORY_REQUIREMENTS_INFO,
            .planeAspect = mem_plane_aspects[i],
        };
        VkImageMemoryRequirementsInfo2 mri = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2,
            .pNext = disjoint ? &plane_mri : nullptr,
            .image = target,
        };
        VkMemoryRequirements2 mreq = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
        vkGetImageMemoryRequirements2(d->device, &mri, &mreq);

        uint32_t type_bits = mreq.memoryRequirements.memoryTypeBits & fd_props.memoryTypeBits;
        uint32_t mem_type =
            optics_gfx_vk_find_memory_type(d, type_bits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (mem_type == UINT32_MAX) {
            mem_type = optics_gfx_vk_find_memory_type(d, type_bits, 0);
        }
        if (mem_type == UINT32_MAX) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                            "no memory type for imported dma-buf");
            r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
            goto fail;
        }

        VkMemoryDedicatedAllocateInfo dedicated = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
            .image = target,
        };
        VkImportMemoryFdInfoKHR import_info = {
            .sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,
            .pNext = disjoint ? nullptr : &dedicated,
            .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
            .fd = import_fd,
        };
        VkMemoryAllocateInfo mai = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .pNext = &import_info,
            .allocationSize = mreq.memoryRequirements.size,
            .memoryTypeIndex = mem_type,
        };
        VkDeviceMemory mem = VK_NULL_HANDLE;
        vr = vkAllocateMemory(d->device, &mai, nullptr, &mem);
        if (vr != VK_SUCCESS) {
            if (vr == VK_ERROR_INVALID_EXTERNAL_HANDLE) {
                r = OPTICS_GFX_ERROR_UNSUPPORTED;
                OPTICS_GFX_FAIL_VK(r, "dma-buf cannot satisfy device memory requirements", vr);
            } else {
                r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
                OPTICS_GFX_FAIL_VK(r, "dma-buf vkAllocateMemory failed", vr);
            }
            goto fail;
        }
        import_fd = -1;
        im->imported_memory[i] = mem;
        total_imported_size += mreq.memoryRequirements.size;

        plane_binds[i] = (VkBindImagePlaneMemoryInfo){
            .sType = VK_STRUCTURE_TYPE_BIND_IMAGE_PLANE_MEMORY_INFO,
            .planeAspect = mem_plane_aspects[i],
        };
        binds[i] = (VkBindImageMemoryInfo){
            .sType = VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_INFO,
            .pNext = disjoint ? &plane_binds[i] : nullptr,
            .image = target,
            .memory = mem,
            .memoryOffset = 0,
        };
    }

    vr = vkBindImageMemory2(d->device, mem_count, binds);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "dma-buf vkBindImageMemory2 failed",
                           vr);
        r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
        goto fail;
    }

    /* A YCbCr image is sampled through one view per plane: luma as R, CbCr as
     * RG (16-bit UNORM for P010, whose ten bits sit in the high bits), and
     * the canvas image shader converts them (OPTICS_GFX_CANVAS_PUSH_YCBCR). */
    r = dmabuf_plane_view(d, im->image, ycbcr ? views.pViewFormats[0] : vfmt,
                          ycbcr && !split ? VK_IMAGE_ASPECT_PLANE_0_BIT : VK_IMAGE_ASPECT_COLOR_BIT,
                          &im->view, &im->bindless);
    if (r == OPTICS_GFX_OK && ycbcr)
        r = dmabuf_plane_view(d, split ? im->image_chroma : im->image, views.pViewFormats[1],
                              split ? VK_IMAGE_ASPECT_COLOR_BIT : VK_IMAGE_ASPECT_PLANE_1_BIT,
                              &im->view_chroma, &im->bindless_chroma);
    if (r != OPTICS_GFX_OK)
        goto fail;

    /* ADR-0069/0070: an optional color-space tag on the desc's next
     * chain decodes the imported texels into the working space. */
    r = optics_gfx_image_init_color(d, im, desc->next);
    if (r != OPTICS_GFX_OK)
        goto fail;

    /* Queue the acquire only after every fallible setup step. Once it is
     * submitted, the pending batch owns the semaphore and uses the image. */
    r = dmabuf_transition_image_layout(d, im, acquire_sem);
    if (r != OPTICS_GFX_OK)
        goto fail;
    im->current_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    im->foreign_owned = false;

    *out = im;
    /* The import bypasses the slab; count it so stats and the teardown
     * leak warning see it. Uncounted at retire time via imported_size. */
    optics_gfx_vk_allocator_note_external(d, total_imported_size);
    im->imported_size = total_imported_size;
    for (uint32_t i = 0; i < desc->plane_count; ++i) {
        /* Deduplicate identical fd numbers in case caller passed the same fd
         * across multiple planes. */
        bool already_closed = false;
        for (uint32_t j = 0; j < i; ++j) {
            if (desc->planes[j].fd == desc->planes[i].fd) {
                already_closed = true;
                break;
            }
        }
        if (!already_closed)
            close(desc->planes[i].fd);
    }
    if (desc->has_acquire_sync_fd)
        close(desc->acquire_sync_fd);
    return OPTICS_GFX_OK;

fail:
    if (acquire_sem)
        optics_gfx_vk_semaphore_object_destroyed(d, acquire_sem);
    if (import_fd >= 0)
        close(import_fd);
    if (im->bindless != OPTICS_GFX_BINDLESS_INVALID)
        optics_gfx_bindless_release(d, im->bindless);
    if (im->bindless_chroma != OPTICS_GFX_BINDLESS_INVALID)
        optics_gfx_bindless_release(d, im->bindless_chroma);
    optics_gfx_image_release_color(d, im->color);
    im->color = nullptr;
    if (im->view)
        vkDestroyImageView(d->device, im->view, nullptr);
    if (im->view_chroma)
        vkDestroyImageView(d->device, im->view_chroma, nullptr);
    if (im->image)
        vkDestroyImage(d->device, im->image, nullptr);
    if (im->image_chroma)
        vkDestroyImage(d->device, im->image_chroma, nullptr);
    for (uint32_t i = 0; i < OPTICS_GFX_VK_MAX_MEMORY_PLANES; ++i) {
        if (im->imported_memory[i])
            vkFreeMemory(d->device, im->imported_memory[i], nullptr);
    }
    optics_gfx_device_release(d);
    optics_gfx_internal_free(d, im);
    return r;
}
