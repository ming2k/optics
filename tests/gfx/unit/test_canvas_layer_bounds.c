/* test_canvas_layer_bounds.c — ADR-0190: a layer never paints outside its
 * `bounds`, and pooled layer storage never leaks stale pixels into a later
 * frame.
 *
 * Pure CPU backend: deterministic, no device, no window.
 */

#include "optics_test.h"
#include <optics/gfx/canvas.h>
#include <optics/gfx/canvas_cpu.h>
#include <optics/gfx/canvas_helpers.h>
#include <stddef.h>

static void px(const uint8_t *fb, uint32_t stride, uint32_t x, uint32_t y, uint8_t out[4]) {
    const uint8_t *p = fb + (size_t)y * stride + (size_t)x * 4;
    out[0] = p[0];
    out[1] = p[1];
    out[2] = p[2];
    out[3] = p[3];
}

static bool is_black(const uint8_t p[4]) {
    return p[0] < 5 && p[1] < 5 && p[2] < 5 && p[3] > 250;
}

/* Red over opaque black at 50% opacity: linear 0.5 lands near sRGB 188.
 * A generous band keeps the test about geometry, not colour management. */
static bool is_half_red(const uint8_t p[4]) {
    return p[0] > 100 && p[0] < 240 && p[1] < 12 && p[2] < 12 && p[3] > 250;
}

int main(void) {
    const uint32_t W = 64, H = 64;
    optics_gfx_canvas *c = nullptr;
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = W,
                                                           .height = H},
                                 &c) == OPTICS_GFX_OK);
    OT_EXPECT(c != nullptr);

    const optics_gfx_color black = optics_gfx_color_rgba_premul(0, 0, 0, 255);
    const optics_gfx_color red = optics_gfx_color_rgba_premul(255, 0, 0, 255);

    /* Frame 1: a full-extent red fill inside a layer bounded to 16..32 must
     * only blend inside 16..32. */
    OT_EXPECT(optics_gfx_canvas_begin(
                  c, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                    .clear_color = &black}) == OPTICS_GFX_OK);
    optics_gfx_canvas_save_layer(c, &(optics_gfx_canvas_save_layer_opts){
                                        .bounds = &(optics_gfx_rect){16, 16, 16, 16},
                                        .opacity = 0.5f,
                                    });
    optics_gfx_canvas_fill_rect_color(c, (optics_gfx_rect){0, 0, 64, 64}, red);
    optics_gfx_canvas_restore(c);
    OT_EXPECT(optics_gfx_canvas_end(c) == OPTICS_GFX_OK);

    uint32_t w = 0, h = 0, stride = 0;
    const uint8_t *fb = optics_gfx_canvas_cpu_pixels(c, &w, &h, &stride);
    OT_EXPECT(fb != nullptr);
    uint8_t p[4];

    px(fb, stride, 20, 20, p); /* inside bounds */
    OT_EXPECT(is_half_red(p));
    px(fb, stride, 31, 31, p); /* last inside pixel */
    OT_EXPECT(is_half_red(p));
    px(fb, stride, 5, 5, p); /* outside: the full-extent fill must not reach here */
    OT_EXPECT(is_black(p));
    px(fb, stride, 40, 40, p);
    OT_EXPECT(is_black(p));
    px(fb, stride, 32, 16, p); /* one past the right edge */
    OT_EXPECT(is_black(p));

    /* Frame 2: move the layer. The pooled buffer still holds last frame's red
     * outside the new area; restore must not blend it. */
    OT_EXPECT(optics_gfx_canvas_begin(
                  c, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                    .clear_color = &black}) == OPTICS_GFX_OK);
    optics_gfx_canvas_save_layer(c, &(optics_gfx_canvas_save_layer_opts){
                                        .bounds = &(optics_gfx_rect){48, 48, 8, 8},
                                        .opacity = 0.5f,
                                    });
    /* Draw only inside the new area: the stale red a full-extent blend would
     * resurrect is the one still sitting in the pooled buffer at 16..32. */
    optics_gfx_canvas_fill_rect_color(c, (optics_gfx_rect){48, 48, 8, 8}, red);
    optics_gfx_canvas_restore(c);
    OT_EXPECT(optics_gfx_canvas_end(c) == OPTICS_GFX_OK);

    fb = optics_gfx_canvas_cpu_pixels(c, &w, &h, &stride);
    px(fb, stride, 52, 52, p);
    OT_EXPECT(is_half_red(p));
    px(fb, stride, 20, 20, p); /* last frame's area is not resurrected */
    OT_EXPECT(is_black(p));

    /* Frame 3: bounds larger than the destination are clamped, not wrapped. */
    OT_EXPECT(optics_gfx_canvas_begin(
                  c, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                    .clear_color = &black}) == OPTICS_GFX_OK);
    optics_gfx_canvas_save_layer(c, &(optics_gfx_canvas_save_layer_opts){
                                        .bounds = &(optics_gfx_rect){-40, -40, 4000, 4000},
                                        .opacity = 0.5f,
                                    });
    optics_gfx_canvas_fill_rect_color(c, (optics_gfx_rect){0, 0, 64, 64}, red);
    optics_gfx_canvas_restore(c);
    OT_EXPECT(optics_gfx_canvas_end(c) == OPTICS_GFX_OK);

    fb = optics_gfx_canvas_cpu_pixels(c, &w, &h, &stride);
    px(fb, stride, 0, 0, p);
    OT_EXPECT(is_half_red(p));
    px(fb, stride, 63, 63, p);
    OT_EXPECT(is_half_red(p));

    /* Frame 4: nullptr bounds keeps the documented whole-clip meaning. */
    OT_EXPECT(optics_gfx_canvas_begin(
                  c, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                    .clear_color = &black}) == OPTICS_GFX_OK);
    optics_gfx_canvas_save_layer(
        c, &(optics_gfx_canvas_save_layer_opts){.bounds = nullptr, .opacity = 1.0f});
    optics_gfx_canvas_fill_rect_color(c, (optics_gfx_rect){0, 0, 8, 8}, red);
    optics_gfx_canvas_restore(c);
    OT_EXPECT(optics_gfx_canvas_end(c) == OPTICS_GFX_OK);

    fb = optics_gfx_canvas_cpu_pixels(c, &w, &h, &stride);
    px(fb, stride, 4, 4, p);
    OT_EXPECT(p[0] > 250 && p[1] < 5 && p[3] > 250);
    px(fb, stride, 40, 40, p);
    OT_EXPECT(is_black(p));

    optics_gfx_canvas_release(c);
    return OT_REPORT();
}
