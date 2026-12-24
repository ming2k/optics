/* One WASI instance imports one asynchronously prepared device. Tokens name
 * canvases in that instance's bridge. They are never dereferenced in C. */
#include "driver.h"
#include "stream.h"
#include <stdlib.h>

#define WEB_IMPORT(name) [[clang::import_module(OPTICS_WEBGPU_MODULE), clang::import_name(#name)]]
WEB_IMPORT(isRGBA) uint32_t web_is_rgba(void);
WEB_IMPORT(status) optics_gfx_result web_status(void);
WEB_IMPORT(maxCanvasDimension) uint32_t web_dimension(void);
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

optics_gfx_format native_surface_format(void) {
    return web_is_rgba() ? OPTICS_GFX_FORMAT_RGBA8_UNORM : OPTICS_GFX_FORMAT_BGRA8_UNORM;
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

optics_gfx_result native_submit(native_surface *s, uint32_t *words, size_t size, bool capture) {
    if (capture)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    /* First use must initialize even tiles without commands. */
    if (words[2] & NATIVE_RESET)
        return web_submit(s->token, words, size);

    /* Reuse tail slots after recording. Heads stay valid for shader traversal. */
    uint32_t *tiles = words + NATIVE_HEADER;
    const uint32_t count = words[3] * ((words[1] + NATIVE_TILE - 1) / NATIVE_TILE);
    uint32_t active = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (tiles[2 * i])
            tiles[2 * active++ + 1] = i;
    }
    /* WebGPU guarantees 65535 workgroups per dimension. */
    if (active < count && active <= UINT16_MAX)
        words[NATIVE_ACTIVE] = active;
    optics_gfx_result result = web_submit(s->token, words, size);
    if (result != OPTICS_GFX_OK) {
        /* Submission failure permits additional passes on this frame. */
        for (uint32_t i = 0; i < active; ++i) {
            uint32_t link = tiles[2 * i];
            while (link && words[link])
                link = words[link];
            tiles[2 * i + 1] = link;
        }
        words[NATIVE_ACTIVE] = 0;
    }
    return result;
}

optics_gfx_result native_present(native_surface *s) {
    return web_present(s->token);
}
