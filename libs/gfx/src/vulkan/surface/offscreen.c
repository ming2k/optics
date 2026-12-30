#include "../result.h"
#include "surface_images.h"

#include <optics/gfx/dmabuf.h>
#include <unistd.h>

/* OPTICS_GFX_DRM_FORMAT_MOD_LINEAR == 0 (see drm_fourcc.h). We avoid the libdrm header
 * dependency here because the modifier value is all we need for export, and
 * dmabuf.c (the import side) already keeps the same convention. */
#define OPTICS_GFX_DRM_FORMAT_MOD_LINEAR 0ULL

/* ------------------------------------------------------------------ */
/*  Offscreen images (ADR-0013)                                       */
/* ------------------------------------------------------------------ */

/* Unpublished slots are zero-initialised, with invalid bindless handles.
 * The same teardown covers an incomplete candidate and a retired ring. */
static void destroy_offscreen_storage(optics_gfx_device *d,
                                      optics_gfx_surface_image_storage *storage) {
    for (uint32_t i = 0; i < storage->capacity; ++i) {
        if (storage->bindless[i] != OPTICS_GFX_BINDLESS_INVALID)
            optics_gfx_bindless_release(d, storage->bindless[i]);
        if (storage->views[i])
            vkDestroyImageView(d->device, storage->views[i], nullptr);
        if (storage->images[i])
            vkDestroyImage(d->device, storage->images[i], nullptr);
        if (storage->allocs[i].memory)
            optics_gfx_vk_deallocate(d, &storage->allocs[i]);
        if (storage->render_finished[i])
            optics_gfx_vk_semaphore_object_destroyed(d, storage->render_finished[i]);
    }
    optics_gfx_image_storage_free(d, storage);
}

static void retire_offscreen_images(optics_gfx_surface *s) {
#ifdef OPTICS_GFX_HAVE_DMABUF
    for (uint32_t i = 0; i < s->image_count; ++i) {
        if (s->image_memory_fd[i] >= 0) {
            close(s->image_memory_fd[i]);
            s->image_memory_fd[i] = -1;
        }
    }
#endif
    optics_gfx_surface_image_storage storage = optics_gfx_surface_detach_image_storage(s);
    destroy_offscreen_storage(s->device, &storage);
}

void optics_gfx_surface_destroy_offscreen(optics_gfx_surface *s) {
    optics_gfx_surface_release_readback(s);
    retire_offscreen_images(s);
}

static optics_gfx_result offscreen_check_modifier(optics_gfx_device *d, VkFormat format,
                                                  uint64_t modifier) {
    VkPhysicalDeviceExternalImageFormatInfo eifi = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,
        .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
    };
    VkPhysicalDeviceImageDrmFormatModifierInfoEXT mfi = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_DRM_FORMAT_MODIFIER_INFO_EXT,
        .pNext = &eifi,
        .drmFormatModifier = modifier,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VkPhysicalDeviceImageFormatInfo2 ifi = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
        .pNext = &mfi,
        .format = format,
        .type = VK_IMAGE_TYPE_2D,
        .tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
    };
    VkExternalImageFormatProperties efp = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES,
    };
    VkImageFormatProperties2 ifp = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,
        .pNext = &efp,
    };
    VkResult vr = vkGetPhysicalDeviceImageFormatProperties2(d->physical_device, &ifi, &ifp);
    if (vr == VK_ERROR_FORMAT_NOT_SUPPORTED)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    if (vr != VK_SUCCESS) {
        const optics_gfx_result r = optics_gfx_vk_result(vr);
        OPTICS_GFX_FAIL_VK(r, "offscreen modifier query failed", vr);
        return r;
    }
    return (efp.externalMemoryProperties.externalMemoryFeatures &
            VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT)
               ? OPTICS_GFX_OK
               : OPTICS_GFX_ERROR_UNSUPPORTED;
}

/* Container suitability for the written space's transfer function (the
 * ADR-0013 format field): linear content needs a float container, PQ/HLG
 * need at least 10 bit, gamma encodings accept any colour container.
 * The *_SRGB storage formats are deliberately excluded: the canvas
 * output transform owns the transfer encoding, and hardware re-encoding
 * on store would apply it twice. */
static bool offscreen_format_suitable(optics_gfx_transfer_func tf, VkFormat f) {
    switch (tf) {
    case OPTICS_GFX_TRANSFER_LINEAR:
        return f == VK_FORMAT_R16G16B16A16_SFLOAT;
    case OPTICS_GFX_TRANSFER_PQ:
    case OPTICS_GFX_TRANSFER_HLG:
        return f == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || f == VK_FORMAT_R16G16B16A16_SFLOAT;
    default:
        return f == VK_FORMAT_B8G8R8A8_UNORM || f == VK_FORMAT_R8G8B8A8_UNORM ||
               f == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || f == VK_FORMAT_R16G16B16A16_SFLOAT;
    }
}

/* Default container preference per transfer function when no
 * optics_gfx_surface_offscreen_format_desc constrains it: the historic 8-bit
 * default for gamma encodings, 10-bit then float for HDR, float for
 * linear. */
static uint32_t offscreen_default_formats(optics_gfx_transfer_func tf, VkFormat out[2]) {
    switch (tf) {
    case OPTICS_GFX_TRANSFER_LINEAR:
        out[0] = VK_FORMAT_R16G16B16A16_SFLOAT;
        return 1;
    case OPTICS_GFX_TRANSFER_PQ:
    case OPTICS_GFX_TRANSFER_HLG:
        out[0] = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
        out[1] = VK_FORMAT_R16G16B16A16_SFLOAT;
        return 2;
    default:
        out[0] = VK_FORMAT_B8G8R8A8_UNORM;
        out[1] = VK_FORMAT_R8G8B8A8_UNORM;
        return 2;
    }
}

/* Feature check for the plain OPTIMAL-tiling (non-export) path; the
 * modifier path checks per-modifier tiling features instead. */
static bool offscreen_format_optimal_renderable(optics_gfx_device *d, VkFormat format) {
    VkFormatProperties props;
    vkGetPhysicalDeviceFormatProperties(d->physical_device, format, &props);
    const VkFormatFeatureFlags need =
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
        VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    return (props.optimalTilingFeatures & need) == need;
}

/* Query which modifiers support rendering + export for `format`.
 * `allowed_modifiers`, when present, is a producer preference order:
 * compositors put device-native tiled layouts first and LINEAR last.
 * Respecting that order is essential for high-resolution animated
 * scanout targets; unconditionally preferring LINEAR turns every
 * frame into an uncompressed full-image memory write. Without an
 * explicit order, prefer any native layout and keep LINEAR as the
 * compatibility fallback. */
static optics_gfx_result offscreen_pick_modifier(optics_gfx_surface *s, VkFormat format,
                                                 uint64_t *out) {
    optics_gfx_device *d = s->device;
    const uint64_t *allowed_modifiers = s->offscreen_allowed_modifiers;
    const uint32_t allowed_modifier_count = s->offscreen_allowed_modifier_count;
    VkDrmFormatModifierPropertiesListEXT list = {
        .sType = VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT,
    };
    VkFormatProperties2 fprops = {
        .sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2,
        .pNext = &list,
    };
    vkGetPhysicalDeviceFormatProperties2(d->physical_device, format, &fprops);
    if (list.drmFormatModifierCount == 0)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    VkDrmFormatModifierPropertiesEXT *mods =
        optics_gfx_internal_alloc(d, sizeof(*mods) * list.drmFormatModifierCount);
    if (!mods) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY, "offscreen modifier allocation failed");
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    list.pDrmFormatModifierProperties = mods;
    vkGetPhysicalDeviceFormatProperties2(d->physical_device, format, &fprops);
    const VkFormatFeatureFlags need =
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
        VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    const uint32_t passes = allowed_modifiers ? allowed_modifier_count : 2;
    optics_gfx_result result = OPTICS_GFX_ERROR_UNSUPPORTED;
    for (uint32_t pass = 0; pass < passes && result == OPTICS_GFX_ERROR_UNSUPPORTED; ++pass) {
        for (uint32_t i = 0; i < list.drmFormatModifierCount; ++i) {
            const uint64_t modifier = mods[i].drmFormatModifier;
            if (allowed_modifiers) {
                if (modifier != allowed_modifiers[pass])
                    continue;
            } else if ((modifier == OPTICS_GFX_DRM_FORMAT_MOD_LINEAR) != (pass == 1)) {
                continue;
            }
            if ((mods[i].drmFormatModifierTilingFeatures & need) != need ||
                mods[i].drmFormatModifierPlaneCount != 1)
                continue;
            result = offscreen_check_modifier(d, format, modifier);
            if (result == OPTICS_GFX_ERROR_UNSUPPORTED)
                continue;
            if (result == OPTICS_GFX_OK)
                *out = modifier;
            break;
        }
    }
    optics_gfx_internal_free(d, mods);
    return result;
}

/* One color image per frame slot; image index == frame slot, so the
 * per-slot fence already serialises reuse. `allowed_modifiers == NULL` keeps
 * the general offscreen behaviour; a non-NULL list constrains zero-copy
 * export to modifiers accepted by the external consumer. */
optics_gfx_result optics_gfx_surface_create_offscreen(optics_gfx_surface *s, uint32_t w,
                                                      uint32_t h) {
    const uint64_t *allowed_modifiers = s->offscreen_allowed_modifiers;
    const uint32_t allowed_modifier_count = s->offscreen_allowed_modifier_count;
    if (w == 0 || h == 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "offscreen surface needs non-zero width and height");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }

    const VkPhysicalDeviceLimits *limits = &s->device->props.limits;
    if (w > limits->maxImageDimension2D || h > limits->maxImageDimension2D ||
        w > limits->maxFramebufferWidth || h > limits->maxFramebufferHeight) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_RANGE, "offscreen extent exceeds device limits");
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    }

    /* Only devices with dma-buf enabled may negotiate exportable images.
     * Explicit readback always uses an ordinary optimal-tiling image. */
    optics_gfx_device *d = s->device;
    bool want_export = optics_gfx_dmabuf_supported(d) && !s->offscreen_require_readback;

    /* Negotiate the (space, container) pair. Spaces are walked in
     * caller-preference order (default sRGB); the container follows the
     * transfer function of what is actually written — an output override
     * pins it. A candidate format must suit the transfer, be renderable,
     * and — when dma-buf export is wanted — offer an exportable modifier.
     * The first workable pair wins. */
    uint32_t space_count;
    const optics_gfx_color_space *spaces = surface_color_spaces(s, &space_count);

    VkFormat picked_format = VK_FORMAT_UNDEFINED;
    optics_gfx_color_space picked_space = OPTICS_GFX_COLOR_SPACE_SRGB;
    uint64_t chosen_modifier = 0;
    bool use_modifier = false;
    for (uint32_t si = 0; si < space_count && picked_format == VK_FORMAT_UNDEFINED; ++si) {
        optics_gfx_color_space space = spaces[si];
        optics_gfx_transfer_func tf =
            s->has_output_override ? s->output_override.transfer : space.transfer;
        /* Container candidates: the caller's explicit list filtered by
         * transfer suitability, else the transfer defaults. */
        VkFormat candidates[8];
        uint32_t candidate_count = 0;
        if (s->offscreen_format_count > 0) {
            for (uint32_t i = 0; i < s->offscreen_format_count && candidate_count < 8; ++i) {
                VkFormat f = optics_gfx_format_to_vk(s->offscreen_formats[i]);
                if (f != VK_FORMAT_UNDEFINED && offscreen_format_suitable(tf, f))
                    candidates[candidate_count++] = f;
            }
        } else {
            candidate_count = offscreen_default_formats(tf, candidates);
        }
        if (want_export) {
            for (uint32_t fi = 0; fi < candidate_count; ++fi) {
                uint64_t mod;
                const optics_gfx_result r = offscreen_pick_modifier(s, candidates[fi], &mod);
                if (r == OPTICS_GFX_ERROR_UNSUPPORTED)
                    continue;
                if (r != OPTICS_GFX_OK)
                    return r;
                picked_format = candidates[fi];
                picked_space = space;
                chosen_modifier = mod;
                use_modifier = true;
                break;
            }
            /* With an explicit consumer modifier list exportability is a
             * hard requirement: try the next space instead of falling
             * back to a non-exportable image. */
            if (allowed_modifiers && allowed_modifier_count > 0)
                continue;
        }
        for (uint32_t fi = 0; fi < candidate_count && picked_format == VK_FORMAT_UNDEFINED; ++fi) {
            if (offscreen_format_optimal_renderable(d, candidates[fi])) {
                picked_format = candidates[fi];
                picked_space = space;
            }
        }
    }

    if (allowed_modifiers && !use_modifier) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "no shared renderable/exportable dma-buf modifier");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    if (picked_format == VK_FORMAT_UNDEFINED) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "no device-supported offscreen format suits the requested color space");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }

    /* Keep the old ring, its descriptor cache and its readback snapshot live
     * until all allocations for the new generation have succeeded. */
    optics_gfx_surface_image_storage storage = {};
    if (!optics_gfx_image_storage_alloc(d, s->frames_in_flight, &storage)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY,
                        "offscreen image metadata allocation failed");
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    bool exportable = use_modifier;
    uint32_t stride = 0;
    optics_gfx_result result;

    /* Image create-info. The modifier path chains an external-memory + DRM-
     * modifier pair; the fallback path uses plain OPTIMAL tiling. */
    VkExternalMemoryImageCreateInfo ext_mem = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
    };
    VkImageDrmFormatModifierListCreateInfoEXT mod_list = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_LIST_CREATE_INFO_EXT,
        .pNext = use_modifier ? &ext_mem : nullptr,
        .drmFormatModifierCount = 1,
        .pDrmFormatModifiers = &chosen_modifier,
    };

    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = use_modifier ? &mod_list : nullptr,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = picked_format,
        .extent = {w, h, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = use_modifier ? VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT : VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };

    for (uint32_t i = 0; i < s->frames_in_flight; ++i) {
        if (use_modifier) {
            /* Exportable path: create image, then dedicated-allocate memory
             * bound to it so the VkDeviceMemory can be exported as a dma-buf. */
            VkResult vr = optics_gfx_vk_create_image(d->device, &ici, &storage.images[i]);
            if (vr != VK_SUCCESS) {
                result = optics_gfx_vk_result(vr);
                OPTICS_GFX_FAIL_VK(result, "exportable vkCreateImage", vr);
                goto fail;
            }

            VkExportMemoryAllocateInfo export_info = {
                .sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,
                .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
            };
            VkMemoryDedicatedAllocateInfo dedicated = {
                .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
                .pNext = &export_info,
                .image = storage.images[i],
            };
            VkMemoryRequirements2 mreq = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
            VkImageMemoryRequirementsInfo2 mri = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2,
                .image = storage.images[i],
            };
            vkGetImageMemoryRequirements2(d->device, &mri, &mreq);
            uint32_t mt = optics_gfx_vk_find_memory_type(d, mreq.memoryRequirements.memoryTypeBits,
                                                         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            if (mt == UINT32_MAX)
                mt = optics_gfx_vk_find_memory_type(d, mreq.memoryRequirements.memoryTypeBits, 0);
            if (mt == UINT32_MAX) {
                result = OPTICS_GFX_ERROR_UNSUPPORTED;
                OPTICS_GFX_FAIL(result, "no memory type for exportable image");
                goto fail;
            }
            VkMemoryAllocateInfo mai = {
                .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                .pNext = &dedicated,
                .allocationSize = mreq.memoryRequirements.size,
                .memoryTypeIndex = mt,
            };
            VkDeviceMemory mem = VK_NULL_HANDLE;
            vr = vkAllocateMemory(d->device, &mai, nullptr, &mem);
            if (vr != VK_SUCCESS) {
                result = optics_gfx_vk_result(vr);
                OPTICS_GFX_FAIL_VK(result, "exportable vkAllocateMemory", vr);
                goto fail;
            }
            vr = vkBindImageMemory(d->device, storage.images[i], mem, 0);
            if (vr != VK_SUCCESS) {
                vkFreeMemory(d->device, mem, nullptr);
                result = optics_gfx_vk_result(vr);
                OPTICS_GFX_FAIL_VK(result, "exportable vkBindImageMemory", vr);
                goto fail;
            }
            storage.allocs[i].memory = mem;
            storage.allocs[i].offset = 0;
            storage.allocs[i].size = mreq.memoryRequirements.size;
            storage.allocs[i].mapped = nullptr;
            storage.allocs[i].block = nullptr;
            /* The export bypasses the slab; count it like an import. */
            optics_gfx_vk_allocator_note_external(d, mreq.memoryRequirements.size);

            /* Record the stride from memory-plane 0. For DRM-modifier images
             * the aspect must be VK_IMAGE_ASPECT_MEMORY_PLANE_i_BIT_EXT, not
             * COLOR — the memory-plane layout is what the dma-buf consumer
             * sees. BGRA8 is single-plane, so plane 0 is the only one. */
            VkImageSubresource plane0 = {
                .aspectMask = VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT,
            };
            VkSubresourceLayout layout;
            vkGetImageSubresourceLayout(d->device, storage.images[i], &plane0, &layout);
            if (layout.offset != 0 || layout.rowPitch > UINT32_MAX ||
                (stride != 0 && stride != layout.rowPitch)) {
                /* The v1 public API can describe only one plane at offset 0
                 * with one common 32-bit stride. Keep the image usable but do
                 * not advertise an export contract it cannot express. */
                exportable = false;
            } else {
                stride = (uint32_t)layout.rowPitch;
            }
        } else {
            /* Non-exportable path: slab-allocated OPTIMAL-tiling image. */
            result = optics_gfx_vk_alloc_image(d, &ici, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                               &storage.images[i], &storage.allocs[i]);
            if (result != OPTICS_GFX_OK)
                goto fail;
        }

        VkImageViewCreateInfo ivci = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = storage.images[i],
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = picked_format,
            .subresourceRange =
                {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .levelCount = 1,
                    .layerCount = 1,
                },
        };
        VkResult vr = optics_gfx_vk_create_image_view(d->device, &ivci, &storage.views[i]);
        if (vr != VK_SUCCESS) {
            result = optics_gfx_vk_result(vr);
            OPTICS_GFX_FAIL_VK(result, "offscreen vkCreateImageView failed", vr);
            goto fail;
        }
        result = optics_gfx_bindless_register_image(
            d, storage.views[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, &storage.bindless[i]);
        if (result != OPTICS_GFX_OK)
            goto fail;
        if (use_modifier && optics_gfx_dmabuf_sync_supported(d)) {
            VkExportSemaphoreCreateInfo export_info = {
                .sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
                .handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
            };
            VkSemaphoreCreateInfo semaphore_info = {
                .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
                .pNext = &export_info,
            };
            vr = optics_gfx_vk_create_semaphore(d, &semaphore_info, &storage.render_finished[i]);
            if (vr != VK_SUCCESS) {
                result = optics_gfx_vk_result(vr);
                OPTICS_GFX_FAIL_VK(result, "offscreen export semaphore creation failed", vr);
                goto fail;
            }
        }
        /* There is no pending signal until this image's first submission. */
        storage.sync_exported[i] = true;
    }

    /* Grow staging last and reuse a sufficiently large allocation. This
     * step preserves the previous snapshot on failure. */
    if (s->offscreen_require_readback) {
        result = optics_gfx_surface_reserve_readback(s, w, h, picked_format);
        if (result != OPTICS_GFX_OK)
            goto fail;
    }

    optics_gfx_surface_discard_frame(s);
    retire_offscreen_images(s);
    if (!s->offscreen_require_readback)
        optics_gfx_surface_release_readback(s);
    optics_gfx_surface_take_image_storage(s, &storage, s->frames_in_flight);
#ifdef OPTICS_GFX_HAVE_DMABUF
    for (uint32_t i = 0; i < s->image_count; ++i)
        s->image_memory_fd[i] = -1;
#endif
    s->current_frame = 0;
    s->last_submitted_slot = UINT32_MAX;
    s->last_readback_slot = UINT32_MAX;
    s->last_readback_completed = false;
    s->last_readback_region = (optics_gfx_readback_region){};
    s->extent = (VkExtent2D){w, h};
    s->offscreen_exportable = exportable;
    s->offscreen_modifier = chosen_modifier;
    s->offscreen_stride = stride;
    s->format = picked_format;
    {
        surface_space_mapping map;
        s->color_space = optics_gfx_surface_map_color_space(picked_space, &map)
                             ? map.vk
                             : VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    }
    s->output_color_space = picked_space;
    s->content_space = s->has_output_override ? s->output_override : picked_space;
    s->hdr_actual = s->content_space.transfer == OPTICS_GFX_TRANSFER_PQ ||
                    s->content_space.transfer == OPTICS_GFX_TRANSFER_HLG ||
                    s->content_space.transfer == OPTICS_GFX_TRANSFER_LINEAR;
    optics_gfx_surface_invalidate_damage(s);
    return OPTICS_GFX_OK;

fail:
    destroy_offscreen_storage(d, &storage);
    return result;
}
