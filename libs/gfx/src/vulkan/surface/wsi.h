#ifndef OPTICS_GFX_VULKAN_WSI_H
#define OPTICS_GFX_VULKAN_WSI_H

#include <optics/gfx/core.h>
#include <stdlib.h>
#include <vulkan/vulkan.h>

/* SUBOPTIMAL is a successful acquisition or presentation. Consume the image
 * and its semaphore before deciding whether a new swapchain is useful. */
static inline optics_gfx_result wsi_result(VkResult result) {
    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR)
        return OPTICS_GFX_OK;
    if (result == VK_ERROR_OUT_OF_DATE_KHR)
        return OPTICS_GFX_ERROR_SURFACE_LOST;
    if (result == VK_ERROR_SURFACE_LOST_KHR)
        return OPTICS_GFX_ERROR_NATIVE_SURFACE_LOST;
    if (result == VK_ERROR_DEVICE_LOST)
        return OPTICS_GFX_ERROR_DEVICE_LOST;
    if (result == VK_ERROR_OUT_OF_HOST_MEMORY || result == VK_ERROR_OUT_OF_DEVICE_MEMORY)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    return OPTICS_GFX_ERROR_BACKEND_FAILURE;
}

static inline optics_gfx_surface_rotation wsi_rotation(VkSurfaceTransformFlagBitsKHR transform) {
    if (transform == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR)
        return OPTICS_GFX_SURFACE_ROTATION_90;
    if (transform == VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR)
        return OPTICS_GFX_SURFACE_ROTATION_180;
    if (transform == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR)
        return OPTICS_GFX_SURFACE_ROTATION_270;
    return OPTICS_GFX_SURFACE_ROTATION_0;
}

/* Android reports the oriented window size. The pre-rotated buffer uses
 * the display's natural axes. A variable extent is already caller-selected. */
static inline VkExtent2D wsi_extent(const VkSurfaceCapabilitiesKHR *caps, VkExtent2D requested) {
    VkExtent2D extent = caps->currentExtent;
    if (extent.width != UINT32_MAX) {
        if (caps->currentTransform == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR ||
            caps->currentTransform == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR)
            return (VkExtent2D){extent.height, extent.width};
        return extent;
    }
    extent = requested;
    if (extent.width < caps->minImageExtent.width)
        extent.width = caps->minImageExtent.width;
    if (extent.height < caps->minImageExtent.height)
        extent.height = caps->minImageExtent.height;
    if (extent.width > caps->maxImageExtent.width)
        extent.width = caps->maxImageExtent.width;
    if (extent.height > caps->maxImageExtent.height)
        extent.height = caps->maxImageExtent.height;
    return extent;
}

static inline bool wsi_geometry_changed(const VkSurfaceCapabilitiesKHR *caps,
                                        VkSurfaceTransformFlagBitsKHR transform,
                                        VkExtent2D extent) {
    const VkExtent2D next = wsi_extent(caps, extent);
    return caps->currentTransform != transform || next.width != extent.width ||
           next.height != extent.height;
}

/* A surface can change between the count query and the data query. Never
 * commit a partial list, and bound retries if the compositor keeps changing. */
typedef struct wsi_formats {
    VkSurfaceFormatKHR *items;
    uint32_t count;
} wsi_formats;

[[nodiscard]] static inline optics_gfx_result
wsi_query_formats(PFN_vkGetPhysicalDeviceSurfaceFormatsKHR query, VkPhysicalDevice gpu,
                  VkSurfaceKHR surface, wsi_formats *out) {
    *out = (wsi_formats){};
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        uint32_t count = 0;
        VkResult vr = query(gpu, surface, &count, nullptr);
        if (vr != VK_SUCCESS)
            return wsi_result(vr);
        if (!count)
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        VkSurfaceFormatKHR *items = calloc(count, sizeof(*items));
        if (!items)
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        vr = query(gpu, surface, &count, items);
        if (vr == VK_SUCCESS && count) {
            *out = (wsi_formats){.items = items, .count = count};
            return OPTICS_GFX_OK;
        }
        free(items);
        if (vr != VK_INCOMPLETE)
            return vr == VK_SUCCESS ? OPTICS_GFX_ERROR_UNSUPPORTED : wsi_result(vr);
    }
    return OPTICS_GFX_ERROR_BACKEND_FAILURE;
}

/* A fallback must still have a public surface format and a matching readback
 * conversion. An unknown pixel size cannot safely use the RGBA8 copy path. */
static inline bool wsi_color_format(VkFormat format) {
    return format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB ||
           format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_R8G8B8A8_SRGB ||
           format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || format == VK_FORMAT_R16G16B16A16_SFLOAT;
}

/* Preserve driver order within each preference tier. A null preference list
 * accepts the first usable format across all color spaces. */
static inline const VkSurfaceFormatKHR *
wsi_find_format(const wsi_formats *formats, VkColorSpaceKHR space, const VkFormat preferred[3]) {
    const VkSurfaceFormatKHR *fallback = nullptr;
    for (uint32_t i = 0; i < formats->count; ++i) {
        const VkSurfaceFormatKHR *item = &formats->items[i];
        if (!wsi_color_format(item->format))
            continue;
        if (!preferred)
            return item;
        if (item->colorSpace != space)
            continue;
        for (unsigned f = 0; f < 3 && preferred[f] != VK_FORMAT_UNDEFINED; ++f)
            if (item->format == preferred[f])
                return item;
        if (!fallback)
            fallback = item;
    }
    return fallback;
}

static inline uint32_t wsi_image_count(const VkSurfaceCapabilitiesKHR *caps,
                                       uint32_t frames_in_flight) {
    uint32_t count =
        caps->minImageCount > frames_in_flight ? caps->minImageCount : frames_in_flight;
    if (count < UINT32_MAX)
        ++count;
    if (caps->maxImageCount && count > caps->maxImageCount)
        count = caps->maxImageCount;
    return count;
}

/* Preserve premultiplied transparency when possible, including rounded
 * Wayland popup corners. Android may advertise only INHERIT. */
static inline VkCompositeAlphaFlagBitsKHR wsi_composite_alpha(VkCompositeAlphaFlagsKHR supported) {
    if (supported & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR)
        return VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
    if (supported & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR)
        return VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    if (supported & VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR)
        return VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR;
    return VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
}

/* FIFO is mandatory. A non-vsync request may prefer a supported mode. */
static inline VkPresentModeKHR wsi_present_mode(const VkPresentModeKHR *modes, uint32_t count) {
    VkPresentModeKHR pick = VK_PRESENT_MODE_FIFO_KHR;
    for (uint32_t i = 0; i < count; ++i) {
        if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR)
            return modes[i];
        if (modes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR)
            pick = modes[i];
    }
    return pick;
}

/* The content image needs a copy destination. Direct rendering needs
 * sampling for the Canvas LOAD seed. Either path is sufficient. */
static inline VkImageUsageFlags wsi_usage(VkImageUsageFlags supported) {
    const VkImageUsageFlags paths = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (!(supported & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) || !(supported & paths))
        return 0;
    return supported &
           (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | paths | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
}

#endif /* OPTICS_GFX_VULKAN_WSI_H */
