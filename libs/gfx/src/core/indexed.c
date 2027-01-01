#include "indexed.h"
#include "backend.h"
#include <math.h>

static bool finite_vector(const float *v, unsigned n) {
    for (unsigned i = 0; i < n; ++i)
        if (!isfinite(v[i]))
            return false;
    return true;
}

static bool valid_uv_rect(const float rect[4]) {
    if (!finite_vector(rect, 4))
        return false;
    return (rect[2] > 0 && rect[3] > 0) ||
           (rect[0] == 0 && rect[1] == 0 && rect[2] == 0 && rect[3] == 0);
}

static bool valid_color(const float v[4]) {
    return v[0] >= 0 && v[0] <= 1 && v[1] >= 0 && v[1] <= 1 && v[2] >= 0 && v[2] <= 1 &&
           v[3] >= 0 && v[3] <= 1;
}

static bool opaque(const float v[4]) {
    return valid_color(v) && v[3] == 1;
}

static bool valid_draw_flags(uint32_t flags, uint32_t depth_size) {
    constexpr uint32_t allowed = OPTICS_GFX_INDEXED_CAST_DEPTH | OPTICS_GFX_INDEXED_DEPTH_ONLY |
                                 OPTICS_GFX_INDEXED_BLEND_ALPHA |
                                 OPTICS_GFX_INDEXED_BLEND_ADDITIVE | OPTICS_GFX_INDEXED_OVERLAY;
    if (flags & ~allowed)
        return false;
    const bool casts = (flags & OPTICS_GFX_INDEXED_CAST_DEPTH) != 0;
    const bool depth_only = (flags & OPTICS_GFX_INDEXED_DEPTH_ONLY) != 0;
    const bool blend_alpha = (flags & OPTICS_GFX_INDEXED_BLEND_ALPHA) != 0;
    const bool blend_add = (flags & OPTICS_GFX_INDEXED_BLEND_ADDITIVE) != 0;
    const bool overlay = (flags & OPTICS_GFX_INDEXED_OVERLAY) != 0;
    if (depth_only && !casts)
        return false;
    if ((casts || depth_only) && !depth_size)
        return false;
    if (blend_alpha && blend_add)
        return false;
    if (depth_only && (blend_alpha || blend_add || overlay))
        return false;
    return true;
}

optics_gfx_result optics_gfx_indexed_geometry_create(optics_gfx_device *d,
                                                     const optics_gfx_indexed_geometry_desc *desc,
                                                     optics_gfx_indexed_geometry **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!d || !desc || desc->type != OPTICS_GFX_TYPE_INDEXED_GEOMETRY_DESC || desc->next ||
        !desc->vertices || !desc->indices || !desc->vertex_count || !desc->index_count ||
        desc->index_count % 3)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (desc->vertex_count > 0x1000000u || desc->index_count > UINT32_MAX / sizeof(uint32_t))
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    for (uint32_t i = 0; i < desc->index_count; ++i)
        if (desc->indices[i] >= desc->vertex_count)
            return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    for (uint32_t i = 0; i < desc->vertex_count; ++i)
        if (!finite_vector(desc->vertices[i].position, 4) ||
            !valid_color(desc->vertices[i].color) || !finite_vector(desc->vertices[i].uv, 2) ||
            !finite_vector(desc->vertices[i].normal, 3) ||
            !finite_vector(desc->vertices[i].tangent, 4))
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;

    optics_gfx_indexed_geometry *g = optics_gfx_internal_alloc(d, sizeof *g);
    if (!g)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    atomic_init(&g->refs, 1u);
    g->device = d;
    g->index_count = desc->index_count;
    optics_gfx_result result =
        optics_gfx_backend_geometry_init(g, desc->vertices, desc->vertex_count, desc->indices);
    if (result != OPTICS_GFX_OK) {
        optics_gfx_internal_free(d, g);
        return result;
    }
    g->device = optics_gfx_device_retain(d);
    *out = g;
    return OPTICS_GFX_OK;
}

static void *keep_geometry(void *object) {
    optics_gfx_indexed_geometry *g = object;
    atomic_fetch_add_explicit(&g->refs, 1u, memory_order_relaxed);
    return g;
}

void optics_gfx_indexed_geometry_release(optics_gfx_indexed_geometry *g) {
    if (!g || atomic_fetch_sub_explicit(&g->refs, 1u, memory_order_acq_rel) != 1u)
        return;
    optics_gfx_device *d = g->device;
    optics_gfx_backend_geometry_deinit(g);
    optics_gfx_internal_free(d, g);
    optics_gfx_device_release(d);
}

static void drop_geometry(void *object) {
    optics_gfx_indexed_geometry_release(object);
}

optics_gfx_result optics_gfx_indexed_texture_create(optics_gfx_device *d,
                                                    const optics_gfx_indexed_texture_desc *desc,
                                                    optics_gfx_indexed_texture **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!d || !desc || desc->type != OPTICS_GFX_TYPE_INDEXED_TEXTURE_DESC || desc->next ||
        !desc->rgba || !desc->width || !desc->height ||
        desc->filter > OPTICS_GFX_INDEXED_FILTER_LINEAR ||
        desc->address > OPTICS_GFX_INDEXED_ADDRESS_REPEAT)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (desc->width > 16384 || desc->height > 16384 ||
        desc->byte_count != (size_t)desc->width * desc->height * 4)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    optics_gfx_indexed_texture *t = optics_gfx_internal_alloc(d, sizeof *t);
    if (!t)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    atomic_init(&t->refs, 1u);
    t->device = d;
    optics_gfx_result r = optics_gfx_backend_texture_init(t, desc->width, desc->height, desc->rgba,
                                                          desc->filter, desc->address);
    if (r != OPTICS_GFX_OK) {
        optics_gfx_internal_free(d, t);
        return r;
    }
    t->device = optics_gfx_device_retain(d);
    *out = t;
    return OPTICS_GFX_OK;
}

static void *keep_texture(void *object) {
    optics_gfx_indexed_texture *t = object;
    atomic_fetch_add_explicit(&t->refs, 1u, memory_order_relaxed);
    return t;
}

void optics_gfx_indexed_texture_release(optics_gfx_indexed_texture *t) {
    if (!t || atomic_fetch_sub_explicit(&t->refs, 1u, memory_order_acq_rel) != 1u)
        return;
    optics_gfx_device *d = t->device;
    optics_gfx_backend_texture_deinit(t);
    optics_gfx_internal_free(d, t);
    optics_gfx_device_release(d);
}

static void drop_texture(void *object) {
    optics_gfx_indexed_texture_release(object);
}

optics_gfx_result optics_gfx_indexed_pipeline_create(optics_gfx_device *d,
                                                     const optics_gfx_indexed_pipeline_desc *desc,
                                                     optics_gfx_indexed_pipeline **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!d || !desc || desc->type != OPTICS_GFX_TYPE_INDEXED_PIPELINE_DESC || desc->next ||
        !desc->target.width || !desc->target.height)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    const optics_gfx_frame_target_info *target = &desc->target;
    if (desc->fragment_count > OPTICS_GFX_INDEXED_MAX_FRAGMENTS ||
        desc->depth_size > OPTICS_GFX_INDEXED_MAX_DEPTH_SIZE)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    if (desc->fragment_count && !desc->fragments)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < desc->fragment_count; ++i) {
        const optics_gfx_indexed_fragment *frag = &desc->fragments[i];
        if (((frag->srgb_spirv == nullptr) != (frag->srgb_words == 0)) ||
            ((frag->unorm_spirv == nullptr) != (frag->unorm_words == 0)) ||
            ((frag->wgsl == nullptr) != (frag->wgsl_bytes == 0)) ||
            (!frag->srgb_words && !frag->unorm_words && !frag->wgsl_bytes))
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    switch (target->format) {
    case OPTICS_GFX_FORMAT_RGBA8_SRGB:
    case OPTICS_GFX_FORMAT_BGRA8_SRGB:
    case OPTICS_GFX_FORMAT_RGBA8_UNORM:
    case OPTICS_GFX_FORMAT_BGRA8_UNORM:
        break;
    default:
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    optics_gfx_indexed_pipeline *p = optics_gfx_internal_alloc(d, sizeof *p);
    if (!p)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    atomic_init(&p->refs, 1u);
    p->device = d;
    p->format = target->format;
    p->width = target->width;
    p->height = target->height;
    p->fragment_count = desc->fragment_count;
    p->depth_size = desc->depth_size;
    optics_gfx_result result = optics_gfx_backend_indexed_init(p, desc->fragments);
    if (result != OPTICS_GFX_OK) {
        optics_gfx_internal_free(d, p);
        return result;
    }
    p->device = optics_gfx_device_retain(d);
    *out = p;
    return OPTICS_GFX_OK;
}

static void *keep_pipeline(void *object) {
    optics_gfx_indexed_pipeline *p = object;
    atomic_fetch_add_explicit(&p->refs, 1u, memory_order_relaxed);
    return p;
}

void optics_gfx_indexed_pipeline_release(optics_gfx_indexed_pipeline *p) {
    if (!p || atomic_fetch_sub_explicit(&p->refs, 1u, memory_order_acq_rel) != 1u)
        return;
    optics_gfx_device *d = p->device;
    optics_gfx_backend_indexed_deinit(p);
    optics_gfx_internal_free(d, p);
    optics_gfx_device_release(d);
}

static void drop_pipeline(void *object) {
    optics_gfx_indexed_pipeline_release(object);
}

optics_gfx_result optics_gfx_frame_draw_indexed(optics_gfx_frame *f,
                                                const optics_gfx_indexed_pass *pass) {
    if (!f || !pass || !pass->pipeline || (pass->draw_count && !pass->draws) ||
        !opaque(pass->clear))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (f->state != OPTICS_GFX_FRAME_STATE_RECORDING || optics_gfx_frame_has_active_pass(f) ||
        !f->damage_full || f->render_plan.indexed)
        return OPTICS_GFX_ERROR_INVALID_STATE;

    /* Upload nodes can be recorded when creating a texture after acquire.
     * An indexed pass must precede all work that consumes the surface. */
    for (uint32_t i = 0; i < f->render_plan.node_count; ++i)
        if (f->render_plan.nodes[i].kind != OPTICS_GFX_RENDER_NODE_UPLOAD)
            return OPTICS_GFX_ERROR_INVALID_STATE;

    optics_gfx_indexed_pipeline *p = pass->pipeline;
    if (!finite_vector(pass->depth_from_clip, 16))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    const optics_gfx_render_target *target = &f->render_plan.target;
    if (p->device != optics_gfx_frame_device(f) || p->format != target->format ||
        p->width != target->width || p->height != target->height)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (target->color_space.transfer != OPTICS_GFX_TRANSFER_SRGB ||
        target->color_space.primaries != OPTICS_GFX_PRIMARIES_BT709)
        return OPTICS_GFX_ERROR_UNSUPPORTED;

    for (uint32_t i = 0; i < pass->draw_count; ++i) {
        const optics_gfx_indexed_draw *draw = &pass->draws[i];
        if (draw->fragment_index > p->fragment_count)
            return OPTICS_GFX_ERROR_OUT_OF_RANGE;
        if (!valid_draw_flags(draw->flags, p->depth_size))
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        if (!draw->geometry || draw->geometry->device != p->device ||
            !finite_vector(draw->normal_transform, 12) || !finite_vector(draw->parameters, 8) ||
            (draw->texture && draw->texture->device != p->device) ||
            !finite_vector(draw->transform, 16) || !valid_color(draw->tint) ||
            !valid_uv_rect(draw->uv_rect))
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (!optics_gfx_frame_track_resource(f, p, keep_pipeline, drop_pipeline))
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    for (uint32_t i = 0; i < pass->draw_count; ++i) {
        const optics_gfx_indexed_draw *draw = &pass->draws[i];
        if (!optics_gfx_frame_track_resource(f, draw->geometry, keep_geometry, drop_geometry) ||
            (draw->texture &&
             !optics_gfx_frame_track_resource(f, draw->texture, keep_texture, drop_texture)))
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    optics_gfx_result result = optics_gfx_backend_draw_indexed(f, pass);
    if (result == OPTICS_GFX_OK)
        f->render_plan.indexed = true;
    return result;
}
