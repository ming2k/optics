#pragma once

#include "device.h"

/* A single sampled projection owned by the indexed pipeline. The frame
 * retains the pipeline until all reads of this descriptor have completed. */
typedef struct optics_gfx_vk_projection {
    optics_gfx_target *target;
    VkDescriptorSetLayout layout;
    VkDescriptorPool pool;
    VkDescriptorSet set;
} optics_gfx_vk_projection;

optics_gfx_result optics_gfx_vk_projection_init(optics_gfx_device *d, uint32_t size,
                                                optics_gfx_vk_projection *projection);
void optics_gfx_vk_projection_destroy(optics_gfx_device *d, optics_gfx_vk_projection *projection);
void optics_gfx_vk_projection_begin(VkCommandBuffer cmd, const optics_gfx_vk_projection *projection,
                                    uint32_t size);
void optics_gfx_vk_projection_end(VkCommandBuffer cmd, const optics_gfx_vk_projection *projection);
