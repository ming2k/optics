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
    bool vsync, require_readback;
} native_surface_config;

#ifdef OPTICS_GFX_HEADLESS
constexpr bool native_has_device = false;
#else
constexpr bool native_has_device = true;
#endif

optics_gfx_result native_open(const optics_gfx_device_desc *, native_device **);
void native_close(native_device *);
#ifdef _WIN32
optics_gfx_result native_device_status(native_device *);
typedef struct native_kernel native_kernel;
optics_gfx_result native_kernel_create(native_device *, const uint8_t *code, size_t code_bytes,
                                       size_t bytes, native_kernel **);
optics_gfx_result native_kernel_dispatch(native_kernel *, uint32_t *words,
                                         const uint32_t groups[3]);
void native_kernel_destroy(native_kernel *);
#else
static inline optics_gfx_result native_device_status(native_device *) {
    return OPTICS_GFX_OK;
}
#endif
#ifdef OPTICS_GFX_WEBGPU
#define WEB_IMPORT(name) [[clang::import_module(OPTICS_WEBGPU_MODULE), clang::import_name(#name)]]
optics_gfx_format native_surface_format(void);
uint32_t native_framebuffer_limit(const native_device *);
#else
static inline optics_gfx_format native_surface_format(void) {
    return OPTICS_GFX_FORMAT_BGRA8_UNORM;
}
static inline uint32_t native_framebuffer_limit(const native_device *) {
    return 16384;
}
#endif
optics_gfx_result native_create(native_device *, const native_surface_config *, native_surface **);
void native_destroy(native_surface *);
optics_gfx_result native_resize(native_surface *, native_extent);
optics_gfx_result native_submit(native_surface *, uint32_t *, size_t, bool);
optics_gfx_result native_present(native_surface *);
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
    bool readback;
} native_buffer;

typedef struct native_texture {
    void *resource;
} native_texture;

typedef struct native_bindless_pipeline native_bindless_pipeline;

typedef struct native_bindless_image_desc {
    native_texture *tex;
    uint32_t width, height, bpp;
    optics_gfx_format format;
    uint32_t sampled_slot;
    uint32_t storage_slot;
    bool compute_writable;
    bool cpu_dirty;
    const void *pixels;
} native_bindless_image_desc;

typedef struct native_bindless_upload_buf {
    void *upload_resource;
    void *gpu_mirror;
    size_t size;
} native_bindless_upload_buf;

typedef struct native_bindless_dispatch {
    native_bindless_pipeline *pipeline;
    const void *push_constants;
    uint32_t push_bytes;
    uint32_t group_x, group_y, group_z;
} native_bindless_dispatch;

#ifdef _WIN32
constexpr bool native_supports_bindless_compute = true;
bool native_bindless_supported(native_device *, optics_gfx_compute_bytecode_format);
optics_gfx_result native_bindless_pipeline_create(native_device *, const uint8_t *code,
                                                  size_t code_bytes, native_bindless_pipeline **);
void native_bindless_pipeline_destroy(native_bindless_pipeline *);
optics_gfx_result native_bindless_buffer_register(native_device *, void *resource, size_t size,
                                                  optics_gfx_buffer_location location,
                                                  uint64_t offset, uint64_t range, uint32_t slot,
                                                  void **out_mirror);
void native_bindless_buffer_free_mirror(void *mirror);
optics_gfx_result native_bindless_buffer_copy_sync(native_device *, void *dst_res, void *src_res,
                                                   size_t bytes);
void native_bindless_texture_destroy(native_texture *);
optics_gfx_result native_bindless_image_readback(native_device *, const native_texture *,
                                                 uint32_t width, uint32_t height, uint32_t bpp,
                                                 optics_gfx_format format, void *out_pixels);
optics_gfx_result native_bindless_submit(native_device *, const native_bindless_image_desc *images,
                                         size_t image_count,
                                         const native_bindless_upload_buf *uploads,
                                         size_t upload_count,
                                         const native_bindless_dispatch *dispatches,
                                         size_t dispatch_count);
#else
constexpr bool native_supports_bindless_compute = false;
static inline bool native_bindless_supported(native_device *, optics_gfx_compute_bytecode_format) {
    return false;
}
static inline optics_gfx_result native_bindless_pipeline_create(native_device *, const uint8_t *,
                                                                size_t,
                                                                native_bindless_pipeline **) {
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}
static inline void native_bindless_pipeline_destroy(native_bindless_pipeline *) {}
static inline optics_gfx_result native_bindless_buffer_register(native_device *, void *, size_t,
                                                                optics_gfx_buffer_location,
                                                                uint64_t, uint64_t, uint32_t,
                                                                void **) {
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}
static inline void native_bindless_buffer_free_mirror(void *) {}
static inline optics_gfx_result native_bindless_buffer_copy_sync(native_device *, void *, void *,
                                                                 size_t) {
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}
static inline void native_bindless_texture_destroy(native_texture *) {}
static inline optics_gfx_result native_bindless_image_readback(native_device *,
                                                               const native_texture *, uint32_t,
                                                               uint32_t, uint32_t,
                                                               optics_gfx_format, void *) {
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}
static inline optics_gfx_result native_bindless_submit(native_device *,
                                                       const native_bindless_image_desc *, size_t,
                                                       const native_bindless_upload_buf *, size_t,
                                                       const native_bindless_dispatch *, size_t) {
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}
#endif
/* The browser owns asynchronous readback and queue completion. No public
 * raw device buffers cross the bridge. Keep all driver calls defined even
 * for unoptimized consumers of the shared runtime. */
#if defined(OPTICS_GFX_HEADLESS) || defined(OPTICS_GFX_WEBGPU)
constexpr bool native_supports_wait_idle = false;
constexpr bool native_supports_readback = false;
constexpr bool native_supports_buffers = false;

static inline optics_gfx_result native_allocate(native_device *, const optics_gfx_buffer_desc *,
                                                native_buffer *) {
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}
static inline void native_free(native_buffer *) {}
static inline optics_gfx_result native_prepare_readback(native_surface *) {
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}
static inline optics_gfx_result native_read(native_surface *, optics_gfx_readback_region, void *) {
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}
#else
constexpr bool native_supports_wait_idle = true;
constexpr bool native_supports_readback = true;
constexpr bool native_supports_buffers = true;

optics_gfx_result native_read(native_surface *, optics_gfx_readback_region, void *);
optics_gfx_result native_allocate(native_device *, const optics_gfx_buffer_desc *, native_buffer *);
void native_free(native_buffer *);
optics_gfx_result native_prepare_readback(native_surface *);
#endif
