#pragma once
#include <optics/gfx/core.h>
typedef struct native_device native_device;
typedef struct native_surface native_surface;
typedef struct native_extent {
    uint32_t width, height, pitch;
} native_extent;

typedef struct native_surface_config {
    const optics_gfx_surface_native_desc *window;
    native_extent extent;
    bool vsync;
} native_surface_config;

optics_gfx_result native_open(const optics_gfx_device_desc *, native_device **);
void native_close(native_device *);
optics_gfx_result native_create(native_device *, const native_surface_config *, native_surface **);
void native_destroy(native_surface *);
optics_gfx_result native_resize(native_surface *, native_extent);
optics_gfx_result native_submit(native_surface *, const uint32_t *, size_t, bool);
optics_gfx_result native_present(native_surface *);
optics_gfx_result native_read(native_surface *, optics_gfx_readback_region, void *);
static inline void native_unpack(const uint8_t *pixels, native_extent e,
                                 optics_gfx_readback_region r, uint8_t *out) {
    for (uint32_t y = 0; y < r.height; y++) {
        const uint8_t *src = pixels + (r.y + y) * e.pitch + r.x * 4;
        for (uint32_t x = 0; x < r.width; x++, src += 4, out += 4) {
            out[0] = src[2];
            out[1] = src[1];
            out[2] = src[0];
            out[3] = src[3];
        }
    }
}

typedef struct native_buffer {
    void *resource, *mapped;
    uint64_t address;
} native_buffer;
optics_gfx_result native_allocate(native_device *, const optics_gfx_buffer_desc *, native_buffer *);
void native_free(native_buffer *);
optics_gfx_result native_prepare_readback(native_surface *);
