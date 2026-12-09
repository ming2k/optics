/* Drive both Wayland loops through an acquire timeout and then a lost
 * device. The executable interposes the gfx entry point so failure occurs
 * at the real library boundary without disrupting the host GPU. */
#include "optics_test.h"

#include <optics/gfx/canvas.h>
#include <optics/window.h>

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

static atomic_uint attempts;

optics_gfx_result optics_gfx_surface_begin_frame(optics_gfx_surface *surface,
                                                 const optics_gfx_frame_begin_desc *desc,
                                                 optics_gfx_frame **out) {
    (void)surface;
    (void)desc;
    *out = nullptr;
    return atomic_fetch_add_explicit(&attempts, 1, memory_order_relaxed) == 0
               ? OPTICS_GFX_ERROR_TIMEOUT
               : OPTICS_GFX_ERROR_DEVICE_LOST;
}

static void record(optics_gfx_encoder *enc, float scale, void *user) {
    (void)scale;
    (void)user;
    const optics_gfx_geometry rect = optics_gfx_geom_rect((optics_gfx_rect){0, 0, 80, 60});
    const optics_gfx_brush brush =
        optics_gfx_brush_solid(optics_gfx_color_rgba_premul(255, 32, 32, 255));
    optics_gfx_encoder_draw_geometry(
        enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &rect, .brush = &brush});
}

static void prepare(optics_gfx_frame *frame, optics_gfx_canvas *canvas, optics_gfx_device *device,
                    float scale, void *user) {
    (void)frame;
    (void)canvas;
    (void)device;
    (void)scale;
    (void)user;
}

static void stop(optics_gfx_device *device, void *user) {
    (void)device;
    unsigned *stops = user;
    ++*stops;
}

int main(int argc, char **argv) {
    OT_REQUIRE(argc == 2);
    const char *display = getenv("WAYLAND_DISPLAY");
    if (!display || !*display) {
        const char *require = getenv("OPTICS_TEST_REQUIRE_CONFORMS");
        OT_REQUIRE(!require || !*require || strcmp(require, "0") == 0);
        OT_SKIP("no WAYLAND_DISPLAY");
    }
    const bool inline_present = strcmp(argv[1], "inline") == 0;
    OT_REQUIRE(inline_present || strcmp(argv[1], "presenter") == 0);
    unsigned stops = 0;
    const int rc = optics_window_run(&(optics_window_opts){
        .title = "Optics Wayland frame failure",
        .app_id = "org.optics.frame-failure",
        .dark = true,
        .width = 160,
        .height = 120,
        .record = record,
        .prepare = inline_present ? prepare : nullptr,
        .stop = stop,
        .user = &stops,
    });
    OT_EXPECT(rc != 0);
    OT_EXPECT(stops == 1);
    OT_EXPECT(atomic_load_explicit(&attempts, memory_order_relaxed) == 2);
    return OT_REPORT();
}
