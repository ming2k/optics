/* Exercise DXGI with a real, never-shown HWND. The readback checks the
 * rendered attachment, not the output of the desktop compositor. */
#define WIN32_LEAN_AND_MEAN
#include "optics_test.h"
#include <optics/gfx.h>
#include <windows.h>

static void check_offscreen(optics_gfx_device *device) {
    optics_gfx_color_space spaces[] = {OPTICS_GFX_COLOR_SPACE_DISPLAY_P3,
                                       OPTICS_GFX_COLOR_SPACE_SRGB};
    optics_gfx_format choices[] = {OPTICS_GFX_FORMAT_RGBA8_UNORM, OPTICS_GFX_FORMAT_BGRA8_UNORM};
    optics_gfx_surface_color_space_desc color = OPTICS_GFX_SURFACE_COLOR_SPACE_DESC_INIT;
    color.spaces = spaces;
    color.space_count = 2;
    optics_gfx_surface_offscreen_format_desc formats =
        OPTICS_GFX_SURFACE_OFFSCREEN_FORMAT_DESC_INIT;
    formats.formats = choices;
    formats.format_count = 2;
    formats.next = &color;
    optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
    sd.width = 17;
    sd.height = 19;
    sd.next = &formats;

    optics_gfx_surface *surface = nullptr;
    OT_REQUIRE(optics_gfx_surface_create(device, &sd, &surface) == OPTICS_GFX_OK);
    /* The caller may immediately reuse both arrays. */
    choices[1] = choices[0];
    spaces[1] = spaces[0];
    OT_REQUIRE(optics_gfx_surface_resize(surface, 23, 29) == OPTICS_GFX_OK);
    optics_gfx_surface_info info = {};
    optics_gfx_surface_get_info(surface, &info);
    OT_EXPECT(info.format == OPTICS_GFX_FORMAT_BGRA8_UNORM);
    OT_EXPECT(optics_gfx_color_space_equal(info.color_space,
                                           (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_SRGB));
    optics_gfx_surface_release(surface);
    surface = nullptr;

    choices[0] = OPTICS_GFX_FORMAT_BGRA8_UNORM;
    OT_EXPECT(optics_gfx_surface_create(device, &sd, &surface) == OPTICS_GFX_ERROR_UNSUPPORTED);
    spaces[0] = (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_SRGB;
    choices[0] = OPTICS_GFX_FORMAT_RGB10A2_UNORM;
    OT_EXPECT(optics_gfx_surface_create(device, &sd, &surface) == OPTICS_GFX_ERROR_UNSUPPORTED);
    choices[0] = OPTICS_GFX_FORMAT_BGRA8_UNORM;
    choices[1] = OPTICS_GFX_FORMAT_D32_SFLOAT;
    OT_EXPECT(optics_gfx_surface_create(device, &sd, &surface) ==
              OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    formats.format_count = 0;
    OT_EXPECT(optics_gfx_surface_create(device, &sd, &surface) ==
              OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    formats.format_count = 1;
    color.space_count = 0;
    OT_EXPECT(optics_gfx_surface_create(device, &sd, &surface) ==
              OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    color.space_count = 1;
    const optics_gfx_surface_color_space_desc duplicate = color;
    color.next = &duplicate;
    OT_EXPECT(optics_gfx_surface_create(device, &sd, &surface) ==
              OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    OT_EXPECT(!surface);
}

int main(void) {
    HINSTANCE instance = GetModuleHandleW(nullptr);
    OT_REQUIRE(instance);
    HWND window = CreateWindowExW(0, L"STATIC", L"Optics DXGI test", WS_POPUP, 0, 0, 67, 33,
                                  nullptr, nullptr, instance, nullptr);
    OT_REQUIRE(window);
    optics_gfx_device_desc desc = OPTICS_GFX_DEVICE_DESC_INIT;
    desc.presentation = OPTICS_GFX_NATIVE_SURFACE_WIN32;
    const char *validate = getenv("OPTICS_TEST_REQUIRE_VALIDATION");
    if (validate && strcmp(validate, "1") == 0)
        desc.validation = OPTICS_GFX_VALIDATION_ON;
    optics_gfx_device *device = nullptr;
    OT_REQUIRE(optics_gfx_device_create(&desc, &device) == OPTICS_GFX_OK);

    check_offscreen(device);

    optics_gfx_surface_native_desc native = OPTICS_GFX_SURFACE_NATIVE_DESC_INIT;
    native.kind = desc.presentation;
    native.handle_a = instance;
    native.handle_b = window;
    optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
    sd.next = &native;
    sd.width = 67;
    sd.height = 33;
    sd.vsync = true;
    optics_gfx_surface *surface = nullptr;
    OT_REQUIRE(optics_gfx_surface_create(device, &sd, &surface) == OPTICS_GFX_OK);
    optics_gfx_canvas_desc cd = OPTICS_GFX_CANVAS_DESC_INIT;
    cd.surface = surface;
    optics_gfx_canvas *canvas = nullptr;
    OT_REQUIRE(optics_gfx_canvas_create(&cd, &canvas) == OPTICS_GFX_OK);

    /* Cross the 256-byte row-pitch boundary in both directions. A rejected
     * presentation must permit immediate resize without a dangling buffer. */
    const struct {
        uint32_t width, height;
        bool abandon;
    } steps[] = {{67, 33, false}, {67, 33, true}, {53, 39, false}, {129, 19, false}};
    for (size_t i = 0; i < sizeof steps / sizeof *steps; i++) {
        const uint32_t w = steps[i].width, h = steps[i].height;
        optics_gfx_surface_info info = {};
        optics_gfx_surface_get_info(surface, &info);
        if (w != info.width || h != info.height) {
            OT_REQUIRE(SetWindowPos(window, nullptr, 0, 0, (int)w, (int)h,
                                    SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOZORDER));
            OT_REQUIRE(optics_gfx_surface_resize(surface, w, h) == OPTICS_GFX_OK);
            OT_EXPECT(optics_gfx_surface_last_slot(surface) == UINT32_MAX);
        }
        optics_gfx_frame *frame = nullptr;
        OT_REQUIRE(optics_gfx_surface_begin_frame(surface, nullptr, &frame) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_surface_resize(surface, 49, 23) == OPTICS_GFX_ERROR_INVALID_STATE);
        const uint8_t red = (uint8_t)(21 + 7 * i);
        const optics_gfx_color clear = optics_gfx_color_rgba(red, 7, 211, 255);
        const optics_gfx_canvas_pass_desc pass = {
            .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC, .frame = frame, .clear_color = &clear};
        OT_REQUIRE(optics_gfx_canvas_begin(canvas, &pass) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
        const optics_gfx_readback_region region = {w - 1, h - 1, 1, 1};
        OT_REQUIRE(optics_gfx_frame_request_readback_region(frame, &region) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_surface_resize(surface, 49, 23) == OPTICS_GFX_ERROR_INVALID_STATE);
        if (steps[i].abandon)
            optics_gfx_frame_abandon(frame);
        else
            OT_REQUIRE(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
        optics_gfx_surface_get_info(surface, &info);
        OT_EXPECT(info.width == w && info.height == h);
        OT_EXPECT(info.image_count == 2 && info.present_mode == OPTICS_GFX_PRESENT_MODE_FIFO);
        uint8_t pixel[4] = {};
        OT_REQUIRE(optics_gfx_surface_read_pixels(surface, pixel, sizeof pixel) == OPTICS_GFX_OK);
        OT_EXPECT(memcmp(pixel, (uint8_t[]){red, 7, 211, 255}, sizeof pixel) == 0);
    }
    OT_REQUIRE(optics_gfx_device_wait_idle(device) == OPTICS_GFX_OK);
    optics_gfx_canvas_release(canvas);
    optics_gfx_surface_release(surface);
    optics_gfx_device_release(device);
    OT_EXPECT(IsWindow(window) && !IsWindowVisible(window));
    OT_EXPECT(DestroyWindow(window));
    return OT_REPORT();
}
