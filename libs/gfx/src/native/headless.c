/* CPU-only builds provide the same API without importing any GPU functions.
 * Device creation is rejected before allocation by the shared runtime. */
#include "../canvas/backend.h"
#include "state.h"

const optics_gfx_canvas_backend *optics_gfx_canvas_backend_gpu(void) {
    return nullptr;
}

optics_gfx_result native_open(const optics_gfx_device_desc *, native_device **out) {
    *out = nullptr;
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}
void native_close(native_device *) {}

optics_gfx_result native_create(native_device *, const native_surface_config *,
                                native_surface **out) {
    *out = nullptr;
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}
void native_destroy(native_surface *) {}

optics_gfx_result native_resize(native_surface *, native_extent) {
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}
optics_gfx_result native_submit(native_surface *, uint32_t *, size_t, bool) {
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}
optics_gfx_result native_present(native_surface *) {
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}
