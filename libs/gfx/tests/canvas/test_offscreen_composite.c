/* Separate processes distinguish submission of an empty background from
 * texture sampling and clipped compositing, even if a driver terminates. */
#include "gfx_test.h"
#include "optics_test.h"
#include <optics/gfx/canvas_helpers.h>
#include <string.h>

enum { WIDTH = 640, HEIGHT = 480, IMAGE_W = 512, IMAGE_H = 288 };
static uint8_t source[IMAGE_H][IMAGE_W][4];
static uint8_t pixels[HEIGHT][WIDTH][4];

int main(int argc, char **argv) {
    OT_REQUIRE(argc == 2);
    const bool rounded = strcmp(argv[1], "rounded") == 0;
    const bool textured = rounded || strcmp(argv[1], "image") == 0;
    OT_REQUIRE(textured || strcmp(argv[1], "clear") == 0);
    optics_gfx_device *device = optics_gfx_test_make_headless_device();
    if (!device)
        OT_SKIP("no native GPU");
    optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
    sd.width = WIDTH;
    sd.height = HEIGHT;
    optics_gfx_surface *surface = nullptr;
    OT_REQUIRE(optics_gfx_surface_create(device, &sd, &surface) == OPTICS_GFX_OK);
    optics_gfx_canvas_desc cd = OPTICS_GFX_CANVAS_DESC_INIT;
    cd.surface = surface;
    optics_gfx_canvas *canvas = nullptr;
    OT_REQUIRE(optics_gfx_canvas_create(&cd, &canvas) == OPTICS_GFX_OK);
    optics_gfx_image *image = nullptr;
    if (textured) {
        for (unsigned y = 0; y < IMAGE_H; ++y)
            for (unsigned x = 0; x < IMAGE_W; ++x) {
                source[y][x][x < IMAGE_W / 2 ? 1 : 0] = 255;
                source[y][x][3] = 255;
            }
        optics_gfx_image_desc id = OPTICS_GFX_IMAGE_DESC_INIT;
        id.width = IMAGE_W;
        id.height = IMAGE_H;
        id.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
        id.initial_data = source;
        OT_REQUIRE(optics_gfx_image_create(device, &id, &image) == OPTICS_GFX_OK);
    }
    const optics_gfx_color clear = optics_gfx_color_rgba(0, 0, 0, 255);
    const unsigned offsets[] = {456, 240, 0, 456};
    for (size_t i = 0; i < sizeof offsets / sizeof *offsets; ++i) {
        const unsigned top = offsets[i];
        optics_gfx_frame *frame = nullptr;
        OT_REQUIRE(optics_gfx_surface_begin_frame(surface, nullptr, &frame) == OPTICS_GFX_OK);
        optics_gfx_canvas_pass_desc pass = OPTICS_GFX_CANVAS_PASS_DESC_INIT;
        pass.frame = frame;
        pass.clear_color = &clear;
        OT_REQUIRE(optics_gfx_canvas_begin(canvas, &pass) == OPTICS_GFX_OK);
        if (image) {
            optics_gfx_rect rect = {0, (float)top, WIDTH, HEIGHT};
            optics_gfx_geometry geom = optics_gfx_geom_rect(rect);
            optics_gfx_brush brush = {.kind = OPTICS_GFX_BRUSH_IMAGE_PATTERN,
                                      .opacity = 1,
                                      .image = {.image = image, .tint = 0xffffffffu}};
            if (rounded) {
                brush.image.clip_rect = rect;
                brush.image.clip_radii = optics_gfx_corner_radii_all(16, 16, 0, 0);
            }
            optics_gfx_canvas_draw_geometry(
                canvas, &(optics_gfx_canvas_draw_geometry_opts){.geom = &geom, .brush = &brush});
        }
        OT_REQUIRE(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
        fprintf(stderr, "%s: submitting frame %zu (top=%u)\n", argv[1], i, top);
        OT_REQUIRE(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_surface_read_pixels(surface, pixels, sizeof pixels) == OPTICS_GFX_OK);
        OT_EXPECT(pixels[top + 8][120][1] == (textured ? 255 : 0));
        const uint8_t *right = pixels[top + 8][520];
        /* The surface may select RGBA or BGRA. Distinguish red from clear. */
        OT_EXPECT(right[1] == 0 && right[3] == 255);
        OT_EXPECT(right[0] + right[2] == (textured ? 255 : 0));
        OT_EXPECT(pixels[top][0][1] == (textured && !rounded ? 255 : 0));
        OT_EXPECT(pixels[0][120][1] == (textured && !top ? 255 : 0));
        OT_EXPECT(pixels[0][0][3] == 255);
    }
    optics_gfx_image_release(image);
    optics_gfx_canvas_release(canvas);
    optics_gfx_surface_release(surface);
    optics_gfx_device_release(device);
    return OT_REPORT();
}
