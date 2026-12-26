#ifndef OPTICS_GFX_VULKAN_FRAME_RESOURCES_H
#define OPTICS_GFX_VULKAN_FRAME_RESOURCES_H

#include "frame.h"

void optics_gfx_foreign_images_clear(optics_gfx_surface *s, optics_gfx_per_frame *pf);
uint32_t optics_gfx_foreign_images_build_waits(optics_gfx_per_frame *pf, uint32_t offset);
[[nodiscard]] VkResult optics_gfx_foreign_images_record_acquire(optics_gfx_surface *s,
                                                                optics_gfx_per_frame *pf,
                                                                bool *out_recorded);
void optics_gfx_foreign_images_record_release(optics_gfx_surface *s, optics_gfx_per_frame *pf);
void optics_gfx_foreign_images_submit_succeeded(optics_gfx_per_frame *pf);

#endif /* OPTICS_GFX_VULKAN_FRAME_RESOURCES_H */
