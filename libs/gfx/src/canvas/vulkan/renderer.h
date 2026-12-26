#ifndef OPTICS_GFX_CANVAS_RENDERER_H
#define OPTICS_GFX_CANVAS_RENDERER_H

#include "../internal.h"
#include <optics/gfx/compute.h>

/* ADR-0069: the canvas always renders into this working-space
 * intermediate (linear light, scRGB scale); the output transform
 * pass converts to the destination's color space. */
#define OPTICS_GFX_CANVAS_LINEAR_FORMAT VK_FORMAT_R16G16B16A16_SFLOAT

optics_gfx_result get_canvas_pipeline_id(optics_gfx_device *device, VkFormat color_format,
                                         canvas_pipe_id id, optics_gfx_blend_mode blend,
                                         VkPipelineLayout *out_layout, VkPipeline *out_pipeline);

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
