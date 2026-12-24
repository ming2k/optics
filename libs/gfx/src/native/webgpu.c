/* One WASI instance imports one asynchronously prepared device. Tokens name
 * canvases in that instance's bridge. They are never dereferenced in C. */
#include "driver.h"
#include <stdlib.h>

#define WEB_IMPORT(name) [[clang::import_module(OPTICS_WEBGPU_MODULE), clang::import_name(#name)]]
WEB_IMPORT(status) optics_gfx_result web_status(void);
WEB_IMPORT(maxDimension) uint32_t web_dimension(void);
WEB_IMPORT(create) optics_gfx_result web_create(uint32_t token, uint32_t width, uint32_t height);
WEB_IMPORT(resize) optics_gfx_result web_resize(uint32_t token, uint32_t width, uint32_t height);
WEB_IMPORT(destroy) void web_destroy(uint32_t token);
WEB_IMPORT(submit) optics_gfx_result web_submit(uint32_t token, const uint32_t *words, size_t size);
WEB_IMPORT(present) optics_gfx_result web_present(uint32_t token);

struct native_device {
    uint32_t max_dimension;
};

struct native_surface {
    uint32_t token;
};

optics_gfx_result native_open(const optics_gfx_device_desc *desc, native_device **out) {
    *out = nullptr;
    if (desc->headless || desc->presentation != OPTICS_GFX_NATIVE_SURFACE_WEBGPU)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    optics_gfx_result status = web_status();
    if (status != OPTICS_GFX_OK)
        return status;
    native_device *device = malloc(sizeof *device);
    if (!device)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    device->max_dimension = web_dimension();
    *out = device;
    return OPTICS_GFX_OK;
}

uint32_t native_framebuffer_limit(const native_device *device) {
    return device->max_dimension;
}

void native_close(native_device *device) {
    free(device);
}

optics_gfx_result native_create(native_device *device, const native_surface_config *config,
                                native_surface **out) {
    *out = nullptr;
    if (!config->window || !config->vsync || config->require_readback)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    if (config->extent.width > device->max_dimension ||
        config->extent.height > device->max_dimension)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    const optics_gfx_surface_native_desc *w = config->window;
    if (w->kind != OPTICS_GFX_NATIVE_SURFACE_WEBGPU || !w->handle_a || w->handle_b)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    native_surface *s = malloc(sizeof *s);
    if (!s)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    s->token = (uint32_t)(uintptr_t)w->handle_a;
    optics_gfx_result r = web_create(s->token, config->extent.width, config->extent.height);
    if (r != OPTICS_GFX_OK) {
        free(s);
        return r;
    }
    *out = s;
    return OPTICS_GFX_OK;
}

void native_destroy(native_surface *s) {
    web_destroy(s->token);
    free(s);
}

optics_gfx_result native_resize(native_surface *s, native_extent e) {
    return web_resize(s->token, e.width, e.height);
}

optics_gfx_result native_submit(native_surface *s, const uint32_t *words, size_t size,
                                bool capture) {
    return capture ? OPTICS_GFX_ERROR_UNSUPPORTED : web_submit(s->token, words, size);
}

optics_gfx_result native_present(native_surface *s) {
    return web_present(s->token);
}
