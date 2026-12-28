#ifndef OPTICS_GFX_CANVAS_RENDERER_H
#define OPTICS_GFX_CANVAS_RENDERER_H

#include "../internal.h"
#include <optics/gfx/compute.h>
#include <optics/gfx/vulkan.h>

/* ADR-0069: the canvas always renders into this working-space
 * intermediate (linear light, scRGB scale); the output transform
 * pass converts to the destination's color space. */
#define OPTICS_GFX_CANVAS_LINEAR_FORMAT VK_FORMAT_R16G16B16A16_SFLOAT

/* Both the final blit and the LOAD seed use this transfer. An sRGB view
 * already encodes attachment writes and decodes sampled reads. Its shader
 * operates in linear light, where encoded 8-bit dither would be too large. */
static inline optics_gfx_output_push canvas_vk_output_encoding(VkFormat format,
                                                               optics_gfx_transfer_func transfer) {
    const bool srgb_view = format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_B8G8R8A8_SRGB ||
                           format == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
    const bool dither = !srgb_view && format != VK_FORMAT_R16G16B16A16_SFLOAT;
    return (optics_gfx_output_push){
        .transfer = srgb_view ? OPTICS_GFX_TRANSFER_LINEAR : transfer,
        .flags = dither ? 0u : OPTICS_GFX_OUTPUT_F_NO_DITHER,
        .dither_levels = !dither                                        ? 0.0f
                         : format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 ? 1023.0f
                                                                        : 255.0f,
    };
}

optics_gfx_result get_canvas_pipeline_id(optics_gfx_device *device, VkFormat color_format,
                                         canvas_pipe_id id, optics_gfx_blend_mode blend,
                                         VkPipelineLayout *out_layout, VkPipeline *out_pipeline);

/* Private Vulkan binning constants. Only the atomic destination needs a
 * device address. The dispatch record itself keeps the shared handle ABI. */
typedef struct canvas_tile_bin_push {
    uint64_t dispatch;
    VkDeviceAddress scratch;
} canvas_tile_bin_push;
static_assert(sizeof(canvas_tile_bin_push) == 16, "TilePush in canvas_tile_bin.comp.slang");

typedef enum canvas_tile_pipe_id : uint32_t {
    CANVAS_TILE_PIPE_BIN_COUNT = 0,
    CANVAS_TILE_PIPE_SCAN_OFFSETS = 1,
    CANVAS_TILE_PIPE_SCAN_BACKDROP = 2,
    CANVAS_TILE_PIPE_BIN_SCATTER = 3,
    CANVAS_TILE_PIPE_CLEAR = 4,
    CANVAS_TILE_PIPE_COUNT,
} canvas_tile_pipe_id;

optics_gfx_result
canvas_get_tile_compute_pipelines(optics_gfx_device *device,
                                  optics_gfx_compute_pipeline *out[CANVAS_TILE_PIPE_COUNT]);

#endif /* OPTICS_GFX_CANVAS_RENDERER_H */
