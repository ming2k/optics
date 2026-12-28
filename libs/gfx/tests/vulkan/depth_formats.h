#ifndef OPTICS_GFX_TEST_DEPTH_FORMATS_H
#define OPTICS_GFX_TEST_DEPTH_FORMATS_H

#include <optics/gfx/vulkan.h>

/* Independent driver oracle for the formats gfx can represent. */
static const struct {
    optics_gfx_format gfx;
    VkFormat vk;
} depth_formats[] = {
    {OPTICS_GFX_FORMAT_D32_SFLOAT, VK_FORMAT_D32_SFLOAT},
    {OPTICS_GFX_FORMAT_D24_UNORM_S8, VK_FORMAT_D24_UNORM_S8_UINT},
    {OPTICS_GFX_FORMAT_D32_SFLOAT_S8, VK_FORMAT_D32_SFLOAT_S8_UINT},
};

#endif /* OPTICS_GFX_TEST_DEPTH_FORMATS_H */
