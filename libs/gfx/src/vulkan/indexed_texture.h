#pragma once

#include "../core/indexed.h"
#include <vulkan/vulkan.h>

/* Every page has the same layout. One immutable set per texture means no
 * descriptor writes while recording draws or while the GPU uses a set. */
VkDescriptorSetLayout optics_gfx_vk_indexed_texture_layout(const optics_gfx_indexed_texture *t);
VkDescriptorSet optics_gfx_vk_indexed_texture_set(const optics_gfx_indexed_texture *t);
