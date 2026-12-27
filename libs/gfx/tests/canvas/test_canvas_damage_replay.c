/* Replay the same list twice and check the exact damage boundary on a CPU canvas. */
#include "optics_test.h"

#include <optics/gfx.h>
#include <optics/gfx/canvas_cpu.h>
#include <string.h>

int main(void) {
    enum : uint32_t { W = 256, H = 256 };

    optics_gfx_encoder *enc = nullptr;
    OT_REQUIRE(optics_gfx_encoder_create(&(optics_gfx_encoder_desc){}, &enc) == OPTICS_GFX_OK);
    for (uint32_t i = 0; i < 200; i++) {
        const float x = (float)((i * 19u) % (W - 24u));
        const float y = (float)((i * 31u) % (H - 24u));
        const optics_gfx_color c =
            optics_gfx_color_rgba((uint8_t)(40u + (i % 180u)), (uint8_t)(80u + ((i * 3u) % 140u)),
                                  (uint8_t)(120u + ((i * 7u) % 120u)), 255);
        const optics_gfx_geometry geom = {
            .kind = OPTICS_GFX_GEOM_RECT,
            .rect = {.rect = {x, y, 20.0f, 16.0f}},
        };
        const optics_gfx_brush brush = {
            .kind = OPTICS_GFX_BRUSH_SOLID,
            .opacity = 1.0f,
            .solid = {.color = c},
        };
        optics_gfx_encoder_draw_geometry(
            enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &geom, .brush = &brush});
    }
    optics_gfx_display_list *dl = nullptr;
    OT_REQUIRE(optics_gfx_encoder_finish(enc, &dl) == OPTICS_GFX_OK);
    OT_REQUIRE(dl != nullptr);
    optics_gfx_encoder_destroy(enc);

    const optics_gfx_color bg = optics_gfx_color_rgba(18, 22, 28, 255);
    optics_gfx_canvas *ca = nullptr;
    optics_gfx_canvas *cb = nullptr;
    OT_REQUIRE(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .width = W,
                                                           .height = H},
                                 &ca) == OPTICS_GFX_OK);
    OT_REQUIRE(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .width = W,
                                                           .height = H},
                                 &cb) == OPTICS_GFX_OK);

    OT_REQUIRE(optics_gfx_canvas_begin(
                   ca, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                      .clear_color = &bg}) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_canvas_submit_display_list(
                   ca, &(optics_gfx_canvas_submit_display_list_opts){.list = dl}) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_canvas_end(ca) == OPTICS_GFX_OK);

    OT_REQUIRE(optics_gfx_canvas_begin(
                   cb, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                      .clear_color = &bg}) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_canvas_submit_display_list(
                   cb, &(optics_gfx_canvas_submit_display_list_opts){.list = dl}) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_canvas_end(cb) == OPTICS_GFX_OK);

    uint32_t wa = 0, ha = 0, stride_a = 0;
    uint32_t wb = 0, hb = 0, stride_b = 0;
    const uint8_t *px_a = optics_gfx_canvas_read_pixels(ca, &wa, &ha, &stride_a);
    const uint8_t *px_b = optics_gfx_canvas_read_pixels(cb, &wb, &hb, &stride_b);
    OT_REQUIRE(px_a != nullptr && px_b != nullptr);
    OT_EXPECT(wa == W && ha == H && wb == W && hb == H && stride_a == stride_b);
    OT_EXPECT_MEM_EQ(px_a, px_b, (size_t)H * stride_a);

    /* Partial damage pass: paint bright white everywhere, clipped to [32, 32, 64, 64].
     * Pixels outside the damage rect must remain byte-for-byte untouched. */
    const optics_gfx_rect dmg = {32.0f, 32.0f, 64.0f, 64.0f};
    const optics_gfx_color white = optics_gfx_color_rgba(255, 255, 255, 255);
    OT_REQUIRE(optics_gfx_canvas_begin(
                   cb, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                      .clear_color = &white,
                                                      .damage = {.rects = &dmg, .count = 1}}) ==
               OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_canvas_end(cb) == OPTICS_GFX_OK);

    px_a = optics_gfx_canvas_read_pixels(ca, &wa, &ha, &stride_a);
    px_b = optics_gfx_canvas_read_pixels(cb, &wb, &hb, &stride_b);
    size_t changed_inside = 0;
    size_t changed_outside = 0;
    for (uint32_t y = 0; y < H; y++) {
        for (uint32_t x = 0; x < W; x++) {
            const size_t off = (size_t)y * stride_a + (size_t)x * 4u;
            const bool diff = memcmp(px_a + off, px_b + off, 4u) != 0;
            const bool inside = (x >= 32u && x < 96u && y >= 32u && y < 96u);
            if (diff && inside)
                changed_inside++;
            else if (diff && !inside)
                changed_outside++;
        }
    }
    OT_EXPECT(changed_inside == 64u * 64u);
    OT_EXPECT(changed_outside == 0u);

    optics_gfx_canvas_release(cb);
    optics_gfx_canvas_release(ca);
    optics_gfx_display_list_release(dl);
    return OT_REPORT();
}
