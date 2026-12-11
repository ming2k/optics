/*
 * Damage-scoped passes on a swapchain — ADR-0149.
 *
 * A damage-scoped pass rasterises a sub-set of rectangles and leaves the rest of
 * its destination alone. That is sound for a caller-owned target image (one
 * persistent buffer: successive partial passes accumulate) and, before
 * ADR-0149, unsound for a swapchain, which is a *rotation* of several images: a
 * partial pass advanced only the image it acquired, so the images accumulated
 * different patch sets and the compositor — cycling through them — showed a
 * different UI state every frame (measured once as 31/34/35/18/18 hits of one
 * rect across five images).
 *
 * ADR-0144 answered that by painting the full extent into every image. ADR-0149
 * removes that cost: the frame renders into one persistent content image and
 * each acquired image receives the union of write areas committed since it was
 * last synchronised. This test pins the two properties that matter, and it pins
 * them in the shape ADR-0144's negative knowledge demands:
 *
 *   1. It does NOT pre-fill the destination. Every image starts undefined, which
 *      is the only state in which a missing recovery is observable — pre-filling
 *      makes any implementation look correct.
 *   2. It reads back *through the surface*, i.e. the content image, after a
 *      damage-scoped pass, and asserts the untouched region still holds the
 *      complete frame. A pass that wrote its damage rect and preserved nothing
 *      leaves undefined bytes there.
 *   3. It exercises more frames than there are images in the rotation, twice, so
 *      a scheme that only recovers on first use diverges in steady state and is
 *      caught by the second half of each band.
 *
 * The two bands are also deliberately far apart, so the union of their bounding
 * box covers the whole surface: an implementation that collapses the damage set
 * to one renderArea overwrites the middle band with garbage.
 */
#include "gfx_test.h"
#include "optics_test.h"
#include <optics/gfx.h>
#include <optics/gfx/canvas_helpers.h>
#include <optics/gfx/vulkan.h>

#include <stdlib.h>
#include <string.h>

#define W 64u
#define H 64u
#define BYTES (W * H * 4u)
/* Three horizontal bands: top, middle, bottom. Top and bottom are damaged; the
 * middle is what a bounding-box collapse destroys. */
#define BAND_H (H / 3u)
#define TOP_Y 0u
#define BOT_Y (H - BAND_H)

static const uint8_t *px_at(const uint8_t *px, uint32_t x, uint32_t y) {
    return px + (y * W + x) * 4u;
}

static bool near_ch(uint8_t got, int want, int tol) {
    int d = (int)got - want;
    return d >= -tol && d <= tol;
}

static bool is_green(const uint8_t *p) {
    return near_ch(p[0], 0, 3) && near_ch(p[1], 255, 3) && near_ch(p[2], 0, 3) && p[3] > 250;
}
static bool is_red(const uint8_t *p) {
    return near_ch(p[0], 255, 3) && near_ch(p[1], 0, 3) && near_ch(p[2], 0, 3) && p[3] > 250;
}

int main(void) {
    optics_gfx_device *d = optics_gfx_test_make_headless_device();
    if (!d) {
        fprintf(stderr, "test_partial_paint: no Vulkan device; skipping\n");
        OT_SKIP("no Vulkan device");
    }

    optics_gfx_surface *s = nullptr;
    {
        optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
        sd.width = W;
        sd.height = H;
        OT_EXPECT(optics_gfx_surface_create(d, &sd, &s) == OPTICS_GFX_OK);
        OT_EXPECT(s != nullptr);
    }

    optics_gfx_canvas *canvas = nullptr;
    {
        optics_gfx_canvas_desc cd = OPTICS_GFX_CANVAS_DESC_INIT;
        cd.surface = s;
        OT_EXPECT(optics_gfx_canvas_create(&cd, &canvas) == OPTICS_GFX_OK);
    }

    static uint8_t px[BYTES];
    const optics_gfx_color green = optics_gfx_color_rgba(0, 255, 0, 255);
    const optics_gfx_color red = optics_gfx_color_rgba(255, 0, 0, 255);

    optics_gfx_surface_info info;
    optics_gfx_surface_get_info(s, &info);

    /* Frame 1 of a pair: a full-extent green pass. Nothing is pre-filled — the
     * first image in the rotation has never held anything. */
    optics_gfx_frame *f = nullptr;
    OT_EXPECT(optics_gfx_surface_begin_frame(s, nullptr, &f) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_canvas_begin(canvas, &(optics_gfx_canvas_pass_desc){
                                                  .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                  .frame = f,
                                                  .clear_color = &green,
                                              }) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_frame_submit(f) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_frame_present(f) == OPTICS_GFX_OK);

    memset(px, 0xCD, BYTES);
    OT_EXPECT(optics_gfx_surface_read_pixels(s, px, BYTES) == OPTICS_GFX_OK);
    OT_EXPECT(is_green(px_at(px, W / 2, H / 2)));
    OT_EXPECT(is_green(px_at(px, W - 1, H - 1)));

    /* Now drive more frames than the rotation has images, twice over, so the
     * second half of the loop necessarily reacquires an image that was already
     * patched once. Every frame is damage-scoped to the two outer bands; the
     * middle band must still be green on *every* image the compositor could
     * display. */
    const optics_gfx_rect bands[2] = {
        {0, (float)TOP_Y, (float)W, (float)BAND_H},
        {0, (float)BOT_Y, (float)W, (float)BAND_H},
    };
    const uint32_t frames = (info.image_count + 1u) * 2u;
    for (uint32_t i = 0; i < frames; ++i) {
        /* Alternate the outer bands' colour so a stale image is unmistakable:
         * even iterations paint red, odd paint green. */
        const optics_gfx_color c = (i & 1u) ? green : red;
        OT_EXPECT(optics_gfx_surface_begin_frame(s, nullptr, &f) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_canvas_begin(canvas, &(optics_gfx_canvas_pass_desc){
                                                      .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                      .frame = f,
                                                      .clear_color = &c,
                                                      .damage =
                                                          (optics_gfx_damage){
                                                              .rects = bands,
                                                              .count = 2,
                                                          },
                                                  }) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_submit(f) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_present(f) == OPTICS_GFX_OK);

        /* Read back through the surface: the content image is the complete
         * frame, so the damage-scoped pass must have left the middle band
         * exactly as the previous frame did. */
        memset(px, 0xCD, BYTES);
        OT_EXPECT(optics_gfx_surface_read_pixels(s, px, BYTES) == OPTICS_GFX_OK);
        const bool outer_is_green = (i & 1u) != 0;
        const uint8_t *band_px = px_at(px, W / 2, TOP_Y + BAND_H / 2);
        const uint8_t *mid_px = px_at(px, W / 2, H / 2);
        OT_EXPECT(outer_is_green ? is_green(band_px) : is_red(band_px));
        /* The preserved band: on the very first iteration it is green from the
         * full pass above; afterwards it holds whatever the preceding iteration
         * left, which is never 0xCD. The essential assertion is that it is *a
         * defined frame pixel*, i.e. the pass did not overwrite it from an
         * unseeded intermediate. */
        OT_EXPECT(!(mid_px[0] == 0xCD && mid_px[1] == 0xCD && mid_px[2] == 0xCD));
        OT_EXPECT(mid_px[0] > 250 || mid_px[1] > 250);
    }

    /* Two disjoint damage rects must not be collapsed: dispatch a single pass
     * whose bands are separated by an untouched middle, then verify that the
     * middle kept its previous colour rather than being overwritten with the
     * new one. This is the assertion a renderArea-collapse fails. */
    OT_EXPECT(optics_gfx_surface_begin_frame(s, nullptr, &f) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_canvas_begin(canvas,
                                      &(optics_gfx_canvas_pass_desc){
                                          .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                          .frame = f,
                                          .clear_color = &green,
                                          .damage = (optics_gfx_damage){.rects = bands, .count = 2},
                                      }) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_frame_submit(f) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_frame_present(f) == OPTICS_GFX_OK);

    memset(px, 0xCD, BYTES);
    OT_EXPECT(optics_gfx_surface_read_pixels(s, px, BYTES) == OPTICS_GFX_OK);
    OT_EXPECT(is_green(px_at(px, W / 2, TOP_Y + 1)));
    OT_EXPECT(is_green(px_at(px, W / 2, H - 2)));
    /* The gap between the two bands is untouched by this pass — and by the
     * green full-extent pass at the top of this test, so it is green. Anything
     * else means the two rects became one box and the gap was written. */
    OT_EXPECT(is_green(px_at(px, W / 2, H / 2)));

    /* The damage scope is a description borrowed only for the
     * `optics_gfx_canvas_begin` call. A caller (the Rust binding's
     * `CanvasPassOptions`, in production) routinely owns the rectangle list in
     * a temporary container that is gone before the pass ends. Reusing the
     * caller's array immediately after begin therefore must not change the
     * active scope: the pass has to own a copy.
     *
     * This is not a theoretical lifetime nicety. When the pointer dangled, the
     * end-of-pass encode resolved a garbage or out-of-bounds scope, emitted
     * zero output blits, and left the previous frame's pixels (an old window,
     * its shadow, a tooltip) on screen indefinitely. */
    {
        /* Fill every image in the rotation first: the scoped pass below writes
         * only its damaged band, so the slot it acquires must already hold a
         * complete green frame outside that band. */
        for (uint32_t i = 0; i < info.image_count; ++i) {
            OT_EXPECT(optics_gfx_surface_begin_frame(s, nullptr, &f) == OPTICS_GFX_OK);
            OT_EXPECT(optics_gfx_canvas_begin(canvas, &(optics_gfx_canvas_pass_desc){
                                                          .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                          .frame = f,
                                                          .clear_color = &green,
                                                      }) == OPTICS_GFX_OK);
            OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
            OT_EXPECT(optics_gfx_frame_submit(f) == OPTICS_GFX_OK);
            OT_EXPECT(optics_gfx_frame_present(f) == OPTICS_GFX_OK);
        }

        optics_gfx_rect *scoped = malloc(sizeof(*scoped));
        OT_EXPECT(scoped != nullptr);
        if (scoped) {
            *scoped = (optics_gfx_rect){0, (float)TOP_Y, (float)W, (float)BAND_H};
            OT_EXPECT(optics_gfx_surface_begin_frame(s, nullptr, &f) == OPTICS_GFX_OK);
            OT_EXPECT(optics_gfx_canvas_begin(canvas, &(optics_gfx_canvas_pass_desc){
                                                          .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                          .frame = f,
                                                          .clear_color = &red,
                                                          .damage =
                                                              (optics_gfx_damage){
                                                                  .rects = scoped,
                                                                  .count = 1,
                                                              },
                                                      }) == OPTICS_GFX_OK);
            /* The caller is free to reuse its array as soon as begin returns. */
            *scoped = (optics_gfx_rect){0, (float)BOT_Y, (float)W, (float)BAND_H};
            free(scoped);
            optics_gfx_canvas_fill_rect_color(canvas, (optics_gfx_rect){0, 0, (float)W, (float)H},
                                              optics_gfx_color_rgba(0, 0, 255, 255));
            OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
            OT_EXPECT(optics_gfx_frame_submit(f) == OPTICS_GFX_OK);
            OT_EXPECT(optics_gfx_frame_present(f) == OPTICS_GFX_OK);

            memset(px, 0xCD, BYTES);
            OT_EXPECT(optics_gfx_surface_read_pixels(s, px, BYTES) == OPTICS_GFX_OK);
            const uint8_t *top = px_at(px, W / 2, TOP_Y + BAND_H / 2);
            const uint8_t *mid = px_at(px, W / 2, H / 2);
            const uint8_t *bottom = px_at(px, W / 2, BOT_Y + BAND_H / 2);
            OT_EXPECT(top[2] > 250 && top[0] < 5);
            OT_EXPECT(is_green(mid));
            OT_EXPECT(is_green(bottom));
        }
    }

    /* Full-extent draws inside a disjoint multi-rect damage pass must replay
     * once per intersecting disjoint band rather than shading the untouched gap
     * between them, while per-area clear and alpha blending stay exact on both
     * bands and leave the middle band untouched. */
    {
        for (uint32_t i = 0; i < info.image_count; ++i) {
            OT_EXPECT(optics_gfx_surface_begin_frame(s, nullptr, &f) == OPTICS_GFX_OK);
            OT_EXPECT(optics_gfx_canvas_begin(canvas, &(optics_gfx_canvas_pass_desc){
                                                          .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                          .frame = f,
                                                          .clear_color = &green,
                                                      }) == OPTICS_GFX_OK);
            OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
            OT_EXPECT(optics_gfx_frame_submit(f) == OPTICS_GFX_OK);
            OT_EXPECT(optics_gfx_frame_present(f) == OPTICS_GFX_OK);
        }

        const optics_gfx_color black = optics_gfx_color_rgba(0, 0, 0, 255);
        const optics_gfx_color half_blue = optics_gfx_color_rgba(0, 0, 255, 128);
        const uint64_t draws_before = optics_gfx_canvas_recorded_draws(canvas);
        OT_EXPECT(optics_gfx_surface_begin_frame(s, nullptr, &f) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_canvas_begin(
                      canvas, &(optics_gfx_canvas_pass_desc){
                                  .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                  .frame = f,
                                  .clear_color = &black,
                                  .damage = (optics_gfx_damage){.rects = bands, .count = 2},
                              }) == OPTICS_GFX_OK);
        /* One full-surface semi-transparent draw straddles both disjoint bands:
         * splitting across pairwise-disjoint bands emits 2 scissored main draws
         * (plus 2 encode blits = 4) and never double-blends any pixel. */
        optics_gfx_canvas_fill_rect_color(canvas, (optics_gfx_rect){0, 0, (float)W, (float)H},
                                          half_blue);
        OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_submit(f) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_present(f) == OPTICS_GFX_OK);

        OT_EXPECT(optics_gfx_canvas_recorded_draws(canvas) - draws_before == 4);
        memset(px, 0xCD, BYTES);
        OT_EXPECT(optics_gfx_surface_read_pixels(s, px, BYTES) == OPTICS_GFX_OK);
        const uint8_t *top = px_at(px, W / 2, TOP_Y + BAND_H / 2);
        const uint8_t *mid = px_at(px, W / 2, H / 2);
        const uint8_t *bottom = px_at(px, W / 2, BOT_Y + BAND_H / 2);
        /* Linear-space 50% blue over black encodes around sRGB ~188; verify
         * both bands match each other and neither was double-blended or missed. */
        OT_EXPECT(top[0] < 5 && top[1] < 5 && top[2] > 160 && top[2] < 210 && top[3] > 250);
        OT_EXPECT(near_ch(bottom[0], top[0], 2) && near_ch(bottom[1], top[1], 2) &&
                  near_ch(bottom[2], top[2], 2) && bottom[3] > 250);
        OT_EXPECT(is_green(mid));

        /* A draw clipped to a single band inside the same two-band pass must
         * not be duplicated onto the other band: 1 main draw + 2 encode blits. */
        const uint64_t clip_draws_before = optics_gfx_canvas_recorded_draws(canvas);
        OT_EXPECT(optics_gfx_surface_begin_frame(s, nullptr, &f) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_canvas_begin(
                      canvas, &(optics_gfx_canvas_pass_desc){
                                  .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                  .frame = f,
                                  .clear_color = &black,
                                  .damage = (optics_gfx_damage){.rects = bands, .count = 2},
                              }) == OPTICS_GFX_OK);
        optics_gfx_canvas_save(canvas);
        optics_gfx_canvas_clip_rect(canvas, bands[0]);
        optics_gfx_canvas_fill_rect_color(canvas, (optics_gfx_rect){0, 0, (float)W, (float)H}, red);
        optics_gfx_canvas_restore(canvas);
        OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_submit(f) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_present(f) == OPTICS_GFX_OK);

        OT_EXPECT(optics_gfx_canvas_recorded_draws(canvas) - clip_draws_before == 3);
        memset(px, 0xCD, BYTES);
        OT_EXPECT(optics_gfx_surface_read_pixels(s, px, BYTES) == OPTICS_GFX_OK);
        OT_EXPECT(is_red(px_at(px, W / 2, TOP_Y + BAND_H / 2)));
        OT_EXPECT(is_green(px_at(px, W / 2, H / 2)));
        const uint8_t *bot_black = px_at(px, W / 2, BOT_Y + BAND_H / 2);
        OT_EXPECT(bot_black[0] < 5 && bot_black[1] < 5 && bot_black[2] < 5 && bot_black[3] > 250);

        /* save_layer / restore_layer inside a per-area-cleared disjoint pass
         * preserves cleared pixels on resume and leaves the middle gap alone. */
        OT_EXPECT(optics_gfx_surface_begin_frame(s, nullptr, &f) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_canvas_begin(
                      canvas, &(optics_gfx_canvas_pass_desc){
                                  .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                  .frame = f,
                                  .clear_color = &red,
                                  .damage = (optics_gfx_damage){.rects = bands, .count = 2},
                              }) == OPTICS_GFX_OK);
        optics_gfx_rect layer_bounds = {0, 0, (float)W, (float)H};
        optics_gfx_canvas_save_layer(
            canvas, &(optics_gfx_canvas_save_layer_opts){.bounds = &layer_bounds, .opacity = 0.5f});
        optics_gfx_canvas_fill_rect_color(canvas, bands[0], optics_gfx_color_rgba(0, 0, 255, 255));
        optics_gfx_canvas_restore(canvas);
        OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_submit(f) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_present(f) == OPTICS_GFX_OK);

        memset(px, 0xCD, BYTES);
        OT_EXPECT(optics_gfx_surface_read_pixels(s, px, BYTES) == OPTICS_GFX_OK);
        const uint8_t *top_blend = px_at(px, W / 2, TOP_Y + BAND_H / 2);
        OT_EXPECT(top_blend[0] > 160 && top_blend[1] < 5 && top_blend[2] > 160 &&
                  top_blend[3] > 250);
        OT_EXPECT(is_green(px_at(px, W / 2, H / 2)));
        OT_EXPECT(is_red(px_at(px, W / 2, BOT_Y + BAND_H / 2)));
    }

    /* Far-apart damage regions (like a centered window and a bottom dock) must
     * update cleanly across both CLEAR and LOAD passes without disturbing the
     * wide untouched gap between them. */
    {
        const uint32_t lw = 256u, lh = 512u;
        const size_t lbytes = (size_t)lw * lh * 4u;
        uint8_t *lpx = malloc(lbytes);
        OT_EXPECT(lpx != nullptr);

        optics_gfx_surface *ls = nullptr;
        optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
        sd.width = lw;
        sd.height = lh;
        OT_EXPECT(optics_gfx_surface_create(d, &sd, &ls) == OPTICS_GFX_OK);

        optics_gfx_canvas *lcanvas = nullptr;
        optics_gfx_canvas_desc cd = OPTICS_GFX_CANVAS_DESC_INIT;
        cd.surface = ls;
        OT_EXPECT(optics_gfx_canvas_create(&cd, &lcanvas) == OPTICS_GFX_OK);

        optics_gfx_surface_info linfo;
        optics_gfx_surface_get_info(ls, &linfo);
        for (uint32_t i = 0; i < linfo.image_count; ++i) {
            OT_EXPECT(optics_gfx_surface_begin_frame(ls, nullptr, &f) == OPTICS_GFX_OK);
            OT_EXPECT(optics_gfx_canvas_begin(lcanvas, &(optics_gfx_canvas_pass_desc){
                                                           .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                           .frame = f,
                                                           .clear_color = &green,
                                                       }) == OPTICS_GFX_OK);
            OT_EXPECT(optics_gfx_canvas_end(lcanvas) == OPTICS_GFX_OK);
            OT_EXPECT(optics_gfx_frame_submit(f) == OPTICS_GFX_OK);
            OT_EXPECT(optics_gfx_frame_present(f) == OPTICS_GFX_OK);
        }

        const optics_gfx_rect far_bands[2] = {
            {32.0f, 16.0f, 192.0f, 32.0f},
            {32.0f, 448.0f, 192.0f, 32.0f},
        };
        const optics_gfx_color black = optics_gfx_color_rgba(0, 0, 0, 255);
        const optics_gfx_color half_blue = optics_gfx_color_rgba(0, 0, 255, 128);
        /* 1. CLEAR pass across two tile-separated clusters. */
        OT_EXPECT(optics_gfx_surface_begin_frame(ls, nullptr, &f) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_canvas_begin(
                      lcanvas, &(optics_gfx_canvas_pass_desc){
                                   .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                   .frame = f,
                                   .clear_color = &black,
                                   .damage = (optics_gfx_damage){.rects = far_bands, .count = 2},
                               }) == OPTICS_GFX_OK);
        optics_gfx_canvas_fill_rect_color(lcanvas, (optics_gfx_rect){0, 0, (float)lw, (float)lh},
                                          half_blue);
        OT_EXPECT(optics_gfx_canvas_end(lcanvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_submit(f) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_present(f) == OPTICS_GFX_OK);

        OT_EXPECT(optics_gfx_surface_read_pixels(ls, lpx, lbytes) == OPTICS_GFX_OK);
        const uint8_t *ltop = lpx + (32u * lw + 128u) * 4u;
        const uint8_t *lmid = lpx + (256u * lw + 128u) * 4u;
        const uint8_t *lbot = lpx + (464u * lw + 128u) * 4u;
        OT_EXPECT(ltop[0] < 5 && ltop[1] < 5 && ltop[2] > 160 && ltop[2] < 210 && ltop[3] > 250);
        OT_EXPECT(near_ch(lbot[0], ltop[0], 2) && near_ch(lbot[1], ltop[1], 2) &&
                  near_ch(lbot[2], ltop[2], 2) && lbot[3] > 250);
        OT_EXPECT(is_green(lmid));

        /* 2. LOAD pass (no clear) across the same two tile-separated clusters:
         * overlays a semi-transparent red rect on the top band only while
         * preserving the decoded bottom band and untouched middle gap. */
        OT_EXPECT(optics_gfx_surface_begin_frame(ls, nullptr, &f) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_canvas_begin(
                      lcanvas, &(optics_gfx_canvas_pass_desc){
                                   .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                   .frame = f,
                                   .clear_color = nullptr,
                                   .damage = (optics_gfx_damage){.rects = far_bands, .count = 2},
                               }) == OPTICS_GFX_OK);
        optics_gfx_canvas_fill_rect_color(lcanvas, far_bands[0],
                                          optics_gfx_color_rgba(255, 0, 0, 128));
        OT_EXPECT(optics_gfx_canvas_end(lcanvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_submit(f) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_present(f) == OPTICS_GFX_OK);

        OT_EXPECT(optics_gfx_surface_read_pixels(ls, lpx, lbytes) == OPTICS_GFX_OK);
        ltop = lpx + (32u * lw + 128u) * 4u;
        lmid = lpx + (256u * lw + 128u) * 4u;
        lbot = lpx + (464u * lw + 128u) * 4u;
        OT_EXPECT(ltop[0] > 160 && ltop[1] < 5 && ltop[2] > 110 && ltop[3] > 250);
        OT_EXPECT(lbot[0] < 5 && lbot[1] < 5 && lbot[2] > 160 && lbot[2] < 210 && lbot[3] > 250);
        OT_EXPECT(is_green(lmid));

        /* 3. Overlapping rectangles confined to one quadrant that overflow
         * OPTICS_GFX_DAMAGE_CAPACITY during disjoint splitting must degrade
         * consistently across renderArea, draw scissor, and output encode so
         * the full surface receives the clear and draw with zero garbage. */
        optics_gfx_rect dense[OPTICS_GFX_DAMAGE_CAPACITY];
        for (uint32_t i = 0; i < OPTICS_GFX_DAMAGE_CAPACITY; ++i) {
            /* Nested/staircase overlapping rectangles inside the top-left
             * quadrant quickly exceed 64 disjoint fragments when split. */
            dense[i] = (optics_gfx_rect){(float)(i * 2u), (float)(i * 2u), 32.0f, 32.0f};
        }
        OT_EXPECT(optics_gfx_surface_begin_frame(ls, nullptr, &f) == OPTICS_GFX_OK);
        OT_EXPECT(
            optics_gfx_canvas_begin(
                lcanvas, &(optics_gfx_canvas_pass_desc){
                             .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                             .frame = f,
                             .clear_color = &red,
                             .damage = (optics_gfx_damage){.rects = dense,
                                                           .count = OPTICS_GFX_DAMAGE_CAPACITY},
                         }) == OPTICS_GFX_OK);
        optics_gfx_canvas_fill_rect_color(lcanvas, (optics_gfx_rect){0, 0, (float)lw, (float)lh},
                                          optics_gfx_color_rgba(0, 0, 255, 255));
        OT_EXPECT(optics_gfx_canvas_end(lcanvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_submit(f) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_present(f) == OPTICS_GFX_OK);

        OT_EXPECT(optics_gfx_surface_read_pixels(ls, lpx, lbytes) == OPTICS_GFX_OK);
        const uint8_t *quad_tl = lpx + (8u * lw + 8u) * 4u;
        const uint8_t *quad_br = lpx + ((lh - 8u) * lw + (lw - 8u)) * 4u;
        OT_EXPECT(quad_tl[0] < 5 && quad_tl[1] < 5 && quad_tl[2] > 250 && quad_tl[3] > 250);
        OT_EXPECT(quad_br[0] < 5 && quad_br[1] < 5 && quad_br[2] > 250 && quad_br[3] > 250);

        optics_gfx_canvas_release(lcanvas);
        optics_gfx_surface_release(ls);
        free(lpx);
    }

    optics_gfx_canvas_release(canvas);
    optics_gfx_surface_release(s);
    optics_gfx_device_release(d);
    return OT_REPORT();
}
