/* Windowed presentation. Each swapchain generation owns its persistent
 * content image and presentation semaphores. */
#include "surface_images.h"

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

static VkSurfaceFormatKHR negotiate_format(VkPhysicalDevice pd, VkSurfaceKHR srf,
                                           const optics_gfx_color_space *spaces,
                                           uint32_t space_count,
                                           optics_gfx_color_space *out_actual) {
    VkSurfaceFormatKHR fallback = {VK_FORMAT_UNDEFINED, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    *out_actual = (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_SRGB;
    uint32_t count = 0;
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(pd, srf, &count, nullptr) != VK_SUCCESS)
        return fallback;
    if (count == 0)
        return fallback;
    VkSurfaceFormatKHR *fmts = calloc(count, sizeof(*fmts));
    if (!fmts)
        return fallback;
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(pd, srf, &count, fmts) != VK_SUCCESS) {
        free(fmts);
        return fallback;
    }

    for (uint32_t si = 0; si < space_count; ++si) {
        surface_space_mapping map;
        if (!optics_gfx_surface_map_color_space(spaces[si], &map))
            continue;
        /* Pass 0: a preferred format; pass 1: any format with the
         * color space (e.g. an RGBA16F scRGB swapchain). */
        for (int pass = 0; pass < 2; ++pass) {
            for (uint32_t i = 0; i < count; ++i) {
                if (fmts[i].colorSpace != map.vk)
                    continue;
                if (pass == 0) {
                    bool pref = false;
                    for (int f = 0; f < 3 && map.preferred[f] != VK_FORMAT_UNDEFINED; ++f)
                        pref |= fmts[i].format == map.preferred[f];
                    if (!pref)
                        continue;
                }
                VkSurfaceFormatKHR r = fmts[i];
                *out_actual = spaces[si];
                free(fmts);
                return r;
            }
        }
    }
    /* Nothing matched: take whatever the compositor offered first. */
    VkSurfaceFormatKHR r = fmts[0];
    *out_actual = color_space_from_vk(fmts[0].colorSpace);
    free(fmts);
    return r;
}

/* The effective preference list: the caller's extension when present,
 * else the legacy hdr_preferred mapping whose observable pick order
 * (HDR10 A2B10, then scRGB, then BGRA8 sRGB) is preserved exactly. */
static void surface_color_preference(const optics_gfx_surface *s,
                                     const optics_gfx_color_space **out_spaces,
                                     uint32_t *out_count) {
    static const optics_gfx_color_space legacy_hdr[] = {
        OPTICS_GFX_COLOR_SPACE_BT2020_PQ,
        OPTICS_GFX_COLOR_SPACE_SCRGB,
        OPTICS_GFX_COLOR_SPACE_SRGB,
    };
    static const optics_gfx_color_space legacy_sdr[] = {
        OPTICS_GFX_COLOR_SPACE_SRGB,
    };
    if (s->requested_space_count > 0) {
        *out_spaces = s->requested_spaces;
        *out_count = s->requested_space_count;
        return;
    }
    *out_spaces = s->hdr_preferred ? legacy_hdr : legacy_sdr;
    *out_count = s->hdr_preferred ? 3u : 1u;
}

/* Pick the composite-alpha mode the swapchain will be presented with.
 *
 * For surfaces that want true per-pixel transparency (e.g. an IME popup
 * with rounded corners cleared to rgba(0,0,0,0)), OPAQUE forces the
 * compositor to treat the whole buffer as alpha=1 and the cleared
 * corners show up as solid black. Wayland's dmabuf / wl_shm contract is
 * premultiplied alpha, so PRE_MULTIPLIED is the right pick when the
 * compositor advertises it; INHERIT (defer to the wl_surface, which the
 * caller leaves without an opaque region) is the next best. OPAQUE is
 * only a last resort — it reproduces the "black corners" regression. */
static VkCompositeAlphaFlagBitsKHR pick_composite_alpha(VkCompositeAlphaFlagsKHR supported) {
    if (supported & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR)
        return VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
    if (supported & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR)
        return VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    if (supported & VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR)
        return VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR;
    return VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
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

static VkPresentModeKHR pick_present_mode(VkPhysicalDevice pd, VkSurfaceKHR srf, bool vsync) {
    if (vsync)
        return VK_PRESENT_MODE_FIFO_KHR; /* guaranteed to be supported */

    uint32_t count = 0;
    if (vkGetPhysicalDeviceSurfacePresentModesKHR(pd, srf, &count, nullptr) != VK_SUCCESS) {
        return VK_PRESENT_MODE_FIFO_KHR;
    }
    if (count == 0)
        return VK_PRESENT_MODE_FIFO_KHR;
    VkPresentModeKHR *modes = calloc(count, sizeof(*modes));
    if (!modes)
        return VK_PRESENT_MODE_FIFO_KHR;
    if (vkGetPhysicalDeviceSurfacePresentModesKHR(pd, srf, &count, modes) != VK_SUCCESS) {
        free(modes);
        return VK_PRESENT_MODE_FIFO_KHR;
    }

    VkPresentModeKHR pick = VK_PRESENT_MODE_FIFO_KHR;
    for (uint32_t i = 0; i < count; ++i) {
        if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR) {
            pick = modes[i];
            break;
        }
        if (modes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR)
            pick = modes[i]; /* keep, but prefer mailbox */
    }
    free(modes);
    return pick;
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
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                           "GetPhysicalDeviceSurfaceCapabilities failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }

    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_C(0xffffffff)) {
        extent.width = want_w;
        extent.height = want_h;
        if (extent.width < caps.minImageExtent.width)
            extent.width = caps.minImageExtent.width;
        if (extent.height < caps.minImageExtent.height)
            extent.height = caps.minImageExtent.height;
        if (extent.width > caps.maxImageExtent.width)
            extent.width = caps.maxImageExtent.width;
        if (extent.height > caps.maxImageExtent.height)
            extent.height = caps.maxImageExtent.height;
    }
    if (extent.width == 0 || extent.height == 0) {
        /* Minimised; defer swapchain creation until next resize. The
         * reported color space is the top preference — negotiation
         * resumes with the real swapchain. */
        const optics_gfx_color_space *spaces;
        uint32_t space_count;
        surface_color_preference(s, &spaces, &space_count);
        s->output_color_space = spaces[0];
        s->content_space = s->has_output_override ? s->output_override : spaces[0];
        s->extent = (VkExtent2D){0, 0};
        return OPTICS_GFX_OK;
    }

    const optics_gfx_color_space *spaces;
    uint32_t space_count;
    surface_color_preference(s, &spaces, &space_count);
    optics_gfx_color_space actual_space;
    VkSurfaceFormatKHR fmt = negotiate_format(s->device->physical_device, s->vk_surface, spaces,
                                              space_count, &actual_space);
    VkPresentModeKHR pmode = pick_present_mode(s->device->physical_device, s->vk_surface, s->vsync);

    uint32_t image_count = caps.minImageCount;
    if (image_count < UINT32_MAX)
        image_count++;
    if (image_count <= s->frames_in_flight)
        image_count = s->frames_in_flight + 1u;
    if (caps.maxImageCount > 0 && image_count > caps.maxImageCount)
        image_count = caps.maxImageCount;
    bool readback_supported = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
    /* ADR-0069: the canvas LOAD seed blit samples the previous swapchain
     * contents, so presentation must tolerate SAMPLED. Universal in
     * practice; refuse the surface rather than ship a silent fallback. */
    if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_SAMPLED_BIT)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "surface does not support sampling swapchain images");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }

    VkSwapchainCreateInfoKHR sci = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = s->vk_surface,
        .minImageCount = image_count,
        .imageFormat = fmt.format,
        .imageColorSpace = fmt.colorSpace,
        .imageExtent = extent,
        .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                      VK_IMAGE_USAGE_SAMPLED_BIT |
                      (readback_supported ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0),
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = caps.currentTransform,
        .compositeAlpha = pick_composite_alpha(caps.supportedCompositeAlpha),
        .presentMode = pmode,
        .clipped = VK_TRUE,
        .oldSwapchain = s->swapchain, /* may be VK_NULL_HANDLE on first create */
    };

    VkSwapchainKHR new_swapchain = VK_NULL_HANDLE;
    vr = vkCreateSwapchainKHR(s->device->device, &sci, nullptr, &new_swapchain);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreateSwapchainKHR failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    /* A swapchain is recreated on every reconfigure, which is exactly where a
     * leaked old one hides (ADR-0130). */
    optics_gfx_vk_swapchain_object_created(s->device, new_swapchain);
    /* ADR-0187: report what the swapchain actually uses, not what was asked. */
    s->present_mode = present_mode_public(pmode);

    uint32_t got = 0;
    vr = vkGetSwapchainImagesKHR(s->device->device, new_swapchain, &got, nullptr);
    if (vr != VK_SUCCESS || got == 0) {
        optics_gfx_vk_swapchain_object_destroyed(s->device, new_swapchain);
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkGetSwapchainImagesKHR failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    optics_gfx_surface_image_storage storage = {};
    uint32_t new_count = 0;
    for (uint32_t attempt = 0; attempt < 3; ++attempt) {
        if (!optics_gfx_image_storage_alloc(s->device, got, &storage)) {
            optics_gfx_vk_swapchain_object_destroyed(s->device, new_swapchain);
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY,
                            "swapchain image metadata allocation failed");
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        }
        new_count = got;
        vr = vkGetSwapchainImagesKHR(s->device->device, new_swapchain, &new_count, storage.images);
        if (vr == VK_SUCCESS)
            break;
        optics_gfx_image_storage_free(s->device, &storage);
        if (vr != VK_INCOMPLETE ||
            vkGetSwapchainImagesKHR(s->device->device, new_swapchain, &got, nullptr) !=
                VK_SUCCESS ||
            got == 0) {
            optics_gfx_vk_swapchain_object_destroyed(s->device, new_swapchain);
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkGetSwapchainImagesKHR failed",
                               vr);
            return OPTICS_GFX_ERROR_BACKEND_FAILURE;
        }
    }
    if (vr != VK_SUCCESS || !storage.images) {
        optics_gfx_image_storage_free(s->device, &storage);
        optics_gfx_vk_swapchain_object_destroyed(s->device, new_swapchain);
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                           "swapchain image count did not stabilise", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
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
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreateImageView failed", vr);
            goto new_swapchain_fail;
        }
        vr = vkCreateSemaphore(s->device->device, &sem_ci, nullptr, &storage.render_finished[i]);
        if (vr == VK_SUCCESS)
            optics_gfx_vk_semaphore_object_created(s->device, storage.render_finished[i]);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                               "vkCreateSemaphore (render_finished) failed", vr);
            goto new_swapchain_fail;
        }
        if (optics_gfx_bindless_register_image(s->device, storage.views[i],
                                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                               &storage.bindless[i]) != OPTICS_GFX_OK) {
            goto new_swapchain_fail;
        }
    }

    /* Commit only after every image-side resource for the new swapchain exists. */
    optics_gfx_surface_destroy_swapchain(s);
    s->swapchain = new_swapchain;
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
    s->readback_supported = readback_supported;
    optics_gfx_surface_take_image_storage(s, &storage, new_count);
    for (uint32_t i = 0; i < new_count; ++i) {
        s->image_layouts[i] = VK_IMAGE_LAYOUT_UNDEFINED;
        s->image_foreign_owned[i] = false;
        s->image_export_leases[i] = 0;
        /* A recreated swapchain hands back images the presentation engine may
         * have recycled with arbitrary contents, so no image is synchronised
         * with the content image (ADR-0149). The content image itself survives
         * the swapchain: a resize changes the extent, which recreates it below,
         * but a format-only change would not. */
        s->image_epoch[i] = OPTICS_GFX_CONTENT_EPOCH_NONE;
    }

    /* ADR-0149: (re)create the content image at the new extent. Its previous
     * contents are not preserved across a resize — the extent changed, so every
     * pixel moved — which is why the epoch history is reset with it. */
    {
        optics_gfx_result cr = content_image_create(s, extent.width, extent.height, fmt.format);
        if (cr != OPTICS_GFX_OK) {
            /* Non-fatal: the surface renders full-extent into the acquired
             * image instead (see optics_gfx_surface_render_image). */
            s->content = (typeof(s->content)){.bindless = OPTICS_GFX_BINDLESS_INVALID};
            s->content.layout = VK_IMAGE_LAYOUT_UNDEFINED;
        }
        optics_gfx_damage_history_reset(&s->damage_history);
        s->presented_epoch = OPTICS_GFX_DAMAGE_EPOCH_NONE;
    }

    /* HDR10 static metadata rides the swapchain; reapply on every
     * (re)creation (ADR-0069). */
    if (s->hdr_metadata_present && s->device->pfn_set_hdr_metadata && s->hdr_actual)
        s->device->pfn_set_hdr_metadata(s->device->device, 1, &s->swapchain, &s->hdr_metadata);

    return OPTICS_GFX_OK;

new_swapchain_fail:
    for (uint32_t i = 0; i < new_count; ++i) {
        if (storage.bindless[i] != OPTICS_GFX_BINDLESS_INVALID)
            optics_gfx_bindless_release(s->device, storage.bindless[i]);
        if (storage.render_finished[i])
            optics_gfx_vk_semaphore_object_destroyed(s->device, storage.render_finished[i]);
        if (storage.views[i])
            vkDestroyImageView(s->device->device, storage.views[i], nullptr);
    }
    optics_gfx_image_storage_free(s->device, &storage);
    optics_gfx_vk_swapchain_object_destroyed(s->device, new_swapchain);
    return OPTICS_GFX_ERROR_BACKEND_FAILURE;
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
 * On failure the surface keeps working — `optics_gfx_surface_render_image` falls back
 * to the per-slot image, which makes each frame a full-extent render. That is
 * the pre-ADR-0149 behaviour, and it is correct, just not localised. */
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
    if (optics_gfx_vk_alloc_image(d, &ici, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &s->content.image,
                                  &s->content.alloc) != OPTICS_GFX_OK) {
        s->content.image = VK_NULL_HANDLE;
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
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
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "content vkCreateImageView failed",
                           vr);
        content_image_destroy(s);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    if (optics_gfx_bindless_register_image(d, s->content.view,
                                           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                           &s->content.bindless) != OPTICS_GFX_OK) {
        s->content.bindless = OPTICS_GFX_BINDLESS_INVALID;
        content_image_destroy(s);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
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
}
