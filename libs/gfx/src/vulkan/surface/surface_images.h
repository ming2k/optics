#ifndef OPTICS_GFX_VULKAN_SURFACE_IMAGES_H
#define OPTICS_GFX_VULKAN_SURFACE_IMAGES_H

#include "../frame.h"

/* An unpublished ring is owned by its creator. Taking it transfers every
 * array to the surface and empties the source. */
typedef struct optics_gfx_surface_image_storage {
    uint32_t capacity;
    VkImage *images;
    VkImageView *views;
    VkImageLayout *layouts;
    bool *foreign_owned;
    uint32_t *export_leases;
    /* Content epoch each presented image is synchronised with (ADR-0149). */
    uint64_t *epochs;
    bool *sync_exported;
    VkSemaphore *render_finished;
    optics_gfx_vk_alloc *allocs;
    /* Bindless sampled-image handles for the views (ADR-0069): the canvas
     * LOAD seed blit samples the previous contents of the very image it
     * will overwrite. OPTICS_GFX_BINDLESS_INVALID while unregistered. */
    uint32_t *bindless;
} optics_gfx_surface_image_storage;

[[nodiscard]] bool optics_gfx_image_storage_alloc(optics_gfx_device *d, uint32_t count,
                                                  optics_gfx_surface_image_storage *storage);
void optics_gfx_image_storage_free(optics_gfx_device *d, optics_gfx_surface_image_storage *storage);
void optics_gfx_surface_take_image_storage(optics_gfx_surface *s,
                                           optics_gfx_surface_image_storage *storage,
                                           uint32_t count);
[[nodiscard]] optics_gfx_surface_image_storage
optics_gfx_surface_detach_image_storage(optics_gfx_surface *s);
void optics_gfx_surface_free_image_storage(optics_gfx_surface *s);

static inline void optics_gfx_surface_discard_frame(optics_gfx_surface *s) {
    if (s->frame_slot.state == OPTICS_GFX_FRAME_STATE_RECORDING)
        optics_gfx_frame_leave_recording(&s->frame_slot, false);
    s->frame_active = false;
    s->frame_slot.state = OPTICS_GFX_FRAME_STATE_INVALID;
}

/* Windowed and offscreen negotiation use the same nonempty preference list. */
static inline const optics_gfx_color_space *surface_color_spaces(const optics_gfx_surface *s,
                                                                 uint32_t *count) {
    static const optics_gfx_color_space srgb = OPTICS_GFX_COLOR_SPACE_SRGB;
    if (s->requested_spaces) {
        *count = s->requested_space_count;
        return s->requested_spaces;
    }
    *count = 1;
    return &srgb;
}

/* ADR-0069: a requested optics_gfx_color_space is mapped to its Vulkan
 * (colorSpace, format) candidates; negotiation walks the caller's
 * preference list in order. Spaces with no VkColorSpaceKHR
 * representation (SDR BT.2020 gamma, custom primaries) are unmappable
 * and simply never match. */
typedef struct surface_space_mapping {
    VkColorSpaceKHR vk;
    VkFormat preferred[3]; /* tried first, VK_FORMAT_UNDEFINED-terminated;
                            * any usable format with `vk` is a fallback */
} surface_space_mapping;

[[nodiscard]] bool optics_gfx_surface_map_color_space(optics_gfx_color_space cs,
                                                      surface_space_mapping *out);

[[nodiscard]] optics_gfx_result optics_gfx_surface_create_offscreen(optics_gfx_surface *s,
                                                                    uint32_t w, uint32_t h);
void optics_gfx_surface_destroy_offscreen(optics_gfx_surface *s);

optics_gfx_result optics_gfx_surface_create_swapchain(optics_gfx_surface *s, uint32_t w,
                                                      uint32_t h);
void optics_gfx_surface_destroy_swapchain(optics_gfx_surface *s);
/* The old image ring is quiescent before its staging buffer is returned. */
void optics_gfx_surface_release_readback(optics_gfx_surface *s);
/* Also accepts a candidate extent and format before the ring is published. */
[[nodiscard]] optics_gfx_result optics_gfx_surface_reserve_readback(optics_gfx_surface *s,
                                                                    uint32_t width, uint32_t height,
                                                                    VkFormat format);

#endif /* OPTICS_GFX_VULKAN_SURFACE_IMAGES_H */
