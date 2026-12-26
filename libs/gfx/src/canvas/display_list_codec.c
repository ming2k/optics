#include "display_list.h"

#include <stdlib.h>
#include <string.h>

/* ================================================================== */
/*  DisplayList serialization (ADR-0157)                              */
/*                                                                    */
/*  Canonical little-endian wire format; never native struct bytes.   */
/*  Header: magic u32, version u16, flags u16, resources u32,          */
/*  command_bytes u32, total_size u32, reserved u32.                  */
/*  Resource entry: kind u8, pad u8[3], id u32.                       */
/*  Command: op u8, flags u8, reserved u16, payload_len u32, payload, */
/*  zero padding to an 8-byte boundary.                               */
/* ================================================================== */

#define DL_MAGIC 0x4C445846u /* "FLXD" */
#define DL_VERSION_GEOMETRY 2u
#define DL_VERSION_RRECT_SHADOW 3u
#define DL_RRECT_SHADOW_PAYLOAD_BYTES 56u
#define DL_HEADER_BYTES 24u
#define DL_RESOURCE_BYTES 8u
#define DL_GLYPH_QUAD_BYTES 28u
#define DL_PATH_SEGMENT_BYTES 28u

static_assert(sizeof(float) == sizeof(uint32_t), "DisplayList requires 32-bit floats");

static void dl_store_u16(uint8_t *p, uint16_t value) {
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static void dl_store_u32(uint8_t *p, uint32_t value) {
    dl_store_u16(p, (uint16_t)value);
    dl_store_u16(p + 2, (uint16_t)(value >> 16));
}

typedef struct dl_bytes {
    uint8_t *data;
    size_t len, cap;
} dl_bytes;

typedef struct dl_serialized_resource {
    optics_gfx_display_list_resource_kind kind;
    const void *ptr;
    uint32_t id;
} dl_serialized_resource;

typedef struct dl_serializer {
    dl_bytes commands;
    dl_serialized_resource *resources;
    uint32_t resource_count, resource_capacity;
    const optics_gfx_display_list_serialize_opts *opts;
    optics_gfx_result error;
    uint32_t depth;
    uint16_t version;
} dl_serializer;

static bool dl_bytes_reserve(dl_bytes *b, size_t extra) {
    if (extra > SIZE_MAX - b->len)
        return false;
    size_t need = b->len + extra;
    if (need <= b->cap)
        return true;
    size_t cap = b->cap ? b->cap : 256;
    while (cap < need) {
        if (cap > SIZE_MAX / 2)
            return false;
        cap *= 2;
    }
    uint8_t *p = realloc(b->data, cap);
    if (!p)
        return false;
    b->data = p;
    b->cap = cap;
    return true;
}

static bool dl_put(dl_bytes *b, const void *src, size_t n) {
    if (!dl_bytes_reserve(b, n))
        return false;
    memcpy(b->data + b->len, src, n);
    b->len += n;
    return true;
}
static bool dl_u8(dl_bytes *b, uint8_t v) {
    return dl_put(b, &v, 1);
}
static bool dl_u16(dl_bytes *b, uint16_t v) {
    uint8_t bytes[2];
    dl_store_u16(bytes, v);
    return dl_put(b, bytes, sizeof bytes);
}
static bool dl_u32(dl_bytes *b, uint32_t v) {
    uint8_t bytes[4];
    dl_store_u32(bytes, v);
    return dl_put(b, bytes, sizeof bytes);
}
static bool dl_f32(dl_bytes *b, float v) {
    uint32_t bits;
    memcpy(&bits, &v, sizeof bits);
    return dl_u32(b, bits);
}
static bool dl_pad8(dl_bytes *b) {
    while (b->len & 7u)
        if (!dl_u8(b, 0))
            return false;
    return true;
}

static bool dl_begin_command(dl_serializer *s, uint8_t op, uint8_t flags, size_t *start) {
    *start = s->commands.len;
    if (!dl_u8(&s->commands, op) || !dl_u8(&s->commands, flags) || !dl_u16(&s->commands, 0) ||
        !dl_u32(&s->commands, 0))
        return false;
    return true;
}
static bool dl_end_command(dl_serializer *s, size_t start) {
    size_t payload = s->commands.len - start - 8u;
    if (payload > UINT32_MAX)
        return false;
    dl_store_u32(s->commands.data + start + 4, (uint32_t)payload);
    return dl_pad8(&s->commands);
}

static uint32_t dl_resource_id(dl_serializer *s, optics_gfx_display_list_resource_kind kind,
                               const void *ptr) {
    if (!ptr)
        return 0;
    for (uint32_t i = 0; i < s->resource_count; ++i)
        if (s->resources[i].kind == kind && s->resources[i].ptr == ptr)
            return s->resources[i].id;
    if (!s->opts || !s->opts->resource_id) {
        s->error = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        return 0;
    }
    uint32_t id = s->opts->resource_id(s->opts->user, kind, ptr);
    if (id == 0) {
        s->error = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        return 0;
    }
    for (uint32_t i = 0; i < s->resource_count; ++i)
        if (s->resources[i].id == id) {
            s->error = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            return 0;
        }
    if (s->resource_count == s->resource_capacity) {
        uint32_t cap = s->resource_capacity ? s->resource_capacity * 2u : 16u;
        dl_serialized_resource *r = realloc(s->resources, (size_t)cap * sizeof(*r));
        if (!r) {
            s->error = OPTICS_GFX_ERROR_OUT_OF_MEMORY;
            return 0;
        }
        s->resources = r;
        s->resource_capacity = cap;
    }
    s->resources[s->resource_count++] = (dl_serialized_resource){kind, ptr, id};
    return id;
}

static bool dl_write_brush(dl_serializer *s, const optics_gfx_brush *brush, bool has_slot,
                           uint32_t slot, const void *image_key, const void *sampler_key) {
    dl_bytes *b = &s->commands;
    if (!dl_u8(b, (uint8_t)brush->kind) || !dl_u8(b, (uint8_t)brush->blend) ||
        !dl_u8(b, has_slot) || !dl_u8(b, 0) || !dl_f32(b, brush->opacity))
        return false;
    if (brush->kind == OPTICS_GFX_BRUSH_SOLID)
        return dl_u32(b, brush->solid.color);
    if (brush->kind == OPTICS_GFX_BRUSH_IMAGE_PATTERN) {
        if (has_slot && !dl_u32(b, slot))
            return false;
        uint32_t image_id =
            has_slot ? 0 : dl_resource_id(s, OPTICS_GFX_DISPLAY_LIST_RESOURCE_IMAGE, image_key);
        uint32_t sampler_id =
            has_slot ? 0 : dl_resource_id(s, OPTICS_GFX_DISPLAY_LIST_RESOURCE_SAMPLER, sampler_key);
        if (s->error != OPTICS_GFX_OK)
            return false;
        if (!dl_u32(b, image_id) || !dl_u32(b, sampler_id) || !dl_f32(b, brush->image.src_rect.x) ||
            !dl_f32(b, brush->image.src_rect.y) || !dl_f32(b, brush->image.src_rect.w) ||
            !dl_f32(b, brush->image.src_rect.h) || !dl_u8(b, brush->image.opaque_only) ||
            !dl_u8(b, 0) || !dl_u8(b, 0) || !dl_u8(b, 0) || !dl_u32(b, brush->image.tint) ||
            !dl_f32(b, brush->image.clip_rect.x) || !dl_f32(b, brush->image.clip_rect.y) ||
            !dl_f32(b, brush->image.clip_rect.w) || !dl_f32(b, brush->image.clip_rect.h) ||
            !dl_f32(b, brush->image.clip_radii.tl) || !dl_f32(b, brush->image.clip_radii.tr) ||
            !dl_f32(b, brush->image.clip_radii.br) || !dl_f32(b, brush->image.clip_radii.bl) ||
            !dl_f32(b, brush->image.clip_curvature))
            return false;
        return true;
    }
    const optics_gfx_brush_gradient_data *g = &brush->gradient;
    if (!dl_u32(b, g->stops.count))
        return false;
    for (uint32_t i = 0; i < g->stops.count; ++i)
        if (!dl_f32(b, g->stops.stops[i].t) || !dl_u32(b, g->stops.stops[i].color))
            return false;
    return dl_f32(b, g->start.x) && dl_f32(b, g->start.y) && dl_f32(b, g->end.x) &&
           dl_f32(b, g->end.y) && dl_f32(b, g->radius);
}

static bool dl_write_geometry(dl_serializer *s, const optics_gfx_cmd_draw_geom *cmd) {
    dl_bytes *b = &s->commands;
    const optics_gfx_geometry *g = &cmd->geom;
    if (!dl_u8(b, (uint8_t)g->kind) || !dl_u8(b, 0) || !dl_u8(b, 0) || !dl_u8(b, 0) ||
        !dl_f32(b, g->stroke.width) || !dl_f32(b, g->stroke.miter_limit) ||
        !dl_u8(b, (uint8_t)g->stroke.cap) || !dl_u8(b, (uint8_t)g->stroke.join) || !dl_u16(b, 0))
        return false;
    switch (g->kind) {
    case OPTICS_GFX_GEOM_RECT:
        if (!dl_f32(b, g->rect.rect.x) || !dl_f32(b, g->rect.rect.y) ||
            !dl_f32(b, g->rect.rect.w) || !dl_f32(b, g->rect.rect.h))
            return false;
        break;
    case OPTICS_GFX_GEOM_RRECT:
        if (!dl_f32(b, g->rrect.rect.x) || !dl_f32(b, g->rrect.rect.y) ||
            !dl_f32(b, g->rrect.rect.w) || !dl_f32(b, g->rrect.rect.h) ||
            !dl_f32(b, g->rrect.radii.tl) || !dl_f32(b, g->rrect.radii.tr) ||
            !dl_f32(b, g->rrect.radii.br) || !dl_f32(b, g->rrect.radii.bl) ||
            !dl_f32(b, g->rrect.curvature))
            return false;
        break;
    case OPTICS_GFX_GEOM_CIRCLE:
        if (!dl_f32(b, g->circle.cx) || !dl_f32(b, g->circle.cy) || !dl_f32(b, g->circle.radius))
            return false;
        break;
    case OPTICS_GFX_GEOM_LINE:
        if (!dl_f32(b, g->line.x0) || !dl_f32(b, g->line.y0) || !dl_f32(b, g->line.x1) ||
            !dl_f32(b, g->line.y1))
            return false;
        break;
    case OPTICS_GFX_GEOM_PATH: {
        uint32_t count = cmd->path_seg_count;
        if (!dl_u32(b, count) || !dl_u8(b, (uint8_t)g->path.fill_rule) || !dl_u8(b, 0) ||
            !dl_u8(b, 0) || !dl_u8(b, 0))
            return false;
        const optics_gfx_path_segment *segs = (const optics_gfx_path_segment *)(cmd + 1);
        for (uint32_t i = 0; i < count; ++i) {
            if (!dl_u32(b, segs[i].op))
                return false;
            for (uint32_t k = 0; k < 6; ++k)
                if (!dl_f32(b, segs[i].pts[k]))
                    return false;
        }
        break;
    }
    default:
        return false;
    }
    return dl_write_brush(s, &cmd->brush, cmd->has_image_slot, cmd->image_slot, cmd->image_key,
                          cmd->sampler_key);
}

static bool dl_write_commands(dl_serializer *s, const optics_gfx_display_list *list) {
    if (!list || s->depth++ > 256u) {
        s->error = OPTICS_GFX_ERROR_OUT_OF_RANGE;
        return false;
    }
    if (!list->size) {
        s->depth--;
        return true;
    }
    const uint8_t *ptr = list->commands;
    const uint8_t *end = ptr + list->size;
    while (ptr < end) {
        const optics_gfx_cmd_header *h = (const void *)ptr;
        if (h->size == 0 || ptr + h->size > end)
            return false;
        size_t start;
        switch (h->kind) {
        case OPTICS_GFX_CMD_CHILD: {
            const optics_gfx_cmd_child *c = (const void *)ptr;
            if (!dl_begin_command(s, OPTICS_GFX_CMD_SAVE, 0, &start) || !dl_end_command(s, start) ||
                !dl_write_commands(s, c->list))
                return false;
            if (!dl_begin_command(s, OPTICS_GFX_CMD_RESTORE, 0, &start) ||
                !dl_end_command(s, start))
                return false;
            break;
        }
        case OPTICS_GFX_CMD_DRAW_GEOM: {
            const optics_gfx_cmd_draw_geom *c = (const void *)ptr;
            if (!dl_begin_command(s, OPTICS_GFX_CMD_DRAW_GEOM, 0, &start) ||
                !dl_write_geometry(s, c) || !dl_end_command(s, start))
                return false;
            break;
        }
        case OPTICS_GFX_CMD_DRAW_RRECT_SHADOW: {
            const optics_gfx_cmd_rrect_shadow *cmd = (const void *)ptr;
            const optics_gfx_rrect_shadow_opts *o = &cmd->opts;
            s->version = DL_VERSION_RRECT_SHADOW;
            if (!dl_begin_command(s, OPTICS_GFX_CMD_DRAW_RRECT_SHADOW, 0, &start) ||
                !dl_f32(&s->commands, o->rect.x) || !dl_f32(&s->commands, o->rect.y) ||
                !dl_f32(&s->commands, o->rect.w) || !dl_f32(&s->commands, o->rect.h) ||
                !dl_f32(&s->commands, o->radii.tl) || !dl_f32(&s->commands, o->radii.tr) ||
                !dl_f32(&s->commands, o->radii.br) || !dl_f32(&s->commands, o->radii.bl) ||
                !dl_f32(&s->commands, o->curvature) || !dl_f32(&s->commands, o->offset_x) ||
                !dl_f32(&s->commands, o->offset_y) || !dl_f32(&s->commands, o->blur) ||
                !dl_f32(&s->commands, o->spread) || !dl_u32(&s->commands, o->color) ||
                !dl_end_command(s, start))
                return false;
            break;
        }
        case OPTICS_GFX_CMD_DRAW_GLYPH_RUN: {
            const optics_gfx_cmd_glyph_run *c = (const void *)ptr;
            if (!dl_begin_command(s, OPTICS_GFX_CMD_DRAW_GLYPH_RUN, 0, &start))
                return false;
            dl_bytes *b = &s->commands;
            uint32_t atlas_id =
                dl_resource_id(s, OPTICS_GFX_DISPLAY_LIST_RESOURCE_IMAGE, c->atlas_key);
            uint32_t sampler_id =
                dl_resource_id(s, OPTICS_GFX_DISPLAY_LIST_RESOURCE_SAMPLER, c->sampler_key);
            if (s->error != OPTICS_GFX_OK || !dl_u32(b, atlas_id) || !dl_u32(b, sampler_id) ||
                !dl_u32(b, c->quad_count) || !dl_u32(b, (uint32_t)c->host_cov_bytes) ||
                !dl_u32(b, c->desc.host_atlas_w) || !dl_u32(b, c->desc.host_atlas_h))
                return false;
            const uint8_t *payload = (const uint8_t *)(c + 1);
            for (uint32_t i = 0; i < c->quad_count; ++i) {
                const optics_gfx_glyph_quad *q = (const optics_gfx_glyph_quad *)payload + i;
                if (!dl_f32(b, q->sx) || !dl_f32(b, q->sy) || !dl_f32(b, q->sw) ||
                    !dl_f32(b, q->sh) || !dl_u16(b, q->ax) || !dl_u16(b, q->ay) ||
                    !dl_u16(b, q->aw) || !dl_u16(b, q->ah) || !dl_u32(b, q->color))
                    return false;
            }
            if (c->host_cov_bytes &&
                !dl_put(b, payload + (size_t)c->quad_count * sizeof(optics_gfx_glyph_quad),
                        (size_t)c->host_cov_bytes))
                return false;
            if (!dl_end_command(s, start))
                return false;
            break;
        }
        case OPTICS_GFX_CMD_SAVE:
        case OPTICS_GFX_CMD_RESTORE:
            if (!dl_begin_command(s, h->kind, 0, &start) || !dl_end_command(s, start))
                return false;
            break;
        case OPTICS_GFX_CMD_CLIP_RECT: {
            const optics_gfx_cmd_clip *c = (const void *)ptr;
            if (!dl_begin_command(s, h->kind, 0, &start) || !dl_f32(&s->commands, c->rect.x) ||
                !dl_f32(&s->commands, c->rect.y) || !dl_f32(&s->commands, c->rect.w) ||
                !dl_f32(&s->commands, c->rect.h) || !dl_end_command(s, start))
                return false;
            break;
        }
        case OPTICS_GFX_CMD_SAVE_LAYER: {
            const optics_gfx_cmd_save_layer *c = (const void *)ptr;
            bool has_rrect = c->corner_radii.tl > 0.0f || c->corner_radii.tr > 0.0f ||
                             c->corner_radii.br > 0.0f || c->corner_radii.bl > 0.0f;
            if (!dl_begin_command(s, h->kind, has_rrect ? 1u : 0u, &start) ||
                !dl_f32(&s->commands, c->bounds.x) || !dl_f32(&s->commands, c->bounds.y) ||
                !dl_f32(&s->commands, c->bounds.w) || !dl_f32(&s->commands, c->bounds.h) ||
                !dl_f32(&s->commands, c->opacity))
                return false;
            if (has_rrect && (!dl_f32(&s->commands, c->corner_radii.tl) ||
                              !dl_f32(&s->commands, c->corner_radii.tr) ||
                              !dl_f32(&s->commands, c->corner_radii.br) ||
                              !dl_f32(&s->commands, c->corner_radii.bl) ||
                              !dl_f32(&s->commands, c->corner_curvature)))
                return false;
            if (!dl_end_command(s, start))
                return false;
            break;
        }
        case OPTICS_GFX_CMD_TRANSLATE:
        case OPTICS_GFX_CMD_SCALE: {
            const optics_gfx_cmd_vec2 *c = (const void *)ptr;
            if (!dl_begin_command(s, h->kind, 0, &start) || !dl_f32(&s->commands, c->x) ||
                !dl_f32(&s->commands, c->y) || !dl_end_command(s, start))
                return false;
            break;
        }
        case OPTICS_GFX_CMD_ROTATE: {
            const optics_gfx_cmd_scalar *c = (const void *)ptr;
            if (!dl_begin_command(s, h->kind, 0, &start) || !dl_f32(&s->commands, c->value) ||
                !dl_end_command(s, start))
                return false;
            break;
        }
        case OPTICS_GFX_CMD_TRANSFORM: {
            const optics_gfx_cmd_transform *c = (const void *)ptr;
            if (!dl_begin_command(s, h->kind, 0, &start))
                return false;
            for (int i = 0; i < 6; ++i)
                if (!dl_f32(&s->commands, c->matrix.m[i]))
                    return false;
            if (!dl_end_command(s, start))
                return false;
            break;
        }
        default:
            return false;
        }
        ptr += h->size;
    }
    s->depth--;
    return true;
}

optics_gfx_result
optics_gfx_display_list_serialize(const optics_gfx_display_list *list,
                                  const optics_gfx_display_list_serialize_opts *opts) {
    if (!opts || opts->type != OPTICS_GFX_TYPE_DISPLAY_LIST_SERIALIZE_OPTS || !opts->out_data ||
        !opts->out_size)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    uint8_t **out_data = opts->out_data;
    size_t *out_size = opts->out_size;
    *out_data = nullptr;
    *out_size = 0;
    if (!list)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    dl_serializer s = {.opts = opts, .version = DL_VERSION_GEOMETRY};
    if (!dl_write_commands(&s, list)) {
        free(s.commands.data);
        free(s.resources);
        return s.error != OPTICS_GFX_OK ? s.error : OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    const uint64_t prefix = DL_HEADER_BYTES + (uint64_t)s.resource_count * DL_RESOURCE_BYTES;
    if (prefix > UINT32_MAX || s.commands.len > UINT32_MAX - prefix) {
        free(s.commands.data);
        free(s.resources);
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    }
    const size_t total = (size_t)prefix + s.commands.len;
    uint8_t *data = malloc(total);
    if (!data) {
        free(s.commands.data);
        free(s.resources);
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    dl_store_u32(data, DL_MAGIC);
    dl_store_u16(data + 4, s.version);
    dl_store_u16(data + 6, 0);
    dl_store_u32(data + 8, s.resource_count);
    dl_store_u32(data + 12, (uint32_t)s.commands.len);
    dl_store_u32(data + 16, (uint32_t)total);
    dl_store_u32(data + 20, 0);
    for (uint32_t i = 0; i < s.resource_count; ++i) {
        uint8_t *entry = data + DL_HEADER_BYTES + i * DL_RESOURCE_BYTES;
        /* One kind byte followed by three reserved zero bytes. */
        dl_store_u32(entry, (uint8_t)s.resources[i].kind);
        dl_store_u32(entry + 4, s.resources[i].id);
    }
    if (s.commands.len)
        memcpy(data + prefix, s.commands.data, s.commands.len);
    free(s.commands.data);
    free(s.resources);
    *out_data = data;
    *out_size = total;
    return OPTICS_GFX_OK;
}

void optics_gfx_display_list_serialized_free(uint8_t *data) {
    free(data);
}

typedef struct dl_reader {
    const uint8_t *data;
    size_t size, off;
    bool bad;
} dl_reader;

static uint8_t dl_read_u8(dl_reader *r) {
    if (r->bad || r->off >= r->size) {
        r->bad = true;
        return 0;
    }
    return r->data[r->off++];
}

static uint16_t dl_read_u16(dl_reader *r) {
    uint16_t lo = dl_read_u8(r);
    uint16_t hi = dl_read_u8(r);
    return (uint16_t)(lo | (hi << 8));
}

static uint32_t dl_read_u32(dl_reader *r) {
    uint32_t lo = dl_read_u16(r);
    uint32_t hi = dl_read_u16(r);
    return lo | (hi << 16);
}

static float dl_read_f32(dl_reader *r) {
    uint32_t v = dl_read_u32(r);
    float f;
    memcpy(&f, &v, 4);
    return f;
}
static optics_gfx_rect dl_read_rect(dl_reader *r) {
    optics_gfx_rect rect;
    rect.x = dl_read_f32(r);
    rect.y = dl_read_f32(r);
    rect.w = dl_read_f32(r);
    rect.h = dl_read_f32(r);
    return rect;
}

static optics_gfx_corner_radii dl_read_radii(dl_reader *r) {
    optics_gfx_corner_radii radii;
    radii.tl = dl_read_f32(r);
    radii.tr = dl_read_f32(r);
    radii.br = dl_read_f32(r);
    radii.bl = dl_read_f32(r);
    return radii;
}

static void dl_read_zeroes(dl_reader *r, size_t n) {
    for (size_t i = 0; i < n; ++i)
        if (dl_read_u8(r) != 0)
            r->bad = true;
}

static bool dl_read_bool(dl_reader *r) {
    uint8_t value = dl_read_u8(r);
    if (value > 1)
        r->bad = true;
    return value != 0;
}

typedef struct dl_resolved {
    optics_gfx_display_list_resource_kind kind;
    uint32_t id;
    const void *ptr;
} dl_resolved;

static const void *dl_find_resource(const dl_resolved *res, uint32_t count, uint32_t id,
                                    optics_gfx_display_list_resource_kind kind) {
    if (id == 0)
        return nullptr;
    for (uint32_t i = 0; i < count; ++i)
        if (res[i].id == id && res[i].kind == kind)
            return res[i].ptr;
    return nullptr;
}

static optics_gfx_result dl_read_brush(dl_reader *r, optics_gfx_brush *b,
                                       const dl_resolved *resources, uint32_t resource_count,
                                       bool *has_slot, uint32_t *slot) {
    memset(b, 0, sizeof(*b));
    b->kind = (optics_gfx_brush_kind)dl_read_u8(r);
    b->blend = (optics_gfx_blend_mode)dl_read_u8(r);
    *has_slot = dl_read_bool(r);
    dl_read_zeroes(r, 1);
    b->opacity = dl_read_f32(r);
    if (r->bad)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (b->kind == OPTICS_GFX_BRUSH_SOLID) {
        b->solid.color = dl_read_u32(r);
        return r->bad ? OPTICS_GFX_ERROR_INVALID_ARGUMENT : OPTICS_GFX_OK;
    }
    if (b->kind == OPTICS_GFX_BRUSH_IMAGE_PATTERN) {
        if (*has_slot)
            *slot = dl_read_u32(r);
        uint32_t image_id = dl_read_u32(r);
        uint32_t sampler_id = dl_read_u32(r);
        b->image.image = (optics_gfx_image *)dl_find_resource(
            resources, resource_count, image_id, OPTICS_GFX_DISPLAY_LIST_RESOURCE_IMAGE);
        b->image.sampler = (optics_gfx_sampler *)dl_find_resource(
            resources, resource_count, sampler_id, OPTICS_GFX_DISPLAY_LIST_RESOURCE_SAMPLER);
        if ((*has_slot && (image_id || sampler_id)) || (image_id && !b->image.image) ||
            (sampler_id && !b->image.sampler))
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        b->image.src_rect.x = dl_read_f32(r);
        b->image.src_rect.y = dl_read_f32(r);
        b->image.src_rect.w = dl_read_f32(r);
        b->image.src_rect.h = dl_read_f32(r);
        b->image.opaque_only = dl_read_bool(r);
        dl_read_zeroes(r, 3);
        b->image.tint = dl_read_u32(r);
        b->image.clip_rect.x = dl_read_f32(r);
        b->image.clip_rect.y = dl_read_f32(r);
        b->image.clip_rect.w = dl_read_f32(r);
        b->image.clip_rect.h = dl_read_f32(r);
        b->image.clip_radii = dl_read_radii(r);
        b->image.clip_curvature = dl_read_f32(r);
        return r->bad ? OPTICS_GFX_ERROR_INVALID_ARGUMENT : OPTICS_GFX_OK;
    }
    if (b->kind != OPTICS_GFX_BRUSH_LINEAR_GRADIENT && b->kind != OPTICS_GFX_BRUSH_RADIAL_GRADIENT)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    uint32_t count = dl_read_u32(r);
    if (count == 0 || count > OPTICS_GFX_GRADIENT_MAX_STOPS)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    b->gradient.stops.count = count;
    for (uint32_t i = 0; i < count; ++i) {
        b->gradient.stops.stops[i].t = dl_read_f32(r);
        b->gradient.stops.stops[i].color = dl_read_u32(r);
    }
    b->gradient.start.x = dl_read_f32(r);
    b->gradient.start.y = dl_read_f32(r);
    b->gradient.end.x = dl_read_f32(r);
    b->gradient.end.y = dl_read_f32(r);
    b->gradient.radius = dl_read_f32(r);
    return r->bad ? OPTICS_GFX_ERROR_INVALID_ARGUMENT : OPTICS_GFX_OK;
}

optics_gfx_result
optics_gfx_display_list_deserialize(const optics_gfx_display_list_deserialize_opts *opts) {
    if (!opts || opts->type != OPTICS_GFX_TYPE_DISPLAY_LIST_DESERIALIZE_OPTS || !opts->out_list)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    const uint8_t *data = opts->data;
    size_t size = opts->size;
    optics_gfx_display_list **out_list = opts->out_list;
    *out_list = nullptr;
    if (!data || size < DL_HEADER_BYTES)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    dl_reader r = {.data = data, .size = size};
    if (dl_read_u32(&r) != DL_MAGIC)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    uint16_t version = dl_read_u16(&r);
    if (version != DL_VERSION_GEOMETRY && version != DL_VERSION_RRECT_SHADOW)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    uint16_t flags = dl_read_u16(&r);
    uint32_t resource_count = dl_read_u32(&r);
    uint32_t command_bytes = dl_read_u32(&r);
    uint32_t total_size = dl_read_u32(&r);
    uint32_t reserved = dl_read_u32(&r);
    if (r.bad || flags != 0 || reserved != 0 || total_size != size ||
        DL_HEADER_BYTES + (uint64_t)resource_count * DL_RESOURCE_BYTES + command_bytes != size ||
        (resource_count && !opts->resolve))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    dl_resolved *resources = resource_count ? calloc(resource_count, sizeof(*resources)) : nullptr;
    if (resource_count && !resources)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    optics_gfx_result result = OPTICS_GFX_OK;
    for (uint32_t i = 0; i < resource_count; ++i) {
        optics_gfx_display_list_resource_kind kind =
            (optics_gfx_display_list_resource_kind)dl_read_u8(&r);
        uint8_t pad0 = dl_read_u8(&r);
        uint8_t pad1 = dl_read_u8(&r);
        uint8_t pad2 = dl_read_u8(&r);
        uint32_t id = dl_read_u32(&r);
        if (r.bad || pad0 || pad1 || pad2 || id == 0 ||
            (kind != OPTICS_GFX_DISPLAY_LIST_RESOURCE_IMAGE &&
             kind != OPTICS_GFX_DISPLAY_LIST_RESOURCE_SAMPLER)) {
            result = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            goto out;
        }
        for (uint32_t k = 0; k < i; ++k)
            if (resources[k].id == id) {
                result = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                goto out;
            }
        const void *ptr = opts->resolve(opts->user, kind, id);
        if (!ptr) {
            result = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            goto out;
        }
        resources[i] = (dl_resolved){kind, id, ptr};
    }
    optics_gfx_encoder *enc = nullptr;
    result = optics_gfx_encoder_create(nullptr, &enc);
    if (result != OPTICS_GFX_OK)
        goto out;
    while (r.off < size && result == OPTICS_GFX_OK) {
        uint8_t op = dl_read_u8(&r);
        uint8_t cmd_flags = dl_read_u8(&r);
        uint16_t cmd_reserved = dl_read_u16(&r);
        uint32_t payload = dl_read_u32(&r);
        if (cmd_reserved != 0 ||
            (cmd_flags != 0 && !(op == OPTICS_GFX_CMD_SAVE_LAYER && cmd_flags == 1u))) {
            result = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            break;
        }
        if (r.bad || payload > size - r.off) {
            result = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            break;
        }
        /* No field may borrow bytes from padding or the next command. */
        r.size = r.off + payload;
        switch (op) {
        case OPTICS_GFX_CMD_SAVE:
            optics_gfx_encoder_save(enc);
            break;
        case OPTICS_GFX_CMD_RESTORE:
            optics_gfx_encoder_restore(enc);
            break;
        case OPTICS_GFX_CMD_CLIP_RECT: {
            optics_gfx_rect rect = dl_read_rect(&r);
            optics_gfx_encoder_clip_rect(enc, rect);
            break;
        }
        case OPTICS_GFX_CMD_SAVE_LAYER: {
            optics_gfx_rect b = dl_read_rect(&r);
            float opacity = dl_read_f32(&r);
            optics_gfx_corner_radii radii = {};
            float curvature = 0.0f;
            if (cmd_flags & 1u) {
                radii = dl_read_radii(&r);
                curvature = dl_read_f32(&r);
            }
            optics_gfx_encoder_save_layer(enc, &(optics_gfx_encoder_save_layer_opts){
                                                   .bounds = &b,
                                                   .opacity = opacity,
                                                   .corner_radii = radii,
                                                   .corner_curvature = curvature,
                                               });
            break;
        }
        case OPTICS_GFX_CMD_TRANSLATE: {
            float x = dl_read_f32(&r);
            float y = dl_read_f32(&r);
            optics_gfx_encoder_translate(enc, &(optics_gfx_encoder_translate_opts){.x = x, .y = y});
            break;
        }
        case OPTICS_GFX_CMD_SCALE: {
            float x = dl_read_f32(&r);
            float y = dl_read_f32(&r);
            optics_gfx_encoder_scale(enc, &(optics_gfx_encoder_scale_opts){.sx = x, .sy = y});
            break;
        }
        case OPTICS_GFX_CMD_ROTATE:
            optics_gfx_encoder_rotate(enc, dl_read_f32(&r));
            break;
        case OPTICS_GFX_CMD_TRANSFORM: {
            optics_gfx_mat3x2 m;
            for (int i = 0; i < 6; ++i)
                m.m[i] = dl_read_f32(&r);
            optics_gfx_encoder_transform(enc, m);
            break;
        }
        case OPTICS_GFX_CMD_DRAW_GEOM: {
            optics_gfx_geometry g = {};
            g.kind = (optics_gfx_geom_kind)dl_read_u8(&r);
            dl_read_zeroes(&r, 3);
            g.stroke.width = dl_read_f32(&r);
            g.stroke.miter_limit = dl_read_f32(&r);
            g.stroke.cap = (optics_gfx_line_cap)dl_read_u8(&r);
            g.stroke.join = (optics_gfx_line_join)dl_read_u8(&r);
            dl_read_zeroes(&r, 2);
            optics_gfx_path path = {};
            switch (g.kind) {
            case OPTICS_GFX_GEOM_RECT:
                g.rect.rect = dl_read_rect(&r);
                break;
            case OPTICS_GFX_GEOM_RRECT:
                g.rrect.rect = dl_read_rect(&r);
                g.rrect.radii = dl_read_radii(&r);
                g.rrect.curvature = dl_read_f32(&r);
                break;
            case OPTICS_GFX_GEOM_CIRCLE:
                g.circle.cx = dl_read_f32(&r);
                g.circle.cy = dl_read_f32(&r);
                g.circle.radius = dl_read_f32(&r);
                break;
            case OPTICS_GFX_GEOM_LINE:
                g.line.x0 = dl_read_f32(&r);
                g.line.y0 = dl_read_f32(&r);
                g.line.x1 = dl_read_f32(&r);
                g.line.y1 = dl_read_f32(&r);
                break;
            case OPTICS_GFX_GEOM_PATH: {
                uint32_t count = dl_read_u32(&r);
                g.path.fill_rule = (optics_gfx_fill_rule)dl_read_u8(&r);
                dl_read_zeroes(&r, 3);
                if (r.bad || count > (r.size - r.off) / DL_PATH_SEGMENT_BYTES) {
                    result = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                    break;
                }
                optics_gfx_path_segment *segs =
                    count ? malloc((size_t)count * sizeof(*segs)) : nullptr;
                if (count && !segs) {
                    result = OPTICS_GFX_ERROR_OUT_OF_MEMORY;
                    break;
                }
                for (uint32_t i = 0; i < count; ++i) {
                    segs[i].op = dl_read_u32(&r);
                    for (uint32_t k = 0; k < 6; ++k)
                        segs[i].pts[k] = dl_read_f32(&r);
                }
                path = (optics_gfx_path){.segments = segs, .capacity = count, .count = count};
                g.path.path = &path;
                break;
            }
            default:
                result = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                break;
            }
            if (result == OPTICS_GFX_OK) {
                optics_gfx_brush b;
                bool has_slot = false;
                uint32_t slot = 0;
                result = dl_read_brush(&r, &b, resources, resource_count, &has_slot, &slot);
                if (result == OPTICS_GFX_OK) {
                    optics_gfx_encoder_draw_geometry(enc, &(optics_gfx_encoder_draw_geometry_opts){
                                                              .geom = &g,
                                                              .brush = &b,
                                                              .slot = slot,
                                                              .use_slot = has_slot,
                                                          });
                    result = optics_gfx_encoder_status(enc);
                }
            }
            free(path.segments);
            break;
        }
        case OPTICS_GFX_CMD_DRAW_RRECT_SHADOW: {
            if (version != DL_VERSION_RRECT_SHADOW || payload != DL_RRECT_SHADOW_PAYLOAD_BYTES) {
                result = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                break;
            }
            optics_gfx_rrect_shadow_opts o = {};
            o.rect = dl_read_rect(&r);
            o.radii = dl_read_radii(&r);
            o.curvature = dl_read_f32(&r);
            o.offset_x = dl_read_f32(&r);
            o.offset_y = dl_read_f32(&r);
            o.blur = dl_read_f32(&r);
            o.spread = dl_read_f32(&r);
            o.color = dl_read_u32(&r);
            if (!r.bad) {
                optics_gfx_encoder_draw_rrect_shadow(enc, &o);
                result = optics_gfx_encoder_status(enc);
            } else {
                result = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            }
            break;
        }
        case OPTICS_GFX_CMD_DRAW_GLYPH_RUN: {
            uint32_t atlas_id = dl_read_u32(&r);
            uint32_t sampler_id = dl_read_u32(&r);
            uint32_t quads_count = dl_read_u32(&r);
            uint32_t cov_bytes = dl_read_u32(&r);
            uint32_t host_w = dl_read_u32(&r);
            uint32_t host_h = dl_read_u32(&r);
            optics_gfx_image *atlas = (optics_gfx_image *)dl_find_resource(
                resources, resource_count, atlas_id, OPTICS_GFX_DISPLAY_LIST_RESOURCE_IMAGE);
            optics_gfx_sampler *sampler = (optics_gfx_sampler *)dl_find_resource(
                resources, resource_count, sampler_id, OPTICS_GFX_DISPLAY_LIST_RESOURCE_SAMPLER);
            if (r.bad || (atlas_id && !atlas) || (sampler_id && !sampler) || !quads_count ||
                (uint64_t)quads_count * DL_GLYPH_QUAD_BYTES + cov_bytes != r.size - r.off ||
                (cov_bytes && (uint64_t)host_w * host_h != cov_bytes)) {
                result = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                break;
            }
            optics_gfx_glyph_quad *quads = malloc((size_t)quads_count * sizeof(*quads));
            if (!quads) {
                result = OPTICS_GFX_ERROR_OUT_OF_MEMORY;
                break;
            }
            for (uint32_t i = 0; i < quads_count; ++i) {
                quads[i].sx = dl_read_f32(&r);
                quads[i].sy = dl_read_f32(&r);
                quads[i].sw = dl_read_f32(&r);
                quads[i].sh = dl_read_f32(&r);
                quads[i].ax = dl_read_u16(&r);
                quads[i].ay = dl_read_u16(&r);
                quads[i].aw = dl_read_u16(&r);
                quads[i].ah = dl_read_u16(&r);
                quads[i].color = dl_read_u32(&r);
            }
            /* The encoder copies the validated coverage before returning. */
            optics_gfx_glyph_run_desc desc = OPTICS_GFX_GLYPH_RUN_DESC_INIT;
            desc.atlas = atlas;
            desc.sampler = sampler;
            desc.quads = quads;
            desc.quad_count = quads_count;
            desc.host_coverage = cov_bytes ? data + r.off : nullptr;
            desc.host_atlas_w = host_w;
            desc.host_atlas_h = host_h;
            r.off += cov_bytes;
            optics_gfx_encoder_draw_glyph_run(enc, &desc);
            result = optics_gfx_encoder_status(enc);
            free(quads);
            break;
        }
        default:
            result = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            break;
        }
        if (result != OPTICS_GFX_OK)
            break;
        if (r.bad || r.off != r.size) {
            result = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            break;
        }
        r.size = size;
        dl_read_zeroes(&r, (8u - (r.off & 7u)) & 7u);
        if (r.bad)
            result = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (result == OPTICS_GFX_OK && r.off != size)
        result = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (result == OPTICS_GFX_OK)
        result = optics_gfx_encoder_finish(enc, out_list);
    optics_gfx_encoder_destroy(enc);
out:
    free(resources);
    return result;
}
