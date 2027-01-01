#pragma once
#include "internal.h"
#include <optics/gfx/indexed.h>
#include <stdatomic.h>

struct optics_gfx_indexed_geometry {
    atomic_uint refs;
    optics_gfx_device *device;
    void *backend;
    uint32_t index_count;
};

struct optics_gfx_indexed_texture {
    atomic_uint refs;
    optics_gfx_device *device;
    void *backend;
};

struct optics_gfx_indexed_pipeline {
    atomic_uint refs;
    optics_gfx_device *device;
    void *backend;
    optics_gfx_format format;
    uint32_t width, height;
    uint32_t fragment_count, depth_size;
};

optics_gfx_result optics_gfx_backend_geometry_init(optics_gfx_indexed_geometry *g,
                                                   const optics_gfx_color_vertex *vertices,
                                                   uint32_t vertex_count, const uint32_t *indices);
void optics_gfx_backend_geometry_deinit(optics_gfx_indexed_geometry *g);
optics_gfx_result optics_gfx_backend_texture_init(optics_gfx_indexed_texture *t, uint32_t width,
                                                  uint32_t height, const uint8_t *rgba,
                                                  optics_gfx_indexed_filter filter,
                                                  optics_gfx_indexed_address address);
void optics_gfx_backend_texture_deinit(optics_gfx_indexed_texture *t);
optics_gfx_result optics_gfx_backend_indexed_init(optics_gfx_indexed_pipeline *p,
                                                  const optics_gfx_indexed_fragment *fragments);
void optics_gfx_backend_indexed_deinit(optics_gfx_indexed_pipeline *p);
optics_gfx_result optics_gfx_backend_draw_indexed(optics_gfx_frame *f,
                                                  const optics_gfx_indexed_pass *pass);
