/* test_shadow_render.c — analytic drop shadow: pixels, not just commands.
 *
 * ADR-0180's shadow is the one *additive* visual the UI layer paints without
 * an offscreen pass: six concentric analytic layers under the background, the
 * same output on the GPU and CPU backends. `test_compositional_cmds` asserts
 * the command stream (kind, painter's order, damage extent) and nothing more,
 * so before this test no assertion in the tree proved that a shadow reaches
 * any pixel at all — the feature could have rendered as nothing and every
 * existing test would still pass.
 *
 * CPU backend on purpose: no device, no ICD.
 *
 * The shadow field is deliberately measured against what the implementation
 * documents, including the part that is easy to get wrong: the halo grows
 * symmetrically around the *offset* rect (replay.c computes
 * `r ± grow` from the box, then adds `offset`), so a small downward offset
 * still darkens the pixels just above the card. Only an offset larger than
 * blur + spread clears the top edge — that is the case asserted below.
 *
 * Asserts:
 *   1. a shadow darkens the background below the card, and the halo ends at
 *      offset + blur + spread;
 *   2. with offset_y > blur + spread the halo does not reach above the card;
 *   3. blur == 0 and shadow alpha == 0 paint nothing outside the card, so the
 *      two documented "emit nothing" paths are silent in pixels as well as in
 *      the command stream;
 *   4. a wider `blur` extends the halo — the field is analytic in the
 *      parameter, not a fixed stamp.
 */
#include "optics_test.h"
#include "ui_test.h"

#include <optics/gfx/canvas_cpu.h>
#include <optics/ui.h>

#include <string.h>

#define W 260
#define H 240
/* The card is placed by the layout engine inside a padded root, with room for
 * the halo on every side. */
#define CARD_W 100.0f
#define CARD_H 60.0f
#define PAD_TOP 70.0f
#define PAD_LEFT 80.0f
/* Background is white so a dark shadow is unambiguously measurable. */
#define BG 255u

static const optics_ui_input IN0 = {.display_size = {W, H}, .dt_seconds = 0.016f};

typedef struct {
    optics_ui *ui;
    optics_gfx_canvas *canvas;
} fixture;

static void fixture_open(fixture *f) {
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &f->ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = W,
                                                           .height = H},
                                 &f->canvas) == OPTICS_GFX_OK);
}

static void fixture_close(fixture *f) {
    optics_gfx_canvas_release(f->canvas);
    optics_ui_release(f->ui);
}

/* Build one frame: a padded root column holding exactly one card. The card is
 * not flush with the viewport origin, so "nothing above the card" is a
 * measurement and not a clipping artefact. */
static void render_card(fixture *f, optics_ui_shadow shadow) {
    optics_ui_begin(f->ui, &IN0);
    optics_ui_column_begin(f->ui,
                           &(optics_ui_layout_opts){
                               .box = {.id = "root", .width = W, .height = H},
                               .padding = optics_ui_insets_trbl(PAD_TOP, 0.0f, 0.0f, PAD_LEFT),
                           });
    optics_ui_column_begin(f->ui, &(optics_ui_layout_opts){
                                      .box = {.id = "card", .width = CARD_W, .height = CARD_H},
                                      .bg = optics_gfx_color_rgba_premul(240, 240, 240, 255),
                                      .shadow = shadow,
                                  });
    optics_ui_column_end(f->ui);
    optics_ui_column_end(f->ui);
    optics_ui_test_end(f->ui);

    optics_gfx_color white = optics_gfx_color_rgba_premul(BG, BG, BG, 255);
    OT_EXPECT(optics_gfx_canvas_begin(f->canvas, &(optics_gfx_canvas_pass_desc){
                                                     .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                     .clear_color = &white}) == OPTICS_GFX_OK);
    OT_EXPECT(optics_ui_test_snapshot_render(f->ui, f->canvas) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_canvas_end(f->canvas) == OPTICS_GFX_OK);
}

/* The card's solved rect. The layout engine positions it, not the test. */
static optics_gfx_rect card_rect(fixture *f) {
    optics_gfx_rect r = {PAD_LEFT, PAD_TOP, CARD_W, CARD_H};
    optics_ui_node *root = optics_ui_root(f->ui);
    optics_ui_node *outer = root ? optics_ui_node_first_child(root) : nullptr;
    optics_ui_node *card = outer ? optics_ui_node_first_child(outer) : nullptr;
    if (card)
        r = optics_ui_node_bounds(card);
    return r;
}

typedef struct framebuffer {
    const uint8_t *px;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
} framebuffer;

static framebuffer grab(fixture *f) {
    framebuffer fb = {};
    fb.px = optics_gfx_canvas_cpu_pixels(f->canvas, &fb.width, &fb.height, &fb.stride);
    OT_REQUIRE(fb.px != nullptr);
    return fb;
}

static uint8_t red_at(const framebuffer *fb, int x, int y) {
    if (!fb->px || x < 0 || y < 0 || (uint32_t)x >= fb->width || (uint32_t)y >= fb->height)
        return BG;
    return fb->px[(size_t)y * fb->stride + (size_t)x * 4u + 0u];
}

/* Darkest red channel on one horizontal line. */
static uint8_t min_row(const framebuffer *fb, int y) {
    uint8_t m = 255u;
    for (uint32_t x = 0; x < fb->width; ++x) {
        uint8_t v = red_at(fb, (int)x, y);
        if (v < m)
            m = v;
    }
    return m;
}

/* Pixels strictly darker than the background, clipped to a rect. */
static int darker_than_bg(const framebuffer *fb, int x0, int y0, int x1, int y1) {
    int n = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            if (red_at(fb, x, y) < BG)
                ++n;
    return n;
}

int main(void) {
    fixture f;
    fixture_open(&f);

    /* ---- 1 + 2. A downward-offset shadow, measured on both sides ---- */
    {
        /* offset 24 > blur 4 + spread 0, so replay.c's `r - grow` still starts
         * 20px below the card's top edge: the halo cannot reach above it. */
        render_card(&f, (optics_ui_shadow){.offset_y = 24.0f,
                                           .blur = 4.0f,
                                           .spread = 0.0f,
                                           .color = optics_gfx_color_rgba_premul(0, 0, 0, 160)});
        const framebuffer fb = grab(&f);
        const optics_gfx_rect card = card_rect(&f);
        const int cx = (int)(card.x + card.w / 2.0f);

        /* Inside the halo: darker than the background. */
        const uint8_t inside = red_at(&fb, cx, (int)(card.y + card.h + 10.0f));
        OT_EXPECT(inside < 240u);
        /* Past offset + blur + spread — the halo has ended. */
        const uint8_t past = red_at(&fb, cx, (int)(card.y + card.h + 24.0f + 4.0f + 2.0f));
        OT_EXPECT(past == BG);
        /* Above the card: nothing, because the offset clears blur + spread. */
        OT_EXPECT(red_at(&fb, cx, (int)(card.y - 2.0f)) == BG);
        OT_EXPECT(min_row(&fb, (int)(card.y - 2.0f)) == BG);
    }

    /* ---- 3. blur == 0 and alpha == 0 paint nothing outside the card ---- */
    {
        /* A hard, unblurred shadow is documented as emitting no command at
         * all, and replay.c skips the draw when blur or alpha is zero. Both
         * paths must therefore leave the background untouched — including the
         * `spread`, which only grows a layer that is never emitted. */
        render_card(&f, (optics_ui_shadow){.offset_y = 6.0f,
                                           .blur = 0.0f,
                                           .spread = 4.0f,
                                           .color = optics_gfx_color_rgba_premul(0, 0, 0, 160)});
        const framebuffer fb = grab(&f);
        const optics_gfx_rect card = card_rect(&f);
        const int cx = (int)(card.x + card.w / 2.0f);
        /* Below the card, where an emitted halo would be. */
        OT_EXPECT(red_at(&fb, cx, (int)(card.y + card.h + 2.0f)) == BG);
        OT_EXPECT(red_at(&fb, cx, (int)(card.y + card.h + 8.0f)) == BG);
        /* Left of the card, where `spread` would widen it. */
        OT_EXPECT(red_at(&fb, (int)(card.x - 3.0f), (int)(card.y + card.h / 2.0f)) == BG);
    }
    {
        render_card(
            &f, (optics_ui_shadow){.offset_y = 6.0f, .blur = 16.0f, .spread = 4.0f, .color = 0u});
        const framebuffer fb = grab(&f);
        const optics_gfx_rect card = card_rect(&f);
        const int cx = (int)(card.x + card.w / 2.0f);
        OT_EXPECT(red_at(&fb, cx, (int)(card.y + card.h + 4.0f)) == BG);
        OT_EXPECT(red_at(&fb, (int)(card.x - 3.0f), (int)(card.y + card.h / 2.0f)) == BG);
    }

    /* ---- 4. The halo extends with `blur` ---- */
    {
        /* Compare the measured extent of the halo rather than counting pixels:
         * the extent is what a reader of `optics_ui_shadow` would predict. */
        render_card(&f, (optics_ui_shadow){.offset_y = 0.0f,
                                           .blur = 4.0f,
                                           .spread = 0.0f,
                                           .color = optics_gfx_color_rgba_premul(0, 0, 0, 160)});
        framebuffer fb = grab(&f);
        optics_gfx_rect card = card_rect(&f);
        const int narrow_left = (int)card.x;
        const int narrow_up = (int)card.y;
        int narrow_extent = 0;
        for (int x = narrow_left - 1; x >= 0; --x)
            if (red_at(&fb, x, (int)(card.y + card.h / 2.0f)) < BG)
                narrow_extent = narrow_left - x;
        int narrow_top = 0;
        for (int y = narrow_up - 1; y >= 0; --y)
            if (red_at(&fb, (int)(card.x + card.w / 2.0f), y) < BG)
                narrow_top = narrow_up - y;

        render_card(&f, (optics_ui_shadow){.offset_y = 0.0f,
                                           .blur = 24.0f,
                                           .spread = 0.0f,
                                           .color = optics_gfx_color_rgba_premul(0, 0, 0, 160)});
        fb = grab(&f);
        card = card_rect(&f);
        int wide_extent = 0;
        for (int x = (int)card.x - 1; x >= 0; --x)
            if (red_at(&fb, x, (int)(card.y + card.h / 2.0f)) < BG)
                wide_extent = (int)card.x - x;
        int wide_top = 0;
        for (int y = (int)card.y - 1; y >= 0; --y)
            if (red_at(&fb, (int)(card.x + card.w / 2.0f), y) < BG)
                wide_top = (int)card.y - y;

        /* Both blurs paint, and the wider one paints further out. */
        OT_EXPECT(narrow_extent > 0);
        OT_EXPECT(narrow_top > 0);
        OT_EXPECT(wide_extent > narrow_extent);
        OT_EXPECT(wide_top > narrow_top);
        /* The halo accounts for a non-trivial number of pixels, so a rounding
         * change in the layer weights shows up as a real difference. */
        OT_EXPECT(darker_than_bg(&fb, 0, 0, W, (int)card.y) > 100);
    }

    /* ---- 5. Transparent container: shadow is strictly outer-only ---- */
    {
        optics_ui_begin(f.ui, &IN0);
        optics_ui_column_begin(f.ui,
                               &(optics_ui_layout_opts){
                                   .box = {.id = "root", .width = W, .height = H},
                                   .padding = optics_ui_insets_trbl(PAD_TOP, 0.0f, 0.0f, PAD_LEFT),
                               });
        optics_ui_column_begin(f.ui,
                               &(optics_ui_layout_opts){
                                   .box = {.id = "card", .width = CARD_W, .height = CARD_H},
                                   .bg = 0u, /* fully transparent interior */
                                   .corner_radii = {12.0f, 12.0f, 12.0f, 12.0f},
                                   .shadow = {.offset_x = 0.0f,
                                              .offset_y = 6.0f,
                                              .blur = 14.0f,
                                              .spread = 0.0f,
                                              .color = optics_gfx_color_rgba_premul(0, 0, 0, 160)},
                               });
        optics_ui_column_end(f.ui);
        optics_ui_column_end(f.ui);
        optics_ui_test_end(f.ui);

        optics_gfx_color white = optics_gfx_color_rgba_premul(BG, BG, BG, 255);
        OT_EXPECT(optics_gfx_canvas_begin(f.canvas, &(optics_gfx_canvas_pass_desc){
                                                        .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                        .clear_color = &white}) == OPTICS_GFX_OK);
        OT_EXPECT(optics_ui_test_snapshot_render(f.ui, f.canvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_canvas_end(f.canvas) == OPTICS_GFX_OK);

        const framebuffer fb = grab(&f);
        const optics_gfx_rect card = card_rect(&f);
        const int cx = (int)(card.x + card.w / 2.0f);
        const int cy = (int)(card.y + card.h / 2.0f);
        /* Interior of transparent card must remain 100% untouched (zero darkening). */
        OT_EXPECT(red_at(&fb, cx, cy) == BG);
        OT_EXPECT(red_at(&fb, (int)(card.x + 14.0f), (int)(card.y + 14.0f)) == BG);
        OT_EXPECT(red_at(&fb, (int)(card.x + card.w - 14.0f), (int)(card.y + card.h - 14.0f)) ==
                  BG);
        /* Exterior below the card must receive the soft drop shadow halo. */
        OT_EXPECT(red_at(&fb, cx, (int)(card.y + card.h + 4.0f)) < BG);
    }

    fixture_close(&f);
    return OT_REPORT();
}
