#ifndef OPTICS_GFX_VULKAN_SELECTION_H
#define OPTICS_GFX_VULKAN_SELECTION_H

#include "device.h"

typedef struct optics_gfx_vk_request {
    const optics_gfx_device_desc *desc;
    const optics_gfx_device_drm_node_desc *drm_node;
    const optics_gfx_device_features_desc *features;
} optics_gfx_vk_request;

typedef enum optics_gfx_vk_priority_request : uint8_t {
    OPTICS_GFX_VK_PRIORITY_DEFAULT,
    OPTICS_GFX_VK_PRIORITY_OPTIONAL,
    OPTICS_GFX_VK_PRIORITY_REQUIRED,
} optics_gfx_vk_priority_request;

/* Leave room for WSI (3), memory budget (1), priority (1) and DMA-BUF (5)
 * even when the caller uses the entire existing extension allowance. */
#define OPTICS_GFX_VK_CALLER_EXTENSIONS 32u
#define OPTICS_GFX_VK_INTERNAL_EXTENSIONS 10u

/* Borrowed extension names come from the request or string literals. The
 * feature chain is linked in place after selection and lives until vkCreateDevice. */
typedef struct optics_gfx_vk_device_plan {
    VkPhysicalDeviceFeatures2 core;
    VkPhysicalDeviceVulkan11Features v11;
    VkPhysicalDeviceVulkan12Features v12;
    VkPhysicalDeviceVulkan13Features v13;
    const char *extensions[OPTICS_GFX_VK_CALLER_EXTENSIONS + OPTICS_GFX_VK_INTERNAL_EXTENSIONS];
    uint32_t extension_count;
    optics_gfx_device_feature_flags enabled_features;
    /* A window completion fd needs only the semaphore extension. */
    bool external_semaphore_fd;
    optics_gfx_vk_priority_request priority;
} optics_gfx_vk_device_plan;

[[nodiscard]] optics_gfx_result optics_gfx_vk_select_device(optics_gfx_device *d,
                                                            const optics_gfx_vk_request *request,
                                                            optics_gfx_vk_device_plan *plan);

#endif
