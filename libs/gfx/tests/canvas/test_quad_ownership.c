/* A glyph remains a textured quad under arbitrary affine transforms. Use
 * different coverage in each quadrant so winding errors also expose UV swaps.
 * Half-alpha tint makes a missed or double-blended diagonal observable. */
#include "gfx_test.h"
#include "optics_test.h"

enum { WIDTH = 36, HEIGHT = 22, CLIP_RIGHT = 28, ORIGIN = 3, SIDE = 15 };
static const uint8_t coverage[2][2] = {{32, 96}, {160, 224}};

static void check_quad(optics_gfx_surface *surface, optics_gfx_canvas *canvas,
                       const optics_gfx_glyph_run_desc *run, int direction, int shear) {
    optics_gfx_frame *frame = nullptr;
    OT_REQUIRE(optics_gfx_surface_begin_frame(surface, nullptr, &frame) == OPTICS_GFX_OK);
    const optics_gfx_color clear = optics_gfx_color_rgba(0, 0, 0, 0);
    optics_gfx_canvas_pass_desc pass = OPTICS_GFX_CANVAS_PASS_DESC_INIT;
    pass.frame = frame;
    pass.clear_color = &clear;
    OT_REQUIRE(optics_gfx_canvas_begin(canvas, &pass) == OPTICS_GFX_OK);
    optics_gfx_canvas_clip_rect(canvas, (optics_gfx_rect){0, 0, CLIP_RIGHT, HEIGHT});

    /* Both exterior edges and the interior diagonal hit pixel centers.
     * Reflection reverses winding while preserving the covered region.
     * Zero direction collapses the quad onto a diagonal with nonempty bounds. */
    const float start = ORIGIN + 0.5f;
    const float x0 = direction < 0 ? start + SIDE : start;
    optics_gfx_canvas_transform(
        canvas, (optics_gfx_mat3x2){.m = {(float)direction, 0, (float)shear, 1, x0, start}});
    optics_gfx_canvas_draw_glyph_run(canvas, run);
    OT_REQUIRE(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
    uint8_t pixels[HEIGHT][WIDTH][4];
    OT_REQUIRE(optics_gfx_surface_read_pixels(surface, pixels, sizeof pixels) == OPTICS_GFX_OK);

    /* Independent integer oracle. Top and left are inclusive in screen space.
     * The odd extent keeps every nearest sample away from the atlas midpoint. */
    for (int y = 0; y < HEIGHT; ++y) {
        for (int x = 0; x < WIDTH; ++x) {
            const int v = y - ORIGIN;
            const int dx = x - ORIGIN - shear * v;
            int alpha = 0;
            if (direction && x < CLIP_RIGHT && dx >= 0 && dx < SIDE && v >= 0 && v < SIDE) {
                const int u = direction < 0 ? SIDE - dx : dx;
                alpha = (coverage[2 * v > SIDE][2 * u > SIDE] * 128 + 127) / 255;
            }
            const int actual = pixels[y][x][3];
            OT_MANUAL_CHECK();
            if (abs(actual - alpha) > 1) {
                optics_test_fail(__FILE__, __LINE__, "quad coverage",
                                 "direction %d shear %d pixel (%d, %d): alpha %d, expected %d",
                                 direction, shear, x, y, actual, alpha);
                return;
            }
        }
    }
}

int main(void) {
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

    optics_gfx_image_desc id = OPTICS_GFX_IMAGE_DESC_INIT;
    id.width = 2;
    id.height = 2;
    id.format = OPTICS_GFX_FORMAT_R8_UNORM;
    id.initial_data = coverage;
    optics_gfx_sampler_desc sampler = OPTICS_GFX_SAMPLER_DESC_INIT;
    sampler.min_filter = sampler.mag_filter = OPTICS_GFX_FILTER_NEAREST;
    sampler.address_u = sampler.address_v = OPTICS_GFX_ADDRESS_CLAMP_TO_EDGE;
    optics_gfx_glyph_run_desc run = OPTICS_GFX_GLYPH_RUN_DESC_INIT;
    OT_REQUIRE(optics_gfx_image_create(device, &id, &run.atlas) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_sampler_create(device, &sampler, &run.sampler) == OPTICS_GFX_OK);
    const optics_gfx_glyph_quad quad = {.sw = SIDE,
                                        .sh = SIDE,
                                        .aw = 2,
                                        .ah = 2,
                                        .color = optics_gfx_color_rgba(255, 255, 255, 128)};
    run.quads = &quad;
    run.quad_count = 1;

    for (int shear = 0; shear <= 1; ++shear) {
        check_quad(surface, canvas, &run, 1, shear);
        check_quad(surface, canvas, &run, -1, shear);
    }
    check_quad(surface, canvas, &run, 0, 1);

    optics_gfx_sampler_release(run.sampler);
    optics_gfx_image_release(run.atlas);
    optics_gfx_canvas_release(canvas);
    optics_gfx_surface_release(surface);
    optics_gfx_device_release(device);
    return OT_REPORT();
}
