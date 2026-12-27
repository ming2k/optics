#ifndef OPTICS_GFX_VULKAN_BOOTSTRAP_H
#define OPTICS_GFX_VULKAN_BOOTSTRAP_H

#include <optics/gfx/core.h>

#define OPTICS_GFX_DEVICE_FEATURE_KNOWN_MASK                                                       \
    (OPTICS_GFX_DEVICE_FEATURE_DMABUF | OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE |               \
     OPTICS_GFX_DEVICE_FEATURE_HIGH_PRIORITY_QUEUE)

/* Handles are published directly to d. The caller owns teardown on failure. */
[[nodiscard]] optics_gfx_result
optics_gfx_vk_bootstrap(optics_gfx_device *d, const optics_gfx_device_desc *desc,
                        const optics_gfx_device_drm_node_desc *drm_node,
                        const optics_gfx_device_features_desc *features);

#endif /* OPTICS_GFX_VULKAN_BOOTSTRAP_H */
