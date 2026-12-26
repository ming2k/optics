#ifndef OPTICS_GFX_CANVAS_DISPLAY_LIST_H
#define OPTICS_GFX_CANVAS_DISPLAY_LIST_H

#include "geometry.h"
#include <stdatomic.h>

/* Owned, relocatable command capture. Native payloads are private in-process
 * data, never a serialization format. Published lists contain no pointers into
 * recorder storage; views are reconstructed only for the duration of replay. */
typedef enum optics_gfx_cmd_kind : uint8_t {
    OPTICS_GFX_CMD_DRAW_GEOM = 1,
    OPTICS_GFX_CMD_DRAW_GLYPH_RUN,
    OPTICS_GFX_CMD_SAVE,
    OPTICS_GFX_CMD_RESTORE,
    OPTICS_GFX_CMD_CLIP_RECT,
    OPTICS_GFX_CMD_SAVE_LAYER,
    OPTICS_GFX_CMD_TRANSLATE,
    OPTICS_GFX_CMD_SCALE,
    OPTICS_GFX_CMD_ROTATE,
    OPTICS_GFX_CMD_TRANSFORM,
    OPTICS_GFX_CMD_CHILD,
    OPTICS_GFX_CMD_DRAW_RRECT_SHADOW = 12,
} optics_gfx_cmd_kind;

typedef struct optics_gfx_cmd_header {
    optics_gfx_cmd_kind kind;
    uint8_t pad[3];
    uint32_t size; /* Includes alignment padding. */
} optics_gfx_cmd_header;

typedef struct optics_gfx_cmd_draw_geom {
    optics_gfx_cmd_header header;
    optics_gfx_geometry geom;
    optics_gfx_brush brush;
    uint32_t path_seg_count;
    uint32_t image_slot;
    bool has_image_slot;
    uint8_t _pad[3];
    /* Logical resources the caller handed to the recorder, before the
     * immutable snapshots replace them. Serialization IDs key on these. */
    const void *image_key;
    const void *sampler_key;
    /* Trailing optics_gfx_path_segment[], addressed relative to this command. */
} optics_gfx_cmd_draw_geom;

typedef struct optics_gfx_cmd_glyph_run {
    optics_gfx_cmd_header header;
    optics_gfx_glyph_run_desc desc;
    uint32_t quad_count;
    size_t host_cov_bytes;
    const void *atlas_key;
    const void *sampler_key;
    /* Trailing optics_gfx_glyph_quad[], then coverage bytes. */
} optics_gfx_cmd_glyph_run;

typedef struct {
    optics_gfx_cmd_header header;
    optics_gfx_rect rect;
} optics_gfx_cmd_clip;
typedef struct {
    optics_gfx_cmd_header header;
    optics_gfx_rect bounds;
    float opacity;
    optics_gfx_corner_radii corner_radii;
    float corner_curvature;
} optics_gfx_cmd_save_layer;
typedef struct {
    optics_gfx_cmd_header header;
    optics_gfx_mat3x2 matrix;
} optics_gfx_cmd_transform;
typedef struct {
    optics_gfx_cmd_header header;
    float x, y;
} optics_gfx_cmd_vec2;
typedef struct {
    optics_gfx_cmd_header header;
    float value;
} optics_gfx_cmd_scalar;

typedef struct {
    optics_gfx_cmd_header header;
    optics_gfx_display_list *list;
} optics_gfx_cmd_child;

typedef struct {
    optics_gfx_cmd_header header;
    optics_gfx_rrect_shadow_opts opts;
} optics_gfx_cmd_rrect_shadow;

struct optics_gfx_display_list {
    atomic_uint refs;
    uint8_t *commands;
    size_t size;
    size_t retained_bytes;
    uint32_t count;
    uint32_t max_depth, tree_depth;
    uint64_t input_mask;
};

#endif /* OPTICS_GFX_CANVAS_DISPLAY_LIST_H */
