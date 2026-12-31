/* Exercise the installed C API from a reactor with no process or I/O imports.
 * Report failing lines to the host instead of pulling in libc diagnostics. */
#include <optics/gfx.h>
#include <optics/gfx/canvas_cpu.h>
#include <string.h>

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr))                                                                               \
            return __LINE__;                                                                       \
    } while (false)

[[clang::export_name("test_cpu")]]
uint32_t test_cpu(void) {
    CHECK(optics_gfx_version_number() == OPTICS_GFX_VERSION_NUMBER);
    optics_gfx_device *device = nullptr;
    optics_gfx_device_desc dd = OPTICS_GFX_DEVICE_DESC_INIT;
    dd.headless = true;
    CHECK(optics_gfx_device_create(&dd, &device) == OPTICS_GFX_ERROR_UNSUPPORTED);
    CHECK(!device);

    optics_gfx_canvas *canvas = nullptr;
    optics_gfx_canvas_desc cd = OPTICS_GFX_CANVAS_DESC_INIT;
    cd.backend = (optics_gfx_canvas_backend_kind)UINT32_MAX;
    CHECK(optics_gfx_canvas_create(&cd, &canvas) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    CHECK(!canvas);
    cd.backend = OPTICS_GFX_CANVAS_BACKEND_GPU;
    CHECK(optics_gfx_canvas_create(&cd, &canvas) == OPTICS_GFX_ERROR_UNSUPPORTED);
    CHECK(!canvas);

    /* Odd width catches row padding. The area exceeds the worker threshold
     * used by the desktop CPU backend. */
    cd.width = 513;
    cd.height = 193;
    cd.backend = OPTICS_GFX_CANVAS_BACKEND_CPU;
    CHECK(optics_gfx_canvas_create(&cd, &canvas) == OPTICS_GFX_OK);
    optics_gfx_color clear = optics_gfx_color_rgba(10, 20, 30, 255);
    optics_gfx_canvas_pass_desc pass = {.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                        .clear_color = &clear};
    for (unsigned frame = 0; frame < 2; ++frame) {
        CHECK(optics_gfx_canvas_begin(canvas, &pass) == OPTICS_GFX_OK);
        unsigned left = 37 * frame;
        /* Include the transform stack in the import-free reactor. */
        optics_gfx_canvas_save(canvas);
        optics_gfx_canvas_translate(canvas, &(optics_gfx_canvas_translate_opts){.x = left});
        optics_gfx_canvas_fill_rect_color(canvas, (optics_gfx_rect){0, 7, 455, 176},
                                          optics_gfx_color_rgba(64, 160, 240, 255));
        optics_gfx_canvas_restore(canvas);
        CHECK(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);

        uint32_t w, h, stride;
        const uint8_t *pixels = optics_gfx_canvas_cpu_pixels(canvas, &w, &h, &stride);
        CHECK(pixels && w == cd.width && h == cd.height && stride == w * 4);
        const uint8_t bg[] = {10, 20, 30, 255}, fg[] = {64, 160, 240, 255};
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x) {
                bool inside = x >= left && x < left + 455 && y >= 7 && y < 183;
                CHECK(memcmp(pixels + y * stride + 4 * x, inside ? fg : bg, 4) == 0);
            }
    }
    optics_gfx_canvas_release(canvas);

    /* A one-pixel-wide canvas converts every sample independently. Render
     * the same sequence horizontally to exercise adjacent pixel reuse. */
    constexpr unsigned length = 257;
    const optics_gfx_color changes[] = {0,          0x80000000, 0xff000000, 0xff400000,
                                        0xff404000, 0xff404040, 0x00404040};
    uint8_t expected[length * 4];
    clear = 0;
    for (unsigned horizontal = 0; horizontal < 2; ++horizontal) {
        cd.width = horizontal ? length : 1;
        cd.height = horizontal ? 1 : length;
        CHECK(optics_gfx_canvas_create(&cd, &canvas) == OPTICS_GFX_OK);
        CHECK(optics_gfx_canvas_begin(canvas, &pass) == OPTICS_GFX_OK);
        uint32_t seed = 37;
        for (unsigned i = 0; i < length; ++i) {
            if (i % 3 == 0)
                seed = seed * 1664525u + 1013904223u;
            const optics_gfx_color color = i < sizeof changes / sizeof *changes ? changes[i] : seed;
            const optics_gfx_rect r = {horizontal ? i : 0, horizontal ? 0 : i, 1, 1};
            optics_gfx_canvas_fill_rect_color(canvas, r, color);
        }
        CHECK(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
        for (unsigned read = 0; read < 2; ++read) {
            const uint8_t *pixels = optics_gfx_canvas_cpu_pixels(canvas, nullptr, nullptr, nullptr);
            CHECK(pixels);
            if (!horizontal && !read)
                memcpy(expected, pixels, sizeof expected);
            else
                CHECK(memcmp(expected, pixels, sizeof expected) == 0);
        }
        optics_gfx_canvas_release(canvas);
    }
    return 0;
}
