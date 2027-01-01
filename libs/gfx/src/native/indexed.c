#include "../core/indexed.h"
#include "state.h"
#include "stream.h"

#ifdef OPTICS_GFX_WEBGPU
/* A bridge belongs to one WASI memory. Retained object addresses are opaque
 * keys for its resources. The bridge never dereferences those addresses. */
WEB_IMPORT(createGeometry)
optics_gfx_result web_create_geometry(const optics_gfx_indexed_geometry *key,
                                      const optics_gfx_color_vertex *vertices,
                                      uint32_t vertex_count, const uint32_t *indices,
                                      uint32_t index_count);
WEB_IMPORT(releaseGeometry) void web_release_geometry(const optics_gfx_indexed_geometry *key);
WEB_IMPORT(createTexture)
optics_gfx_result web_create_texture(const optics_gfx_indexed_texture *key, uint32_t width,
                                     uint32_t height, const uint8_t *rgba, uint32_t sampler_flags);
WEB_IMPORT(releaseTexture) void web_release_texture(const optics_gfx_indexed_texture *key);
WEB_IMPORT(createIndexed)
optics_gfx_result web_create_indexed(const optics_gfx_indexed_pipeline *key, uint32_t width,
                                     uint32_t height, const optics_gfx_indexed_fragment *fragments,
                                     uint32_t fragment_count, uint32_t depth_size);
WEB_IMPORT(releaseIndexed) void web_release_indexed(const optics_gfx_indexed_pipeline *key);

static_assert(sizeof(optics_gfx_indexed_fragment) == 24);
static_assert(offsetof(optics_gfx_indexed_fragment, wgsl) == 16);
static_assert(offsetof(optics_gfx_indexed_fragment, wgsl_bytes) == 20);
static_assert(sizeof(optics_gfx_color_vertex) == 68);
static_assert(offsetof(optics_gfx_color_vertex, uv) == 32);
static_assert(offsetof(optics_gfx_color_vertex, normal) == 40);
static_assert(offsetof(optics_gfx_color_vertex, tangent) == 52);
static_assert(sizeof(optics_gfx_indexed_draw) == 192);
static_assert(offsetof(optics_gfx_indexed_draw, transform) == 4);
static_assert(offsetof(optics_gfx_indexed_draw, tint) == 68);
static_assert(offsetof(optics_gfx_indexed_draw, uv_rect) == 84);
static_assert(offsetof(optics_gfx_indexed_draw, texture) == 100);
static_assert(offsetof(optics_gfx_indexed_draw, normal_transform) == 104);
static_assert(offsetof(optics_gfx_indexed_draw, parameters) == 152);
static_assert(offsetof(optics_gfx_indexed_draw, fragment_index) == 184);
static_assert(offsetof(optics_gfx_indexed_draw, flags) == 188);
static_assert(OPTICS_GFX_INDEXED_CAST_DEPTH == 1 && OPTICS_GFX_INDEXED_DEPTH_ONLY == 2 &&
              OPTICS_GFX_INDEXED_BLEND_ALPHA == 4 && OPTICS_GFX_INDEXED_BLEND_ADDITIVE == 8 &&
              OPTICS_GFX_INDEXED_OVERLAY == 16);
#endif

optics_gfx_result optics_gfx_backend_geometry_init(optics_gfx_indexed_geometry *g,
                                                   const optics_gfx_color_vertex *vertices,
                                                   uint32_t vertex_count, const uint32_t *indices) {
#ifdef OPTICS_GFX_WEBGPU
    return web_create_geometry(g, vertices, vertex_count, indices, g->index_count);
#else
    return OPTICS_GFX_ERROR_UNSUPPORTED;
#endif
}

void optics_gfx_backend_geometry_deinit(optics_gfx_indexed_geometry *g) {
#ifdef OPTICS_GFX_WEBGPU
    web_release_geometry(g);
#endif
}

optics_gfx_result optics_gfx_backend_texture_init(optics_gfx_indexed_texture *t, uint32_t width,
                                                  uint32_t height, const uint8_t *rgba,
                                                  optics_gfx_indexed_filter filter,
                                                  optics_gfx_indexed_address address) {
#ifdef OPTICS_GFX_WEBGPU
    const uint32_t sampler_flags = ((uint32_t)filter & 1u) | (((uint32_t)address & 1u) << 1);
    return web_create_texture(t, width, height, rgba, sampler_flags);
#else
    (void)filter;
    (void)address;
    return OPTICS_GFX_ERROR_UNSUPPORTED;
#endif
}

void optics_gfx_backend_texture_deinit(optics_gfx_indexed_texture *t) {
#ifdef OPTICS_GFX_WEBGPU
    web_release_texture(t);
#endif
}

optics_gfx_result optics_gfx_backend_indexed_init(optics_gfx_indexed_pipeline *p,
                                                  const optics_gfx_indexed_fragment *fragments) {
#ifdef OPTICS_GFX_WEBGPU
    if (p->format != native_surface_format())
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    for (uint32_t i = 0; i < p->fragment_count; ++i)
        if (!fragments[i].wgsl || !fragments[i].wgsl_bytes)
            return OPTICS_GFX_ERROR_UNSUPPORTED;
    return web_create_indexed(p, p->width, p->height, fragments, p->fragment_count, p->depth_size);
#else
    return OPTICS_GFX_ERROR_UNSUPPORTED;
#endif
}

void optics_gfx_backend_indexed_deinit(optics_gfx_indexed_pipeline *p) {
#ifdef OPTICS_GFX_WEBGPU
    web_release_indexed(p);
#endif
}

optics_gfx_result optics_gfx_backend_draw_indexed(optics_gfx_frame *f,
                                                  const optics_gfx_indexed_pass *pass) {
#ifdef OPTICS_GFX_WEBGPU
    /* The packet doubles as a per-instance vertex stream, so all transforms
     * and Canvas commands are snapshotted in one writeBuffer at submit. */
    constexpr uint32_t header = 22, stride = sizeof(optics_gfx_indexed_draw) / 4;
    if (pass->draw_count > (UINT32_MAX / 4 - header) / stride)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    uint32_t *words;
    optics_gfx_result r =
        native_stream_begin(f->surface, header + stride * pass->draw_count, &words);
    if (r != OPTICS_GFX_OK)
        return r;
    f->surface->words[2] |= NATIVE_INDEXED;
    words[0] = (uintptr_t)pass->pipeline;
    words[1] = pass->draw_count;
    memcpy(words + 2, pass->clear, sizeof pass->clear);
    memcpy(words + 6, pass->depth_from_clip, sizeof pass->depth_from_clip);
    if (pass->draw_count)
        memcpy(words + header, pass->draws, pass->draw_count * sizeof *pass->draws);
    return OPTICS_GFX_OK;
#else
    return OPTICS_GFX_ERROR_UNSUPPORTED;
#endif
}
