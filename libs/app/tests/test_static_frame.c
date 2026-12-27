/* A static host skips recording and presentation until the next input event. */
#include "optics_test.h"

#include <optics/app.h>

typedef struct static_host_ctx {
    bool mark_static;
    uint32_t record_calls;
} static_host_ctx;

static void static_host_build(optics_ui *ui, const optics_ui_input *in, void *user) {
    (void)in;
    static_host_ctx *ctx = user;
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "Static Host"});
    if (ctx->mark_static)
        optics_window_record_mark_static();
}

static void static_host_record(optics_gfx_encoder *enc, float scale, void *user) {
    static_host_ctx *ctx = user;
    ctx->record_calls++;
    optics_gfx_encoder_scale(enc, &(optics_gfx_encoder_scale_opts){.sx = scale, .sy = scale});
    const optics_gfx_geometry geom = {
        .kind = OPTICS_GFX_GEOM_RECT,
        .rect = {.rect = {0.0f, 0.0f, 32.0f, 32.0f}},
    };
    const optics_gfx_brush brush = {
        .kind = OPTICS_GFX_BRUSH_SOLID,
        .opacity = 1.0f,
        .solid = {.color = optics_gfx_color_rgba(64, 128, 192, 255)},
    };
    optics_gfx_encoder_draw_geometry(
        enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &geom, .brush = &brush});
}

int main(void) {
    static_host_ctx ctx = {.mark_static = false, .record_calls = 0};
    optics_app_headless_opts opts = {
        .app =
            {
                .title = "Static Skip Invariant",
                .width = 320,
                .height = 240,
                .build = static_host_build,
                .record = static_host_record,
                .user = &ctx,
            },
    };
    optics_app_headless *app = nullptr;
    OT_REQUIRE(optics_app_headless_create(&opts, &app) == OPTICS_GFX_OK);
    optics_window_headless *win = optics_app_headless_window(app);

    /* First frame always presents */
    OT_REQUIRE(optics_app_headless_step(app, 1.0f / 60.0f) == OPTICS_GFX_OK);
    OT_EXPECT(optics_window_headless_last_presented(win));
    OT_EXPECT(ctx.record_calls == 1);

    /* Second frame still not static -> presents */
    OT_REQUIRE(optics_app_headless_step(app, 1.0f / 60.0f) == OPTICS_GFX_OK);
    OT_EXPECT(optics_window_headless_last_presented(win));
    OT_EXPECT(ctx.record_calls == 2);

    /* Declare host static with zero UI damage -> presentation and record must skip */
    ctx.mark_static = true;
    OT_REQUIRE(optics_app_headless_step(app, 1.0f / 60.0f) == OPTICS_GFX_OK);
    OT_EXPECT(!optics_window_headless_last_presented(win));
    OT_EXPECT(ctx.record_calls == 2);

    /* Any user input overrides static skip on the next frame */
    optics_window_event ev = {
        .type = OPTICS_WINDOW_EVENT_POINTER_MOVE,
        .pointer = {.x = 50.0f, .y = 50.0f},
    };
    OT_EXPECT(optics_window_headless_push_event(win, &ev));
    OT_REQUIRE(optics_app_headless_step(app, 1.0f / 60.0f) == OPTICS_GFX_OK);
    OT_EXPECT(optics_window_headless_last_presented(win));
    OT_EXPECT(ctx.record_calls == 3);

    optics_app_headless_destroy(app);
    return OT_REPORT();
}
