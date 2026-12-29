#include "backend.h"
#include "display_list.h"
#include <math.h>
#include <optics/gfx/canvas_helpers.h>
#include <stdlib.h>
#include <string.h>

struct optics_gfx_encoder {
    uint8_t *buffer;
    size_t capacity, used, budget;
    size_t retained_bytes, max_retained_bytes;
    optics_gfx_image **retained_images;
    uint32_t retained_image_count, retained_image_capacity;
    uint32_t count, depth, max_depth, tree_depth, command_budget;
    uint64_t input_mask;
    bool finished;
    optics_gfx_result error;
};

static bool encoder_track_image(optics_gfx_encoder *enc, optics_gfx_image *image) {
    if (!enc || !image)
        return true;
    for (uint32_t i = 0; i < enc->retained_image_count; ++i)
        if (enc->retained_images[i] == image)
            return true;
    size_t bytes = optics_gfx_image_size_bytes(image);
    if (bytes > SIZE_MAX - enc->retained_bytes ||
        (enc->max_retained_bytes && bytes > enc->max_retained_bytes - enc->retained_bytes)) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_OUT_OF_MEMORY);
        return false;
    }
    if (enc->retained_image_count == enc->retained_image_capacity) {
        uint32_t capacity = enc->retained_image_capacity ? enc->retained_image_capacity * 2u : 16u;
        if (capacity < enc->retained_image_capacity)
            capacity = UINT32_MAX;
        optics_gfx_image **images =
            realloc(enc->retained_images, (size_t)capacity * sizeof(*images));
        if (!images) {
            optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_OUT_OF_MEMORY);
            return false;
        }
        enc->retained_images = images;
        enc->retained_image_capacity = capacity;
    }
    enc->retained_images[enc->retained_image_count++] = image;
    enc->retained_bytes += bytes;
    return true;
}

void optics_gfx_encoder_fail(optics_gfx_encoder *enc, optics_gfx_result error) {
    if (enc && enc->error == OPTICS_GFX_OK)
        enc->error = error;
}

optics_gfx_result optics_gfx_encoder_status(const optics_gfx_encoder *enc) {
    if (!enc)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (enc->error != OPTICS_GFX_OK)
        return enc->error;
    return enc->finished ? OPTICS_GFX_ERROR_INVALID_STATE : OPTICS_GFX_OK;
}

static bool encoder_ready(optics_gfx_encoder *enc) {
    if (!enc)
        return false;
    if (enc->finished)
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_INVALID_STATE);
    return enc->error == OPTICS_GFX_OK;
}

static void *encoder_push(optics_gfx_encoder *enc, optics_gfx_cmd_kind kind, size_t bytes) {
    if (!encoder_ready(enc))
        return nullptr;
    if (bytes > UINT32_MAX - 7u || enc->count >= enc->command_budget) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_OUT_OF_RANGE);
        return nullptr;
    }
    bytes = (bytes + 7u) & ~(size_t)7u;
    if (bytes > enc->budget - enc->used) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_OUT_OF_MEMORY);
        return nullptr;
    }
    size_t required = enc->used + bytes;
    if (required > enc->capacity) {
        size_t cap = enc->capacity ? enc->capacity : 4096u;
        while (cap < required && cap <= enc->budget / 2u)
            cap *= 2u;
        if (cap < required || cap > enc->budget)
            cap = enc->budget;
        uint8_t *buffer = realloc(enc->buffer, cap);
        if (!buffer) {
            optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_OUT_OF_MEMORY);
            return nullptr;
        }
        enc->buffer = buffer;
        enc->capacity = cap;
    }
    if (!enc->buffer) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_OUT_OF_MEMORY);
        return nullptr;
    }
    optics_gfx_cmd_header *h = (void *)(enc->buffer + enc->used);
    memset(h, 0, bytes);
    h->kind = kind;
    h->size = (uint32_t)bytes;
    enc->used += bytes;
    enc->count++;
    return h;
}

static void commands_release(uint8_t *buffer, size_t size) {
    for (size_t off = 0; off < size;) {
        const optics_gfx_cmd_header *h = (const void *)(buffer + off);
        if (h->kind == OPTICS_GFX_CMD_CHILD) {
            const optics_gfx_cmd_child *cmd = (const void *)h;
            optics_gfx_display_list_release(cmd->list);
        } else if (h->kind == OPTICS_GFX_CMD_DRAW_GEOM) {
            const optics_gfx_cmd_draw_geom *cmd = (const void *)h;
            if (cmd->brush.kind == OPTICS_GFX_BRUSH_IMAGE_PATTERN && !cmd->has_image_slot) {
                optics_gfx_image_release(cmd->brush.image.image);
                optics_gfx_sampler_release(cmd->brush.image.sampler);
            }
        } else if (h->kind == OPTICS_GFX_CMD_DRAW_GLYPH_RUN) {
            const optics_gfx_cmd_glyph_run *cmd = (const void *)h;
            optics_gfx_image_release(cmd->desc.atlas);
            optics_gfx_sampler_release(cmd->desc.sampler);
        }
        off += h->size;
    }
    free(buffer);
}

optics_gfx_result optics_gfx_encoder_create(const optics_gfx_encoder_desc *desc,
                                            optics_gfx_encoder **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    optics_gfx_encoder *enc = calloc(1, sizeof(*enc));
    if (!enc)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    enc->budget = desc && desc->max_bytes ? desc->max_bytes : (64u << 20);
    enc->command_budget = desc && desc->max_commands ? desc->max_commands : (1u << 20);
    enc->max_retained_bytes = desc ? desc->max_retained_bytes : 0;
    *out = enc;
    return OPTICS_GFX_OK;
}

void optics_gfx_encoder_destroy(optics_gfx_encoder *enc) {
    if (!enc)
        return;
    commands_release(enc->buffer, enc->used);
    free(enc->retained_images);
    free(enc);
}

static void encoder_draw_geometry_impl(optics_gfx_encoder *enc, const optics_gfx_geometry *geom,
                                       const optics_gfx_brush *brush, bool has_image_slot,
                                       uint32_t image_slot) {
    if (!encoder_ready(enc))
        return;
    optics_gfx_brush b = brush ? *brush : optics_gfx_brush_solid(0xff000000u);
    if (!geom) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "optics_gfx_encoder_draw_geometry: geom is NULL");
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        return;
    }
    if (!canvas_valid_geometry(geom)) {
        switch (geom->kind) {
        case OPTICS_GFX_GEOM_RECT:
            OPTICS_GFX_FAILF(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                             "optics_gfx_encoder_draw_geometry: non-finite or negative rect [%.2f, "
                             "%.2f, %.2f, %.2f]",
                             (double)geom->rect.rect.x, (double)geom->rect.rect.y,
                             (double)geom->rect.rect.w, (double)geom->rect.rect.h);
            break;
        case OPTICS_GFX_GEOM_RRECT:
            OPTICS_GFX_FAILF(
                OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                "optics_gfx_encoder_draw_geometry: invalid rrect [%.2f, %.2f, %.2f, %.2f], "
                "radii=[%.2f, %.2f, %.2f, %.2f], c=%.2f",
                (double)geom->rrect.rect.x, (double)geom->rrect.rect.y, (double)geom->rrect.rect.w,
                (double)geom->rrect.rect.h, (double)geom->rrect.radii.tl,
                (double)geom->rrect.radii.tr, (double)geom->rrect.radii.br,
                (double)geom->rrect.radii.bl, (double)geom->rrect.curvature);
            break;
        case OPTICS_GFX_GEOM_CIRCLE:
            OPTICS_GFX_FAILF(
                OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                "optics_gfx_encoder_draw_geometry: invalid circle center=[%.2f, %.2f], r=%.2f",
                (double)geom->circle.cx, (double)geom->circle.cy, (double)geom->circle.radius);
            break;
        case OPTICS_GFX_GEOM_LINE:
            OPTICS_GFX_FAILF(
                OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                "optics_gfx_encoder_draw_geometry: non-finite line [%.2f, %.2f] -> [%.2f, %.2f]",
                (double)geom->line.x0, (double)geom->line.y0, (double)geom->line.x1,
                (double)geom->line.y1);
            break;
        default:
            OPTICS_GFX_FAILF(
                OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                "optics_gfx_encoder_draw_geometry: invalid geometry kind %d or stroke width %.2f",
                (int)geom->kind, (double)geom->stroke.width);
            break;
        }
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        return;
    }
    if (!(has_image_slot ? canvas_valid_brush_slot(&b) : canvas_valid_brush(&b))) {
        OPTICS_GFX_FAILF(
            OPTICS_GFX_ERROR_INVALID_ARGUMENT,
            "optics_gfx_encoder_draw_geometry: invalid brush opacity=%.3f (must be in [0, 1]) or "
            "blend=%d",
            (double)b.opacity, (int)b.blend);
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        return;
    }
    if (has_image_slot && (b.kind != OPTICS_GFX_BRUSH_IMAGE_PATTERN ||
                           image_slot >= OPTICS_GFX_DISPLAY_LIST_MAX_INPUTS)) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        return;
    }
    uint32_t count = geom->kind == OPTICS_GFX_GEOM_PATH ? geom->path.path->count : 0;
    if (count >
        (UINT32_MAX - sizeof(optics_gfx_cmd_draw_geom) - 7u) / sizeof(optics_gfx_path_segment)) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_OUT_OF_RANGE);
        return;
    }
    optics_gfx_cmd_draw_geom *cmd =
        encoder_push(enc, OPTICS_GFX_CMD_DRAW_GEOM,
                     sizeof(*cmd) + (size_t)count * sizeof(optics_gfx_path_segment));
    if (!cmd)
        return;
    cmd->geom = *geom;
    cmd->brush = b;
    cmd->image_key = b.image.image;
    cmd->sampler_key = b.image.sampler;
    cmd->path_seg_count = count;
    cmd->image_slot = has_image_slot ? image_slot : 0u;
    cmd->has_image_slot = has_image_slot;
    if (has_image_slot) {
        /* The list carries a slot reference, not a resource. The binding is
         * validated and retained at execution. */
        cmd->brush.image.image = nullptr;
        cmd->brush.image.sampler = nullptr;
        enc->input_mask |= UINT64_C(1) << image_slot;
    }
    if (geom->kind == OPTICS_GFX_GEOM_PATH) {
        cmd->geom.path.path = nullptr;
        if (count)
            memcpy(cmd + 1, geom->path.path->segments,
                   (size_t)count * sizeof(optics_gfx_path_segment));
    }
    if (b.kind == OPTICS_GFX_BRUSH_IMAGE_PATTERN && !has_image_slot) {
        cmd->brush.image.image = nullptr;
        cmd->brush.image.sampler = optics_gfx_sampler_retain(b.image.sampler);
        optics_gfx_image *snapshot = nullptr;
        optics_gfx_result snap_result = optics_gfx_image_snapshot(b.image.image, &snapshot);
        if (snap_result != OPTICS_GFX_OK) {
            optics_gfx_encoder_fail(enc, snap_result);
            return;
        }
        cmd->brush.image.image = snapshot;
        (void)encoder_track_image(enc, snapshot);
    }
}

void optics_gfx_encoder_draw_geometry(optics_gfx_encoder *enc,
                                      const optics_gfx_encoder_draw_geometry_opts *opts) {
    if (!opts) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        return;
    }
    encoder_draw_geometry_impl(enc, opts->geom, opts->brush, opts->use_slot, opts->slot);
}

void optics_gfx_encoder_draw_rrect_shadow(optics_gfx_encoder *enc,
                                          const optics_gfx_rrect_shadow_opts *opts) {
    if (!encoder_ready(enc))
        return;
    if (!opts || !isfinite(opts->rect.x) || !isfinite(opts->rect.y) || !isfinite(opts->rect.w) ||
        !isfinite(opts->rect.h) || opts->rect.w < 0.0f || opts->rect.h < 0.0f ||
        !isfinite(opts->radii.tl) || !isfinite(opts->radii.tr) || !isfinite(opts->radii.br) ||
        !isfinite(opts->radii.bl) || opts->radii.tl < 0.0f || opts->radii.tr < 0.0f ||
        opts->radii.br < 0.0f || opts->radii.bl < 0.0f || !isfinite(opts->curvature) ||
        !isfinite(opts->offset_x) || !isfinite(opts->offset_y) || !isfinite(opts->blur) ||
        !isfinite(opts->spread)) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        return;
    }
    optics_gfx_cmd_rrect_shadow *cmd =
        encoder_push(enc, OPTICS_GFX_CMD_DRAW_RRECT_SHADOW, sizeof(*cmd));
    if (!cmd)
        return;
    cmd->opts = *opts;
}

void optics_gfx_encoder_draw_glyph_run(optics_gfx_encoder *enc,
                                       const optics_gfx_glyph_run_desc *desc) {
    if (!encoder_ready(enc))
        return;
    if (!desc || desc->type != OPTICS_GFX_TYPE_GLYPH_RUN_DESC ||
        (desc->quad_count && !desc->quads) ||
        (desc->quad_count && !desc->atlas && !desc->host_coverage) ||
        (desc->host_coverage && (!desc->host_atlas_w || !desc->host_atlas_h))) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        return;
    }
    const optics_gfx_glyph_run_host_atlas_desc *ext = desc->next;
    if (ext && (ext->type != OPTICS_GFX_TYPE_GLYPH_RUN_HOST_ATLAS_DESC || ext->next)) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_UNSUPPORTED);
        return;
    }
    if (!desc->quad_count)
        return;
    const size_t payload_limit = UINT32_MAX - sizeof(optics_gfx_cmd_glyph_run) - 7u;
    if (desc->quad_count > payload_limit / sizeof(optics_gfx_glyph_quad)) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_OUT_OF_RANGE);
        return;
    }
    size_t quads = (size_t)desc->quad_count * sizeof(optics_gfx_glyph_quad);
    uint32_t x0 = desc->host_atlas_w, y0 = desc->host_atlas_h, x1 = 0, y1 = 0;
    if (desc->host_coverage && desc->host_atlas_w > SIZE_MAX / desc->host_atlas_h) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_OUT_OF_RANGE);
        return;
    }
    for (uint32_t i = 0; i < desc->quad_count; i++) {
        const optics_gfx_glyph_quad *q = &desc->quads[i];
        if (!canvas_finite_rect((optics_gfx_rect){q->sx, q->sy, q->sw, q->sh}) || !q->aw ||
            !q->ah) {
            optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_INVALID_ARGUMENT);
            return;
        }
        if (desc->host_coverage) {
            uint32_t right = (uint32_t)q->ax + q->aw, bottom = (uint32_t)q->ay + q->ah;
            if (right > desc->host_atlas_w || bottom > desc->host_atlas_h) {
                optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_OUT_OF_RANGE);
                return;
            }
            if (q->ax < x0)
                x0 = q->ax;
            if (q->ay < y0)
                y0 = q->ay;
            if (right > x1)
                x1 = right;
            if (bottom > y1)
                y1 = bottom;
        }
    }
    size_t cov = desc->host_coverage ? (size_t)(x1 - x0) * (y1 - y0) : 0;
    if (cov > payload_limit - quads) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_OUT_OF_RANGE);
        return;
    }
    optics_gfx_cmd_glyph_run *cmd =
        encoder_push(enc, OPTICS_GFX_CMD_DRAW_GLYPH_RUN, sizeof(*cmd) + quads + cov);
    if (!cmd)
        return;
    cmd->desc = *desc;
    cmd->atlas_key = desc->atlas;
    cmd->sampler_key = desc->sampler;
    cmd->desc.next = nullptr; /* Copied coverage has no external generation dependency. */
    cmd->desc.quads = nullptr;
    cmd->desc.host_coverage = nullptr;
    cmd->quad_count = desc->quad_count;
    cmd->host_cov_bytes = cov;
    uint8_t *payload = (void *)(cmd + 1);
    if (quads)
        memcpy(payload, desc->quads, quads);
    if (cov) {
        uint32_t width = x1 - x0, height = y1 - y0;
        cmd->desc.host_atlas_w = width;
        cmd->desc.host_atlas_h = height;
        optics_gfx_glyph_quad *owned = (void *)payload;
        for (uint32_t i = 0; i < desc->quad_count; i++) {
            owned[i].ax -= x0;
            owned[i].ay -= y0;
        }
        for (uint32_t y = 0; y < height; y++)
            memcpy(payload + quads + (size_t)y * width,
                   desc->host_coverage + (size_t)(y + y0) * desc->host_atlas_w + x0, width);
    }
    cmd->desc.atlas = nullptr;
    cmd->desc.sampler = optics_gfx_sampler_retain(desc->sampler);
    if (desc->atlas) {
        optics_gfx_image *snapshot = nullptr;
        optics_gfx_result snap_result = optics_gfx_image_snapshot(desc->atlas, &snapshot);
        if (snap_result != OPTICS_GFX_OK) {
            optics_gfx_encoder_fail(enc, snap_result);
            return;
        }
        cmd->desc.atlas = snapshot;
        (void)encoder_track_image(enc, snapshot);
    }
}

void optics_gfx_encoder_save(optics_gfx_encoder *enc) {
    if (!encoder_ready(enc))
        return;
    if (enc->depth >= OPTICS_GFX_CANVAS_MAX_STATES - 1u) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_OUT_OF_RANGE);
        return;
    }
    if (encoder_push(enc, OPTICS_GFX_CMD_SAVE, sizeof(optics_gfx_cmd_header))) {
        enc->depth++;
        if (enc->depth > enc->max_depth)
            enc->max_depth = enc->depth;
    }
}

void optics_gfx_encoder_restore(optics_gfx_encoder *enc) {
    if (!encoder_ready(enc))
        return;
    if (!enc->depth) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_INVALID_STATE);
        return;
    }
    if (encoder_push(enc, OPTICS_GFX_CMD_RESTORE, sizeof(optics_gfx_cmd_header)))
        enc->depth--;
}

void optics_gfx_encoder_clip_rect(optics_gfx_encoder *enc, optics_gfx_rect r) {
    if (!canvas_finite_rect(r)) {
        OPTICS_GFX_FAILF(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                         "optics_gfx_encoder_clip_rect: non-finite or negative clip rect [%.2f, "
                         "%.2f, %.2f, %.2f]",
                         (double)r.x, (double)r.y, (double)r.w, (double)r.h);
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        return;
    }
    optics_gfx_cmd_clip *cmd = encoder_push(enc, OPTICS_GFX_CMD_CLIP_RECT, sizeof(*cmd));
    if (cmd)
        cmd->rect = r;
}

void optics_gfx_encoder_save_layer(optics_gfx_encoder *enc,
                                   const optics_gfx_encoder_save_layer_opts *opts) {
    if (!encoder_ready(enc))
        return;
    if (!opts) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        return;
    }
    const optics_gfx_rect *bounds = opts->bounds;
    float opacity = opts->opacity;
    if (!isfinite(opacity) || opacity < 0 || opacity > 1 ||
        (bounds && !canvas_finite_rect(*bounds)) || !isfinite(opts->corner_radii.tl) ||
        opts->corner_radii.tl < 0 || !isfinite(opts->corner_radii.tr) ||
        opts->corner_radii.tr < 0 || !isfinite(opts->corner_radii.br) ||
        opts->corner_radii.br < 0 || !isfinite(opts->corner_radii.bl) ||
        opts->corner_radii.bl < 0 || !isfinite(opts->corner_curvature) ||
        opts->corner_curvature < 0 || opts->corner_curvature > 1) {
        OPTICS_GFX_FAILF(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                         "optics_gfx_encoder_save_layer: invalid opacity=%.3f, bounds, or corner",
                         (double)opacity);
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        return;
    }
    if (enc->depth >= OPTICS_GFX_CANVAS_MAX_STATES - 1u) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_OUT_OF_RANGE);
        return;
    }
    optics_gfx_cmd_save_layer *cmd = encoder_push(enc, OPTICS_GFX_CMD_SAVE_LAYER, sizeof(*cmd));
    if (cmd) {
        cmd->bounds = bounds ? *bounds : (optics_gfx_rect){};
        cmd->opacity = opacity;
        cmd->corner_radii = opts->corner_radii;
        cmd->corner_curvature = opts->corner_curvature;
        enc->depth++;
        if (enc->depth > enc->max_depth)
            enc->max_depth = enc->depth;
    }
}

static void encoder_vec2(optics_gfx_encoder *enc, optics_gfx_cmd_kind kind, float x, float y) {
    if (!isfinite(x) || !isfinite(y)) {
        OPTICS_GFX_FAILF(
            OPTICS_GFX_ERROR_INVALID_ARGUMENT,
            "optics_gfx_encoder transform (kind=%d): non-finite delta/scale [%.2f, %.2f]",
            (int)kind, (double)x, (double)y);
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        return;
    }
    optics_gfx_cmd_vec2 *cmd = encoder_push(enc, kind, sizeof(*cmd));
    if (cmd) {
        cmd->x = x;
        cmd->y = y;
    }
}
void optics_gfx_encoder_translate(optics_gfx_encoder *enc,
                                  const optics_gfx_encoder_translate_opts *opts) {
    if (!opts) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        return;
    }
    encoder_vec2(enc, OPTICS_GFX_CMD_TRANSLATE, opts->x, opts->y);
}
void optics_gfx_encoder_scale(optics_gfx_encoder *enc, const optics_gfx_encoder_scale_opts *opts) {
    if (!opts) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        return;
    }
    encoder_vec2(enc, OPTICS_GFX_CMD_SCALE, opts->sx, opts->sy);
}
void optics_gfx_encoder_rotate(optics_gfx_encoder *enc, float radians) {
    if (!isfinite(radians)) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        return;
    }
    optics_gfx_cmd_scalar *cmd = encoder_push(enc, OPTICS_GFX_CMD_ROTATE, sizeof(*cmd));
    if (cmd)
        cmd->value = radians;
}
void optics_gfx_encoder_transform(optics_gfx_encoder *enc, optics_gfx_mat3x2 m) {
    /* Matrix fields are validated through their point images, without aliasing
     * a struct as a float array. */
    optics_gfx_point a = optics_gfx_mat3x2_transform_point(m, (optics_gfx_point){0, 0});
    optics_gfx_point b = optics_gfx_mat3x2_transform_point(m, (optics_gfx_point){1, 1});
    if (!isfinite(a.x) || !isfinite(a.y) || !isfinite(b.x) || !isfinite(b.y)) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        return;
    }
    optics_gfx_cmd_transform *cmd = encoder_push(enc, OPTICS_GFX_CMD_TRANSFORM, sizeof(*cmd));
    if (cmd)
        cmd->matrix = m;
}

optics_gfx_result optics_gfx_encoder_finish(optics_gfx_encoder *enc,
                                            optics_gfx_display_list **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!enc)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (enc->finished)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    enc->finished = true;
    if (enc->depth)
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_INVALID_STATE);
    if (enc->error != OPTICS_GFX_OK)
        return enc->error;
    optics_gfx_display_list *list = calloc(1, sizeof(*list));
    if (!list) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_OUT_OF_MEMORY);
        return enc->error;
    }
    atomic_init(&list->refs, 1);
    list->commands = enc->buffer;
    list->size = enc->used;
    list->retained_bytes = enc->retained_bytes;
    list->count = enc->count;
    list->max_depth = enc->max_depth;
    list->tree_depth = enc->tree_depth;
    list->input_mask = enc->input_mask;
    enc->buffer = nullptr;
    enc->used = enc->capacity = 0;
    free(enc->retained_images);
    enc->retained_images = nullptr;
    enc->retained_image_count = enc->retained_image_capacity = 0;
    *out = list;
    return OPTICS_GFX_OK;
}

optics_gfx_display_list *optics_gfx_display_list_retain(optics_gfx_display_list *list) {
    if (list)
        atomic_fetch_add_explicit(&list->refs, 1, memory_order_relaxed);
    return list;
}
void optics_gfx_display_list_release(optics_gfx_display_list *list) {
    if (!list || atomic_fetch_sub_explicit(&list->refs, 1, memory_order_acq_rel) != 1)
        return;
    commands_release(list->commands, list->size);
    free(list);
}
size_t optics_gfx_display_list_size(const optics_gfx_display_list *list) {
    return list ? list->size : 0;
}
uint32_t optics_gfx_display_list_command_count(const optics_gfx_display_list *list) {
    return list ? list->count : 0;
}
uint64_t optics_gfx_display_list_input_mask(const optics_gfx_display_list *list) {
    return list ? list->input_mask : 0;
}
size_t optics_gfx_display_list_retained_bytes(const optics_gfx_display_list *list) {
    return list ? list->retained_bytes : 0;
}

typedef struct display_list_bindings {
    const optics_gfx_display_list_binding *items;
    uint32_t count;
} display_list_bindings;

static const optics_gfx_display_list_binding *find_binding(const display_list_bindings *bindings,
                                                           uint32_t slot) {
    if (!bindings)
        return nullptr;
    for (uint32_t i = 0; i < bindings->count; ++i)
        if (bindings->items[i].slot == slot)
            return &bindings->items[i];
    return nullptr;
}

static void execute_commands(optics_gfx_canvas *c, const optics_gfx_display_list *list,
                             const display_list_bindings *bindings) {
    uint32_t entry_top = c->state_top;
    const uint8_t *ptr = list->commands;
    const uint8_t *end = ptr + list->size;

    while (ptr < end && c->pass_error == OPTICS_GFX_OK) {
        const optics_gfx_cmd_header *h = (const optics_gfx_cmd_header *)ptr;
        if (h->size == 0 || ptr + h->size > end)
            break;

        switch (h->kind) {
        case OPTICS_GFX_CMD_CHILD: {
            const optics_gfx_cmd_child *cmd = (const void *)ptr;
            optics_gfx_canvas_state saved_state = c->states[c->state_top];
            execute_commands(c, cmd->list, bindings);
            c->states[c->state_top] = saved_state;
            break;
        }
        case OPTICS_GFX_CMD_DRAW_GEOM: {
            const optics_gfx_cmd_draw_geom *cmd = (const optics_gfx_cmd_draw_geom *)ptr;
            optics_gfx_geometry geom = cmd->geom;
            optics_gfx_brush brush = cmd->brush;
            const uint8_t *payload = (const uint8_t *)(cmd + 1);

            if (cmd->has_image_slot) {
                const optics_gfx_display_list_binding *binding =
                    find_binding(bindings, cmd->image_slot);
                if (!binding || !binding->image) {
                    c->pass_error = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                    break;
                }
                brush.image.image = binding->image;
                brush.image.sampler = binding->sampler;
            }

            optics_gfx_path path = {};
            if (geom.kind == OPTICS_GFX_GEOM_PATH) {
                path.count = path.capacity = cmd->path_seg_count;
                path.segments = (optics_gfx_path_segment *)(void *)payload;
                geom.path.path = &path;
            }

            optics_gfx_canvas_draw_geometry(
                c, &(optics_gfx_canvas_draw_geometry_opts){.geom = &geom, .brush = &brush});
            break;
        }
        case OPTICS_GFX_CMD_DRAW_RRECT_SHADOW: {
            const optics_gfx_cmd_rrect_shadow *cmd = (const void *)ptr;
            optics_gfx_canvas_draw_rrect_shadow(c, &cmd->opts);
            break;
        }
        case OPTICS_GFX_CMD_DRAW_GLYPH_RUN: {
            const optics_gfx_cmd_glyph_run *cmd = (const optics_gfx_cmd_glyph_run *)ptr;
            optics_gfx_glyph_run_desc desc = cmd->desc;
            const uint8_t *payload = (const uint8_t *)(cmd + 1);

            if (cmd->quad_count > 0) {
                desc.quads = (const optics_gfx_glyph_quad *)payload;
                payload += (size_t)cmd->quad_count * sizeof(optics_gfx_glyph_quad);
            }
            if (cmd->host_cov_bytes > 0) {
                /* The list owns these bytes. A cache entry can outlive it. */
                if (!c->device)
                    canvas_record_discard(c);
                desc.host_coverage = payload;
            }

            optics_gfx_canvas_draw_glyph_run(c, &desc);
            break;
        }
        case OPTICS_GFX_CMD_SAVE:
            optics_gfx_canvas_save(c);
            break;
        case OPTICS_GFX_CMD_RESTORE:
            optics_gfx_canvas_restore(c);
            break;
        case OPTICS_GFX_CMD_CLIP_RECT: {
            const optics_gfx_cmd_clip *cmd = (const optics_gfx_cmd_clip *)ptr;
            optics_gfx_canvas_clip_rect(c, cmd->rect);
            break;
        }
        case OPTICS_GFX_CMD_SAVE_LAYER: {
            const optics_gfx_cmd_save_layer *cmd = (const optics_gfx_cmd_save_layer *)ptr;
            optics_gfx_canvas_save_layer(c, &(optics_gfx_canvas_save_layer_opts){
                                                .bounds = &cmd->bounds,
                                                .opacity = cmd->opacity,
                                                .corner_radii = cmd->corner_radii,
                                                .corner_curvature = cmd->corner_curvature,
                                            });
            break;
        }
        case OPTICS_GFX_CMD_TRANSLATE: {
            const optics_gfx_cmd_vec2 *cmd = (const optics_gfx_cmd_vec2 *)ptr;
            optics_gfx_canvas_translate(
                c, &(optics_gfx_canvas_translate_opts){.x = cmd->x, .y = cmd->y});
            break;
        }
        case OPTICS_GFX_CMD_SCALE: {
            const optics_gfx_cmd_vec2 *cmd = (const optics_gfx_cmd_vec2 *)ptr;
            optics_gfx_canvas_scale(c, &(optics_gfx_canvas_scale_opts){.sx = cmd->x, .sy = cmd->y});
            break;
        }
        case OPTICS_GFX_CMD_ROTATE: {
            const optics_gfx_cmd_scalar *cmd = (const optics_gfx_cmd_scalar *)ptr;
            optics_gfx_canvas_rotate(c, cmd->value);
            break;
        }
        case OPTICS_GFX_CMD_TRANSFORM: {
            const optics_gfx_cmd_transform *cmd = (const optics_gfx_cmd_transform *)ptr;
            optics_gfx_canvas_transform(c, cmd->matrix);
            break;
        }
        default:
            break;
        }

        ptr += h->size;
    }
    /* Unwind layers even after a terminal draw error so the backend does
     * not retain an unmatched offscreen pass into the next execution. */
    while (c->state_top > entry_top)
        optics_gfx_canvas_restore(c);
}

optics_gfx_result
optics_gfx_canvas_submit_display_list(optics_gfx_canvas *c,
                                      const optics_gfx_canvas_submit_display_list_opts *opts) {
    if (!c || !opts || !opts->list || (opts->binding_count && !opts->bindings))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    const optics_gfx_display_list *list = opts->list;
    const optics_gfx_display_list_binding *bindings = opts->bindings;
    uint32_t binding_count = opts->binding_count;
    if (binding_count == 0 && list->input_mask)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    if (!c->recording || c->pass_error != OPTICS_GFX_OK)
        return OPTICS_GFX_ERROR_INVALID_STATE;

    uint64_t seen = 0;
    for (uint32_t i = 0; i < binding_count; ++i) {
        const optics_gfx_display_list_binding *binding = &bindings[i];
        if (binding->slot >= OPTICS_GFX_DISPLAY_LIST_MAX_INPUTS || !binding->image)
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        uint64_t bit = UINT64_C(1) << binding->slot;
        if ((seen & bit) || !(list->input_mask & bit))
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        seen |= bit;
    }
    if (seen != list->input_mask)
        return OPTICS_GFX_ERROR_INVALID_STATE;

    if (list->size == 0)
        return OPTICS_GFX_OK;
    for (uint32_t i = 0; i <= c->state_top; i++)
        if (c->states[i].is_layer)
            return OPTICS_GFX_ERROR_INVALID_STATE;
    if (!canvas_track_display_list(c, list))
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;

    display_list_bindings bound = {
        .items = bindings,
        .count = binding_count,
    };

    /* Lists execute in their own state domain. Target scale, rotation and the pass
     * render area are execution inputs; caller transform/clip are not. */
    optics_gfx_canvas_state saved[OPTICS_GFX_CANVAS_MAX_STATES];
    memcpy(saved, c->states, sizeof(saved));
    uint32_t saved_top = c->state_top;
    c->state_top = 0;
    c->states[0] = (optics_gfx_canvas_state){
        .transform = canvas_pass_transform(c),
        .scissor = c->pass_scissor,
    };
    execute_commands(c, list, &bound);
    optics_gfx_result result = c->pass_error;
    memcpy(c->states, saved, sizeof(saved));
    c->state_top = saved_top;
    return result;
}

optics_gfx_result optics_gfx_encoder_draw_display_list(optics_gfx_encoder *enc,
                                                       const optics_gfx_display_list *list) {
    if (!enc)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (!list) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        return enc->error;
    }
    if (!encoder_ready(enc))
        return enc->error;
    if (!list->count)
        return OPTICS_GFX_OK;
    /* Only already-published lists can be referenced, so cycles cannot be
     * constructed. Bound nesting before publication, including child state
     * isolation, to keep execution and destruction stacks bounded. */
    uint32_t depth = enc->depth + list->max_depth;
    if (depth >= OPTICS_GFX_CANVAS_MAX_STATES || list->tree_depth >= 256u ||
        list->count > enc->command_budget - enc->count) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_OUT_OF_RANGE);
        return enc->error;
    }
    optics_gfx_cmd_child *cmd = encoder_push(enc, OPTICS_GFX_CMD_CHILD, sizeof(*cmd));
    if (!cmd)
        return enc->error;
    if (list->retained_bytes > SIZE_MAX - enc->retained_bytes ||
        (enc->max_retained_bytes &&
         list->retained_bytes > enc->max_retained_bytes - enc->retained_bytes)) {
        optics_gfx_encoder_fail(enc, OPTICS_GFX_ERROR_OUT_OF_MEMORY);
        return enc->error;
    }
    cmd->list = optics_gfx_display_list_retain((optics_gfx_display_list *)list);
    enc->retained_bytes += list->retained_bytes;
    enc->input_mask |= list->input_mask;
    enc->count += list->count - 1u;
    if (depth > enc->max_depth)
        enc->max_depth = depth;
    if (list->tree_depth + 1u > enc->tree_depth)
        enc->tree_depth = list->tree_depth + 1u;
    return OPTICS_GFX_OK;
}
