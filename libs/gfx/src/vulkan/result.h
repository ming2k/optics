#ifndef OPTICS_GFX_VULKAN_RESULT_H
#define OPTICS_GFX_VULKAN_RESULT_H

#include <optics/gfx/core.h>
#include <vulkan/vulkan.h>

/* Translate errors common to resource creation and queue operations.
 * Callers handle operation-specific status codes before falling back here. */
[[nodiscard]] static inline optics_gfx_result optics_gfx_vk_result(VkResult vr) {
    if (vr == VK_SUCCESS)
        return OPTICS_GFX_OK;
    if (vr == VK_TIMEOUT)
        return OPTICS_GFX_ERROR_TIMEOUT;
    if (vr == VK_ERROR_DEVICE_LOST)
        return OPTICS_GFX_ERROR_DEVICE_LOST;
    if (vr == VK_ERROR_OUT_OF_HOST_MEMORY || vr == VK_ERROR_OUT_OF_DEVICE_MEMORY)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    return OPTICS_GFX_ERROR_BACKEND_FAILURE;
}

#endif /* OPTICS_GFX_VULKAN_RESULT_H */
