#ifndef OPTICS_GFX_VULKAN_FORMAT_H
#define OPTICS_GFX_VULKAN_FORMAT_H

#include <vulkan/vulkan.h>

/* Import-only formats have no single-plane Vulkan representation. */
static inline VkFormatProperties optics_gfx_vk_format_properties(VkPhysicalDevice gpu,
                                                                 VkFormat format) {
    VkFormatProperties props = {};
    if (format != VK_FORMAT_UNDEFINED)
        vkGetPhysicalDeviceFormatProperties(gpu, format, &props);
    return props;
}

static inline bool optics_gfx_vk_combined_depth_stencil(VkFormat format) {
    return format == VK_FORMAT_D16_UNORM_S8_UINT || format == VK_FORMAT_D24_UNORM_S8_UINT ||
           format == VK_FORMAT_D32_SFLOAT_S8_UINT;
}

/* Dynamic rendering must use the same layout as the target's barrier. */
static inline VkImageLayout optics_gfx_vk_depth_layout(VkFormat format) {
    return optics_gfx_vk_combined_depth_stencil(format)
               ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
               : VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
}

#endif /* OPTICS_GFX_VULKAN_FORMAT_H */
