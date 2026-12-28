/* Windowed presentation. Each swapchain generation owns its persistent
 * content image and presentation semaphores. */
#include "surface_images.h"
#include "wsi.h"

#include <stdlib.h>

/* ADR-0149 content image: created/destroyed with each swapchain generation. */
static void content_image_destroy(optics_gfx_surface *s);
static optics_gfx_result content_image_create(optics_gfx_surface *s, uint32_t w, uint32_t h,
                                              VkFormat format);

/* ------------------------------------------------------------------ */
/*  Swapchain format / present-mode selection                          */
/* ------------------------------------------------------------------ */

/* Best-effort inverse for reporting when negotiation falls off the end
 * of the preference list. Unrepresentable spaces report as sRGB. */
static optics_gfx_color_space color_space_from_vk(VkColorSpaceKHR vk) {
    switch (vk) {
    case VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT:
        return (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_SCRGB;
    case VK_COLOR_SPACE_DISPLAY_P3_NONLINEAR_EXT:
        return (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_DISPLAY_P3;
    case VK_COLOR_SPACE_DISPLAY_P3_LINEAR_EXT:
        return (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_DISPLAY_P3_LINEAR;
    case VK_COLOR_SPACE_ADOBERGB_NONLINEAR_EXT:
        return (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_ADOBE_RGB;
    case VK_COLOR_SPACE_ADOBERGB_LINEAR_EXT:
        return (optics_gfx_color_space){
            OPTICS_GFX_PRIMARIES_ADOBE_RGB, OPTICS_GFX_TRANSFER_LINEAR, 0.0f, {}};
    case VK_COLOR_SPACE_HDR10_ST2084_EXT:
        return (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_BT2020_PQ;
    case VK_COLOR_SPACE_HDR10_HLG_EXT:
        return (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_BT2020_HLG;
    case VK_COLOR_SPACE_BT2020_LINEAR_EXT:
        return (optics_gfx_color_space){
            OPTICS_GFX_PRIMARIES_BT2020, OPTICS_GFX_TRANSFER_LINEAR, 0.0f, {}};
    default: /* SRGB_NONLINEAR, BT709_NONLINEAR, PASS_THROUGH, ... */
        return (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_SRGB;
    }
}

static optics_gfx_result negotiate_format(VkPhysicalDevice pd, VkSurfaceKHR srf,
                                          const optics_gfx_color_space *spaces,
                                          uint32_t space_count, VkSurfaceFormatKHR *out,
                                          optics_gfx_color_space *out_actual) {
    wsi_formats formats;
    const optics_gfx_result r =
        wsi_query_formats(vkGetPhysicalDeviceSurfaceFormatsKHR, pd, srf, &formats);
    if (r != OPTICS_GFX_OK)
        return r;

    for (uint32_t si = 0; si < space_count; ++si) {
        surface_space_mapping map;
        if (!optics_gfx_surface_map_color_space(spaces[si], &map))
            continue;
        const VkSurfaceFormatKHR *match = wsi_find_format(&formats, map.vk, map.preferred);
        if (match) {
            *out = *match;
            *out_actual = spaces[si];
            free(formats.items);
            return OPTICS_GFX_OK;
        }
    }
    const VkSurfaceFormatKHR *fallback =
        wsi_find_format(&formats, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, nullptr);
    if (!fallback) {
        free(formats.items);
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    *out = *fallback;
    *out_actual = color_space_from_vk(fallback->colorSpace);
    free(formats.items);
    return OPTICS_GFX_OK;
}

static optics_gfx_present_mode present_mode_public(VkPresentModeKHR m) {
    switch (m) {
    case VK_PRESENT_MODE_FIFO_KHR:
        return OPTICS_GFX_PRESENT_MODE_FIFO;
    case VK_PRESENT_MODE_MAILBOX_KHR:
        return OPTICS_GFX_PRESENT_MODE_MAILBOX;
    case VK_PRESENT_MODE_IMMEDIATE_KHR:
        return OPTICS_GFX_PRESENT_MODE_IMMEDIATE;
    default:
        return OPTICS_GFX_PRESENT_MODE_NONE;
    }
}

static optics_gfx_result pick_present_mode(VkPhysicalDevice pd, VkSurfaceKHR srf, bool vsync,
                                           VkPresentModeKHR *out) {
    *out = VK_PRESENT_MODE_FIFO_KHR; /* guaranteed to be supported */
    if (vsync)
        return OPTICS_GFX_OK;

    uint32_t count = 0;
    VkResult vr = vkGetPhysicalDeviceSurfacePresentModesKHR(pd, srf, &count, nullptr);
    if (vr != VK_SUCCESS || !count)
        return wsi_result(vr);
    VkPresentModeKHR *modes = calloc(count, sizeof(*modes));
    if (!modes)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    vr = vkGetPhysicalDeviceSurfacePresentModesKHR(pd, srf, &count, modes);
    if (vr == VK_SUCCESS)
        *out = wsi_present_mode(modes, count);
    free(modes);
    return vr == VK_INCOMPLETE ? OPTICS_GFX_OK : wsi_result(vr);
}

/* ------------------------------------------------------------------ */
/*  Swapchain create / destroy                                        */
/* ------------------------------------------------------------------ */

optics_gfx_result optics_gfx_surface_create_swapchain(optics_gfx_surface *s, uint32_t want_w,
                                                      uint32_t want_h) {
    VkSurfaceCapabilitiesKHR caps;
    VkResult vr =
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR(s->device->physical_device, s->vk_surface, &caps);
    if (vr != VK_SUCCESS) {
        const optics_gfx_result r = wsi_result(vr);
        OPTICS_GFX_FAIL_VK(r, "GetPhysicalDeviceSurfaceCapabilities failed", vr);
        return r;
    }

    const VkExtent2D extent = wsi_extent(&caps, (VkExtent2D){want_w, want_h});
    uint32_t space_count;
    const optics_gfx_color_space *spaces = surface_color_spaces(s, &space_count);
    if (extent.width == 0 || extent.height == 0) {
        /* Minimised; defer swapchain creation until next resize. The
         * reported color space is the top preference — negotiation
         * resumes with the real swapchain. */
        if (s->swapchain)
            optics_gfx_surface_destroy_swapchain(s);
        s->output_color_space = spaces[0];
        s->content_space = s->has_output_override ? s->output_override : spaces[0];
        s->extent = (VkExtent2D){};
#ifdef __ANDROID__
        /* The Android host waits for a drawable window before creating a
         * canvas. A zero-sized surface cannot supply its pipeline format. */
        return OPTICS_GFX_ERROR_TIMEOUT;
#else
        return OPTICS_GFX_OK;
#endif
    }

    optics_gfx_color_space actual_space = {};
    VkSurfaceFormatKHR fmt = {};
    optics_gfx_result r = negotiate_format(s->device->physical_device, s->vk_surface, spaces,
                                           space_count, &fmt, &actual_space);
    if (r != OPTICS_GFX_OK) {
        OPTICS_GFX_FAIL(r, "surface format negotiation failed");
        return r;
    }
    VkPresentModeKHR pmode;
    r = pick_present_mode(s->device->physical_device, s->vk_surface, s->vsync, &pmode);
    if (r != OPTICS_GFX_OK) {
        OPTICS_GFX_FAIL(r, "surface present mode negotiation failed");
        return r;
    }

    const VkImageUsageFlags usage = wsi_usage(caps.supportedUsageFlags);
    if (!usage) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "swapchain requires color attachment and either copying or sampling");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }

    VkSwapchainCreateInfoKHR sci = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = s->vk_surface,
        .minImageCount = wsi_image_count(&caps, s->frames_in_flight),
        .imageFormat = fmt.format,
        .imageColorSpace = fmt.colorSpace,
        .imageExtent = extent,
        .imageArrayLayers = 1,
        .imageUsage = usage,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = caps.currentTransform,
        .compositeAlpha = wsi_composite_alpha(caps.supportedCompositeAlpha),
        .presentMode = pmode,
        .clipped = VK_TRUE,
        .oldSwapchain = s->swapchain, /* may be VK_NULL_HANDLE on first create */
    };

    VkSwapchainKHR new_swapchain = VK_NULL_HANDLE;
    vr = optics_gfx_vk_create_swapchain(s->device, &sci, &new_swapchain);
    /* Vulkan retires oldSwapchain on the creation call, even on failure.
     * The queue is idle, so release the old ring now. A failed resize must
     * never pass a retired handle into the next creation attempt. */
    if (s->swapchain)
        optics_gfx_surface_destroy_swapchain(s);
    if (vr != VK_SUCCESS) {
        r = wsi_result(vr);
        OPTICS_GFX_FAIL_VK(r, "vkCreateSwapchainKHR failed", vr);
        return r;
    }

    optics_gfx_surface_image_storage storage = {};
    uint32_t new_count = 0;
    for (uint32_t attempt = 0; attempt < 3; ++attempt) {
        vr = vkGetSwapchainImagesKHR(s->device->device, new_swapchain, &new_count, nullptr);
        if (vr != VK_SUCCESS || !new_count)
            break;
        if (!optics_gfx_image_storage_alloc(s->device, new_count, &storage)) {
            optics_gfx_vk_swapchain_object_destroyed(s->device, new_swapchain);
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY,
                            "swapchain image metadata allocation failed");
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        }
        vr = vkGetSwapchainImagesKHR(s->device->device, new_swapchain, &new_count, storage.images);
        if (vr != VK_INCOMPLETE)
            break;
        optics_gfx_image_storage_free(s->device, &storage);
    }
    if (vr != VK_SUCCESS || !new_count) {
        optics_gfx_image_storage_free(s->device, &storage);
        optics_gfx_vk_swapchain_object_destroyed(s->device, new_swapchain);
        r = vr == VK_SUCCESS ? OPTICS_GFX_ERROR_BACKEND_FAILURE : wsi_result(vr);
        OPTICS_GFX_FAIL_VK(r, "vkGetSwapchainImagesKHR failed or returned no images", vr);
        return r;
    }

    VkSemaphoreCreateInfo sem_ci = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (uint32_t i = 0; i < new_count; ++i) {
        VkImageViewCreateInfo ivci = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = storage.images[i],
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = fmt.format,
            .subresourceRange =
                {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .baseMipLevel = 0,
                    .levelCount = 1,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
        };
        vr = vkCreateImageView(s->device->device, &ivci, nullptr, &storage.views[i]);
        if (vr != VK_SUCCESS) {
            storage.views[i] = VK_NULL_HANDLE;
            r = wsi_result(vr);
            OPTICS_GFX_FAIL_VK(r, "vkCreateImageView failed", vr);
            goto new_swapchain_fail;
        }
        vr = optics_gfx_vk_create_semaphore(s->device, &sem_ci, &storage.render_finished[i]);
        if (vr != VK_SUCCESS) {
            r = wsi_result(vr);
            OPTICS_GFX_FAIL_VK(r, "vkCreateSemaphore (render_finished) failed", vr);
            goto new_swapchain_fail;
        }
    }

    /* Commit only after every image-side resource for the new swapchain exists. */
    s->swapchain = new_swapchain;
    s->present_mode = present_mode_public(pmode);
    s->pre_transform = caps.currentTransform;
    s->format = fmt.format;
    s->color_space = fmt.colorSpace;
    s->output_color_space = actual_space;
    s->content_space = s->has_output_override ? s->output_override : actual_space;
    s->extent = extent;
    /* "HDR" per optics_gfx_surface_info.hdr: PQ, HLG, or extended-linear.
     * Wide-gamut SDR spaces (Display P3, Adobe RGB) are not HDR. */
    s->hdr_actual = (fmt.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT ||
                     fmt.colorSpace == VK_COLOR_SPACE_HDR10_HLG_EXT ||
                     fmt.colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT);
    optics_gfx_surface_take_image_storage(s, &storage, new_count);
    for (uint32_t i = 0; i < new_count; ++i) {
        s->image_layouts[i] = VK_IMAGE_LAYOUT_UNDEFINED;
        s->image_foreign_owned[i] = false;
        s->image_export_leases[i] = 0;
        /* A new ring has no pixels synchronised with the content image,
         * including after a rotation at unchanged extent (ADR-0149). */
        s->image_epoch[i] = OPTICS_GFX_CONTENT_EPOCH_NONE;
    }

    /* ADR-0149: (re)create the content image at the new extent. Its previous
     * contents are not preserved across a resize — the extent changed, so every
     * pixel moved — which is why the epoch history is reset with it. */
    if (usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) {
        r = content_image_create(s, extent.width, extent.height, fmt.format);
        if (r == OPTICS_GFX_ERROR_DEVICE_LOST ||
            (r != OPTICS_GFX_OK && !(usage & VK_IMAGE_USAGE_SAMPLED_BIT))) {
            optics_gfx_surface_destroy_swapchain(s);
            return r;
        }
    }
    if (!s->content.image) {
        /* Only the direct path samples individual swapchain images. */
        for (uint32_t i = 0; i < new_count; ++i) {
            r = optics_gfx_bindless_register_image(s->device, s->image_views[i],
                                                   VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                                   &s->image_bindless[i]);
            if (r != OPTICS_GFX_OK) {
                optics_gfx_surface_destroy_swapchain(s);
                return r;
            }
        }
    }
    s->readback_supported = s->content.image || (usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    optics_gfx_damage_history_reset(&s->damage_history);
    s->presented_epoch = OPTICS_GFX_DAMAGE_EPOCH_NONE;

    /* HDR10 static metadata rides the swapchain; reapply on every
     * (re)creation (ADR-0069). */
    if (s->hdr_metadata_present && s->device->pfn_set_hdr_metadata && s->hdr_actual)
        s->device->pfn_set_hdr_metadata(s->device->device, 1, &s->swapchain, &s->hdr_metadata);

    return OPTICS_GFX_OK;

new_swapchain_fail:
    for (uint32_t i = 0; i < new_count; ++i) {
        if (storage.render_finished[i])
            optics_gfx_vk_semaphore_object_destroyed(s->device, storage.render_finished[i]);
        if (storage.views[i])
            vkDestroyImageView(s->device->device, storage.views[i], nullptr);
    }
    optics_gfx_image_storage_free(s->device, &storage);
    optics_gfx_vk_swapchain_object_destroyed(s->device, new_swapchain);
    return r;
}

/* ------------------------------------------------------------------ */
/*  Persistent content image (ADR-0149)                               */
/* ------------------------------------------------------------------ */

static void content_image_destroy(optics_gfx_surface *s) {
    optics_gfx_device *d = s->device;
    if (s->content.bindless != OPTICS_GFX_BINDLESS_INVALID)
        optics_gfx_bindless_release(d, s->content.bindless);
    if (s->content.view)
        vkDestroyImageView(d->device, s->content.view, nullptr);
    if (s->content.image)
        vkDestroyImage(d->device, s->content.image, nullptr);
    if (s->content.alloc.memory)
        optics_gfx_vk_deallocate(d, &s->content.alloc);
    s->content = (typeof(s->content)){.bindless = OPTICS_GFX_BINDLESS_INVALID};
    s->content.layout = VK_IMAGE_LAYOUT_UNDEFINED;
}

/* Create the authoritative frame buffer a windowed surface renders into.
 *
 * Usage is exactly what the pipeline asks of it: written by the output
 * transform (COLOR_ATTACHMENT), read by the LOAD seed (SAMPLED), and read by
 * the present-time copy into a swapchain image (TRANSFER_SRC). No TRANSFER_DST:
 * nothing else writes it.
 *
 * On failure the caller can fall back to direct rendering if the acquired
 * images can also be sampled. */
static optics_gfx_result content_image_create(optics_gfx_surface *s, uint32_t w, uint32_t h,
                                              VkFormat format) {
    content_image_destroy(s);
    if (s->offscreen || w == 0 || h == 0 || format == VK_FORMAT_UNDEFINED)
        return OPTICS_GFX_OK;

    optics_gfx_device *d = s->device;
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = format,
        .extent = {w, h, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    optics_gfx_result r = optics_gfx_vk_alloc_image(d, &ici, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                                    &s->content.image, &s->content.alloc);
    if (r != OPTICS_GFX_OK) {
        s->content.image = VK_NULL_HANDLE;
        return r;
    }
    VkImageViewCreateInfo ivci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = s->content.image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = format,
        .subresourceRange =
            {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .levelCount = 1,
                .layerCount = 1,
            },
    };
    VkResult vr = vkCreateImageView(d->device, &ivci, nullptr, &s->content.view);
    if (vr != VK_SUCCESS) {
        s->content.view = VK_NULL_HANDLE;
        r = wsi_result(vr);
        OPTICS_GFX_FAIL_VK(r, "content vkCreateImageView failed", vr);
        content_image_destroy(s);
        return r;
    }
    r = optics_gfx_bindless_register_image(
        d, s->content.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, &s->content.bindless);
    if (r != OPTICS_GFX_OK) {
        s->content.bindless = OPTICS_GFX_BINDLESS_INVALID;
        content_image_destroy(s);
        return r;
    }
    s->content.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    s->content.width = w;
    s->content.height = h;
    return OPTICS_GFX_OK;
}

void optics_gfx_surface_destroy_swapchain(optics_gfx_surface *s) {
    if (!s || !s->device || !s->device->device)
        return;
    optics_gfx_surface_release_readback(s);
    for (uint32_t i = 0; i < s->image_count; ++i) {
        if (s->image_bindless[i] != OPTICS_GFX_BINDLESS_INVALID)
            optics_gfx_bindless_release(s->device, s->image_bindless[i]);
        if (s->image_views[i])
            vkDestroyImageView(s->device->device, s->image_views[i], nullptr);
        if (s->render_finished[i])
            optics_gfx_vk_semaphore_object_destroyed(s->device, s->render_finished[i]);
        s->image_views[i] = VK_NULL_HANDLE;
        s->images[i] = VK_NULL_HANDLE;
        s->image_layouts[i] = VK_IMAGE_LAYOUT_UNDEFINED;
        s->image_foreign_owned[i] = false;
        s->image_export_leases[i] = 0;
        s->render_finished[i] = VK_NULL_HANDLE;
        s->image_bindless[i] = OPTICS_GFX_BINDLESS_INVALID;
    }
    optics_gfx_surface_free_image_storage(s);
    /* ADR-0149: the content image is scoped to one swapchain generation. It is
     * destroyed here — including from the create path's commit point — so a
     * resize cannot leave a stale-extent authority behind. */
    content_image_destroy(s);
    optics_gfx_damage_history_reset(&s->damage_history);
    s->presented_epoch = OPTICS_GFX_DAMAGE_EPOCH_NONE;
    if (s->swapchain) {
        optics_gfx_vk_swapchain_object_destroyed(s->device, s->swapchain);
        s->swapchain = VK_NULL_HANDLE;
    }
    s->extent = (VkExtent2D){};
    s->pre_transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    s->format = VK_FORMAT_UNDEFINED;
    s->present_mode = OPTICS_GFX_PRESENT_MODE_NONE;
    s->hdr_actual = false;
    s->readback_supported = false;
}
