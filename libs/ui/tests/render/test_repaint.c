/* test_repaint.c — optics_ui_frame_needs_repaint: damage-driven repaint query. */

#include "optics_test.h"
#include "ui_test.h"
#include <optics/gfx/canvas_cpu.h>
#include <optics/ui.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

static const optics_ui_input IN0 = {.display_size = {400, 200}, .dt_seconds = 0.016f};

/* Roomier surface for the removed-subtree tests: a departed band must sit in a
 * region no surviving widget happens to overlap. */
static const optics_ui_input WIDE_IN = {.display_size = {900, 400}, .dt_seconds = 0.016f};

/* Two placed bands at opposite edges: the shape of a status strip plus a dock.
 * Their union is the whole viewport, which is why they must stay separate. */
static const optics_ui_place_opts TOP_BAND = {
    .band = OPTICS_UI_BAND_CHROME,
    .mode = OPTICS_UI_PLACE_EXACT,
    .rect = {0, 0, 400, 24},
    .layout = {.box = {.id = "top-band", .min_width = 400, .min_height = 24},
               .padding = {2, 2, 2, 2}}};

static const optics_ui_place_opts BOTTOM_BAND = {
    .band = OPTICS_UI_BAND_CHROME,
    .mode = OPTICS_UI_PLACE_EXACT,
    .rect = {0, 160, 400, 40},
    .layout = {.box = {.id = "bottom-band", .min_width = 400, .min_height = 40},
               .padding = {2, 2, 2, 2}}};

static void build_frame(optics_ui *ui, float value) {
    char val_str[32];
    snprintf(val_str, sizeof val_str, "val=%.2f", (double)value);
    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "status"});
    optics_ui_label(ui, &(optics_ui_label_opts){.text = val_str, .box = {.id = "val_node"}});
    optics_ui_test_end(ui);
}

static void render_frame(optics_ui *ui, optics_gfx_canvas *canvas) {
    optics_gfx_color clear = optics_gfx_color_rgba(0, 0, 0, 255);
    OT_EXPECT(optics_gfx_canvas_begin(
                  canvas, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                         .clear_color = &clear}) == OPTICS_GFX_OK);
    OT_EXPECT(optics_ui_test_snapshot_render(ui, canvas) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
}

static bool rect_covers(optics_gfx_rect outer, optics_gfx_rect inner) {
    return outer.x <= inner.x && outer.y <= inner.y && outer.x + outer.w >= inner.x + inner.w &&
           outer.y + outer.h >= inner.y + inner.h;
}

/* The frame's damage list, via the public count-then-fill contract. Returns a
 * buffer with static lifetime so callers can inspect it after the helper. */
static const optics_gfx_rect *damage_rects(const optics_ui *ui, uint32_t *count) {
    static optics_gfx_rect buffer[OPTICS_UI_DAMAGE_RECTS_CAPACITY];
    *count = optics_ui_damage_rects(ui, &(optics_ui_damage_opts){
                                            .rects = buffer,
                                            .capacity = OPTICS_UI_DAMAGE_RECTS_CAPACITY,
                                        });
    return buffer;
}

static void test_null_safety(void) {
    OT_EXPECT(!optics_ui_frame_needs_repaint(nullptr));
}

static void test_first_frames_repaint_then_settle(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 400,
                                                           .height = 200},
                                 &canvas) == OPTICS_GFX_OK);

    build_frame(ui, 0.5f);
    OT_EXPECT(optics_ui_frame_needs_repaint(ui));
    render_frame(ui, canvas);

    build_frame(ui, 0.5f);
    render_frame(ui, canvas);
    build_frame(ui, 0.5f);
    OT_EXPECT(!optics_ui_frame_needs_repaint(ui));

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

static void test_leaf_change_repaints(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 400,
                                                           .height = 200},
                                 &canvas) == OPTICS_GFX_OK);

    build_frame(ui, 0.5f);
    render_frame(ui, canvas);
    build_frame(ui, 0.5f);
    OT_EXPECT(!optics_ui_frame_needs_repaint(ui));
    render_frame(ui, canvas);

    /* Same widget id, new value: the draw list changes. */
    build_frame(ui, 0.75f);
    OT_EXPECT(optics_ui_frame_needs_repaint(ui));

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

static void test_place_open_close_repaints(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 400,
                                                           .height = 200},
                                 &canvas) == OPTICS_GFX_OK);

    const optics_ui_place_opts popup = {
        .band = OPTICS_UI_BAND_POPUP,
        .mode = OPTICS_UI_PLACE_ANCHORED,
        .rect = {10, 10, 50, 20},
        .transient = true,
        .layout = {.box = {.id = "menu", .min_width = 80}, .padding = optics_ui_insets_all(4)}};

    build_frame(ui, 0.5f);
    render_frame(ui, canvas);
    build_frame(ui, 0.5f);
    OT_EXPECT(!optics_ui_frame_needs_repaint(ui));
    render_frame(ui, canvas);

    /* Open a transient popup: the tree's child set changes */
    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "status"});
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "val=0.50", .box = {.id = "val_node"}});
    optics_ui_place_open(ui, "menu");
    if (optics_ui_place_begin(ui, &popup)) {
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "item"});
        optics_ui_place_end(ui);
    }
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_frame_needs_repaint(ui));
    render_frame(ui, canvas);

    /* Let the popup settle */
    for (int i = 0; i < 3; i++) {
        optics_ui_begin(ui, &IN0);
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "status"});
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "val=0.50", .box = {.id = "val_node"}});
        if (optics_ui_place_begin(ui, &popup)) {
            optics_ui_label(ui, &(optics_ui_label_opts){.text = "item"});
            optics_ui_place_end(ui);
        }
        optics_ui_test_end(ui);
        render_frame(ui, canvas);
    }
    OT_EXPECT(!optics_ui_frame_needs_repaint(ui));

    /* Close it: the popup's pixels must be erased. */
    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "status"});
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "val=0.50", .box = {.id = "val_node"}});
    optics_ui_place_close(ui, "menu");
    if (optics_ui_place_begin(ui, &popup)) {
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "item"});
        optics_ui_place_end(ui);
    }
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_frame_needs_repaint(ui));

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

static void test_damage_rect_bounds(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 400,
                                                           .height = 200},
                                 &canvas) == OPTICS_GFX_OK);

    /* Before anything is built there is nothing to describe. */
    uint32_t count = 0;
    OT_EXPECT(damage_rects(ui, &count) == nullptr || count == 0);
    OT_EXPECT(optics_ui_damage_rects(ui, &(optics_ui_damage_opts){}) == 0);

    build_frame(ui, 0.5f);
    OT_EXPECT(optics_ui_frame_needs_repaint(ui));
    const optics_gfx_rect *first = damage_rects(ui, &count);
    OT_EXPECT(count > 0);
    OT_EXPECT(first[0].w > 0.0f && first[0].h > 0.0f);
    render_frame(ui, canvas);

    build_frame(ui, 0.5f);
    render_frame(ui, canvas);
    build_frame(ui, 0.5f);
    OT_EXPECT(!optics_ui_frame_needs_repaint(ui));
    OT_EXPECT(optics_ui_damage_rects(ui, &(optics_ui_damage_opts){}) == 0);
    render_frame(ui, canvas);

    /* Mutate leaf: every reported region must be inside the viewport. */
    build_frame(ui, 1.25f);
    OT_EXPECT(optics_ui_frame_needs_repaint(ui));
    const optics_gfx_rect *dirty = damage_rects(ui, &count);
    OT_EXPECT(count > 0);
    for (uint32_t i = 0; i < count; i++) {
        OT_EXPECT(dirty[i].w > 0.0f && dirty[i].h > 0.0f);
        OT_EXPECT(dirty[i].x >= 0.0f && dirty[i].y >= 0.0f);
        OT_EXPECT(dirty[i].x + dirty[i].w <= 400.0f);
        OT_EXPECT(dirty[i].y + dirty[i].h <= 200.0f);
    }

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

static void test_placed_band_damage_rect_bounds(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 1920,
                                                           .height = 1080},
                                 &canvas) == OPTICS_GFX_OK);

    const optics_ui_place_opts chrome = {
        .band = OPTICS_UI_BAND_CHROME,
        .mode = OPTICS_UI_PLACE_ANCHORED,
        .rect = {0, 950, 500, 60},
        .layout = {.box = {.id = "dock", .min_width = 500, .min_height = 60},
                   .padding = optics_ui_insets_all(4)}};

    /* Build first frame and settle */
    optics_ui_begin(ui, &IN0);
    if (optics_ui_place_begin(ui, &chrome)) {
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "item"});
        optics_ui_place_end(ui);
    }
    optics_ui_test_end(ui);
    render_frame(ui, canvas);

    for (int i = 0; i < 3; i++) {
        optics_ui_begin(ui, &IN0);
        if (optics_ui_place_begin(ui, &chrome)) {
            optics_ui_label(ui, &(optics_ui_label_opts){.text = "item"});
            optics_ui_place_end(ui);
        }
        optics_ui_test_end(ui);
        render_frame(ui, canvas);
    }
    OT_EXPECT(!optics_ui_frame_needs_repaint(ui));

    /* Mutate the placed chrome node label */
    optics_ui_begin(ui, &IN0);
    if (optics_ui_place_begin(ui, &chrome)) {
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "modified"});
        optics_ui_place_end(ui);
    }
    optics_ui_test_end(ui);

    OT_EXPECT(optics_ui_frame_needs_repaint(ui));
    uint32_t count = 0;
    const optics_gfx_rect *rects = damage_rects(ui, &count);
    OT_EXPECT(count == 1);
    OT_EXPECT(rects[0].w > 0.0f && rects[0].h > 0.0f);
    /* Damage must stay inside the placed chrome band, NOT the full screen
     * (400x200). The band resolves to y = 140 after the ANCHORED flip and the
     * viewport clamp; the label that changed paints inside it. */
    OT_EXPECT(rects[0].w <= 400.0f);
    OT_EXPECT(rects[0].h <= 60.0f);
    OT_EXPECT(rects[0].y >= 140.0f);
    OT_EXPECT(rects[0].y + rects[0].h <= 200.0f);

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

/* A frame may change several unrelated regions at once. Collapsing them into one
 * bounding box is what makes a status tick and a dock spring re-composite the
 * whole output, so the list must stay disjoint (ADR-0123). */
static void test_disjoint_bands_stay_disjoint(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 400,
                                                           .height = 200},
                                 &canvas) == OPTICS_GFX_OK);

    uint32_t count = 0;

    for (int i = 0; i < 4; i++) {
        optics_ui_begin(ui, &IN0);
        if (optics_ui_place_begin(ui, &TOP_BAND)) {
            optics_ui_label(ui, &(optics_ui_label_opts){.text = "top"});
            optics_ui_place_end(ui);
        }
        if (optics_ui_place_begin(ui, &BOTTOM_BAND)) {
            optics_ui_label(ui, &(optics_ui_label_opts){.text = "bottom"});
            optics_ui_place_end(ui);
        }
        optics_ui_test_end(ui);
        render_frame(ui, canvas);
    }
    OT_EXPECT(!optics_ui_frame_needs_repaint(ui));

    /* Touch both bands. */
    optics_ui_begin(ui, &IN0);
    if (optics_ui_place_begin(ui, &TOP_BAND)) {
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "top!"});
        optics_ui_place_end(ui);
    }
    if (optics_ui_place_begin(ui, &BOTTOM_BAND)) {
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "bottom!"});
        optics_ui_place_end(ui);
    }
    optics_ui_test_end(ui);

    const optics_gfx_rect *rects = damage_rects(ui, &count);
    OT_EXPECT(count == 2);
    if (count == 2) {
        /* Sorted top-left first, and the two never merge: the union would be the
         * full 200 px height the bands are trying to avoid. */
        OT_EXPECT(rects[0].y < rects[1].y);
        OT_EXPECT(rects[0].y + rects[0].h <= rects[1].y);
        /* The two need not overlap in y, so a single-rect consumer would have to
         * span the gap between them. */
        OT_EXPECT(rects[0].h + rects[1].h < 200.0f);
    }

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

/* A host can request the full list or choose to collapse it at presentation.
 * The complete list preserves the gap between separated regions. */
static void test_the_list_is_strictly_more_informative_than_its_union(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 400,
                                                           .height = 200},
                                 &canvas) == OPTICS_GFX_OK);

    for (int i = 0; i < 4; i++) {
        optics_ui_begin(ui, &IN0);
        if (optics_ui_place_begin(ui, &TOP_BAND)) {
            optics_ui_label(ui, &(optics_ui_label_opts){.text = "top"});
            optics_ui_place_end(ui);
        }
        if (optics_ui_place_begin(ui, &BOTTOM_BAND)) {
            optics_ui_label(ui, &(optics_ui_label_opts){.text = "bottom"});
            optics_ui_place_end(ui);
        }
        optics_ui_test_end(ui);
        render_frame(ui, canvas);
    }

    optics_ui_begin(ui, &IN0);
    if (optics_ui_place_begin(ui, &TOP_BAND)) {
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "top!"});
        optics_ui_place_end(ui);
    }
    if (optics_ui_place_begin(ui, &BOTTOM_BAND)) {
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "bottom!"});
        optics_ui_place_end(ui);
    }
    optics_ui_test_end(ui);

    uint32_t count = 0;
    const optics_gfx_rect *rects = damage_rects(ui, &count);
    OT_EXPECT(count == 2);
    optics_gfx_rect collapsed = {0, 0, 0, 0};
    int64_t covered = 0;
    for (uint32_t i = 0; i < count; i++) {
        collapsed = optics_gfx_rect_union(collapsed, rects[i]);
        covered += (int64_t)rects[i].w * (int64_t)rects[i].h;
    }
    const int64_t boxed = (int64_t)collapsed.w * (int64_t)collapsed.h;
    OT_EXPECT(boxed > covered * 4);

    /* The caller can also request a one-slot buffer. A complete list
     * exists here, so its union is tighter than the full viewport. */
    OT_EXPECT(collapsed.w < IN0.display_size.x || collapsed.h < IN0.display_size.y);
    optics_gfx_rect one = {};
    const optics_ui_damage_opts limited = {.rects = &one, .capacity = 1};
    OT_EXPECT(optics_ui_damage_rects(ui, &limited) == 1);
    OT_EXPECT(rect_covers(one, collapsed) && rect_covers(collapsed, one));
    OT_EXPECT(optics_ui_damage_rects(ui, nullptr) == count);

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

/* An edited widget reports its own paint, not the layout box it was arranged
 * into. A label laid out across a stretch column must not claim the column: the
 * column's rect is the whole display, and that is exactly the over-report that
 * turned one terminal cell into a full-output composite. */
static void test_flow_leaf_reports_its_glyphs_not_its_column(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 1920,
                                                           .height = 1080},
                                 &canvas) == OPTICS_GFX_OK);

    static const optics_ui_input BIG = {.display_size = {1920, 1080}, .dt_seconds = 0.016f};
    for (int i = 0; i < 4; i++) {
        optics_ui_begin(ui, &BIG);
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "cell"});
        optics_ui_test_end(ui);
        optics_gfx_color clear = optics_gfx_color_rgba(0, 0, 0, 255);
        OT_EXPECT(optics_gfx_canvas_begin(canvas, &(optics_gfx_canvas_pass_desc){
                                                      .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                      .clear_color = &clear}) == OPTICS_GFX_OK);
        OT_EXPECT(optics_ui_test_snapshot_render(ui, canvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
    }
    OT_EXPECT(!optics_ui_frame_needs_repaint(ui));

    optics_ui_begin(ui, &BIG);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "celu"});
    optics_ui_test_end(ui);

    uint32_t count = 0;
    const optics_gfx_rect *rects = damage_rects(ui, &count);
    OT_EXPECT(count == 1);
    if (count == 1) {
        OT_EXPECT(rects[0].w > 0.0f);
        OT_EXPECT(rects[0].w < 200.0f);
        OT_EXPECT(rects[0].h < 60.0f);
    }

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

/* Centred text paints at the middle of its box, not at its corner. A damage rect
 * taken from the box corner (or from the raw `rel` rectangle) reports pixels the
 * glyphs never touch and omits the ones they do — a stale-pixel bug that a
 * left-aligned-only test suite cannot see.
 *
 * This is the regression test for exactly that: the first implementation ignored
 * the `rel.w < 0` centring sentinel and reported the run at x = 0. */
static void test_centered_text_damage_follows_the_glyphs(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 400,
                                                           .height = 200},
                                 &canvas) == OPTICS_GFX_OK);

    const optics_ui_label_opts centred = {
        .text = "AB",
        .align = OPTICS_UI_CENTER,
        .box = {.id = "centred", .min_width = 380.0f},
    };

    for (int i = 0; i < 4; i++) {
        optics_ui_begin(ui, &IN0);
        optics_ui_label(ui, &centred);
        optics_ui_test_end(ui);
        render_frame(ui, canvas);
    }
    OT_EXPECT(!optics_ui_frame_needs_repaint(ui));

    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "AC",
                                                .align = OPTICS_UI_CENTER,
                                                .box = {.id = "centred", .min_width = 380.0f}});
    optics_ui_test_end(ui);

    uint32_t count = 0;
    const optics_gfx_rect *rects = damage_rects(ui, &count);
    OT_EXPECT(count == 1);
    if (count == 1) {
        /* The run is centred in the 380px box, so its left edge is far from 0. */
        OT_EXPECT(rects[0].x > 100.0f);
        OT_EXPECT(rects[0].x + rects[0].w < 300.0f);
        OT_EXPECT(rects[0].w > 0.0f);
        OT_EXPECT(rects[0].w < 100.0f);
    }

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

/* A caller sizes its buffer from the count-only query, then fills it. Both
 * answers come from the same walk and must agree. */
static void test_count_only_query_matches_the_written_list(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 400,
                                                           .height = 200},
                                 &canvas) == OPTICS_GFX_OK);

    build_frame(ui, 0.5f);
    render_frame(ui, canvas);
    build_frame(ui, 0.5f);
    render_frame(ui, canvas);
    build_frame(ui, 0.75f);

    const uint32_t asked =
        optics_ui_damage_rects(ui, &(optics_ui_damage_opts){.rects = nullptr, .capacity = 0});
    OT_EXPECT(asked > 0);
    optics_gfx_rect buffer[OPTICS_UI_DAMAGE_RECTS_CAPACITY];
    const uint32_t written =
        optics_ui_damage_rects(ui, &(optics_ui_damage_opts){
                                       .rects = buffer,
                                       .capacity = OPTICS_UI_DAMAGE_RECTS_CAPACITY,
                                   });
    OT_EXPECT(written == asked);

    /* A buffer too small reports the whole set as one box rather than a
     * truncated list: a dropped region leaves stale pixels on screen. */
    optics_gfx_rect one[1];
    const uint32_t trimmed = optics_ui_damage_rects(ui, &(optics_ui_damage_opts){
                                                            .rects = one,
                                                            .capacity = 1,
                                                        });
    OT_EXPECT(trimmed == 1);
    OT_EXPECT(one[0].w > 0.0f && one[0].h > 0.0f);

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

/* More distinct regions than the public contract carries must degrade to one
 * bounding box, never to a truncated list and never by reading past the fixed
 * accumulation buffer.
 *
 * This is the regression test for a bounds bug in the first implementation:
 * the accumulator counted rectangles it could not store and the normalizer was
 * handed that larger count, so it read uninitialized stack memory. */
static void test_overflow_collapses_to_one_bounding_box(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    /* Wide enough for more than OPTICS_UI_DAMAGE_RECTS_CAPACITY disjoint leaves. */
    const uint32_t columns = OPTICS_UI_DAMAGE_RECTS_CAPACITY + 16;
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = (float)columns * 8.0f,
                                                           .height = 200.0f},
                                 &canvas) == OPTICS_GFX_OK);

    static optics_ui_input wide = {.display_size = {0, 200}, .dt_seconds = 0.016f};
    wide.display_size.x = (float)columns * 8.0f;

    for (int i = 0; i < 4; i++) {
        optics_ui_begin(ui, &wide);
        optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 0.0f});
        for (uint32_t c = 0; c < columns; c++) {
            /* Distinct ids: retained ids name nodes one-to-one, so a repeated
             * literal would collapse the whole row into a single node. */
            optics_ui_push_id_int(ui, (int64_t)c);
            optics_ui_label(ui, &(optics_ui_label_opts){.text = "x", .box = {.id = "cell"}});
            optics_ui_pop_id(ui);
        }
        optics_ui_row_end(ui);
        optics_ui_test_end(ui);
        optics_gfx_color clear = optics_gfx_color_rgba(0, 0, 0, 255);
        OT_EXPECT(optics_gfx_canvas_begin(canvas, &(optics_gfx_canvas_pass_desc){
                                                      .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                      .clear_color = &clear}) == OPTICS_GFX_OK);
        OT_EXPECT(optics_ui_test_snapshot_render(ui, canvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
    }
    OT_EXPECT(!optics_ui_frame_needs_repaint(ui));

    /* Change every cell so the region count exceeds the contract. */
    optics_ui_begin(ui, &wide);
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 0.0f});
    for (uint32_t c = 0; c < columns; c++) {
        optics_ui_push_id_int(ui, (int64_t)c);
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "y", .box = {.id = "cell"}});
        optics_ui_pop_id(ui);
    }
    optics_ui_row_end(ui);
    optics_ui_test_end(ui);

    optics_gfx_rect buffer[OPTICS_UI_DAMAGE_RECTS_CAPACITY];
    for (uint32_t i = 0; i < OPTICS_UI_DAMAGE_RECTS_CAPACITY; i++)
        buffer[i] = (optics_gfx_rect){-1.0f, -1.0f, -1.0f, -1.0f};

    const uint32_t count =
        optics_ui_damage_rects(ui, &(optics_ui_damage_opts){
                                       .rects = buffer,
                                       .capacity = OPTICS_UI_DAMAGE_RECTS_CAPACITY,
                                   });
    /* Never more rectangles than the caller's capacity. */
    OT_EXPECT(count <= OPTICS_UI_DAMAGE_RECTS_CAPACITY);
    OT_EXPECT(count > 0);
    /* Every slot the function claims to have written must hold a real rect. */
    for (uint32_t i = 0; i < count; i++) {
        OT_EXPECT(buffer[i].w > 0.0f);
        OT_EXPECT(buffer[i].h > 0.0f);
        OT_EXPECT(buffer[i].x + buffer[i].w <= wide.display_size.x);
    }
    /* Overflow is reported as one full-viewport rect: the omitted regions are
     * unknown, so a list or box built only from the survivors could under-cover
     * them. 65+ disjoint cells cannot fit the 64-rect contract, so this frame
     * must collapse. */
    OT_EXPECT(count == 1);
    OT_EXPECT_NEAR(buffer[0].x, 0.0f, 0.01f);
    OT_EXPECT_NEAR(buffer[0].y, 0.0f, 0.01f);
    OT_EXPECT_NEAR(buffer[0].w, wide.display_size.x, 0.01f);
    OT_EXPECT_NEAR(buffer[0].h, wide.display_size.y, 0.01f);

    /* A one-rect buffer must likewise answer with a single covering box. */
    optics_gfx_rect one[1] = {{-1.0f, -1.0f, -1.0f, -1.0f}};
    const uint32_t trimmed = optics_ui_damage_rects(ui, &(optics_ui_damage_opts){
                                                            .rects = one,
                                                            .capacity = 1,
                                                        });
    OT_EXPECT(trimmed == 1);
    OT_EXPECT(optics_ui_damage_rects(ui, nullptr) == count);
    OT_EXPECT_NEAR(one[0].w, wide.display_size.x, 0.01f);
    OT_EXPECT_NEAR(one[0].h, wide.display_size.y, 0.01f);

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

/* With no display size the layout takes its extent from the content.
 * Overflow must still include every row, including the final rows. */
static void test_damage_overflow_without_viewport(void) {
    optics_ui *ui = nullptr;
    OT_REQUIRE(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    const uint32_t rows = OPTICS_UI_DAMAGE_RECTS_CAPACITY + 8;
    optics_ui_begin(ui, &(optics_ui_input){.dt_seconds = 0.016f});
    for (uint32_t i = 0; i < rows; ++i) {
        optics_ui_push_id_int(ui, i);
        optics_ui_label(
            ui, &(optics_ui_label_opts){.text = "cell", .box = {.id = "cell", .height = 28}});
        optics_ui_pop_id(ui);
    }
    optics_ui_end(ui);

    optics_gfx_rect one = {};
    const optics_ui_damage_opts opts = {.rects = &one, .capacity = 1};
    OT_EXPECT(optics_ui_damage_rects(ui, nullptr) == 1);
    OT_EXPECT(optics_ui_damage_rects(ui, &opts) == 1);
    uint32_t seen = 0;
    for (const optics_ui_node *node = optics_ui_node_first_child(optics_ui_root(ui)); node;
         node = optics_ui_node_next_sibling(node)) {
        const optics_gfx_rect paint = optics_ui_node_paint_rect(node);
        OT_EXPECT(paint.w > 0 && paint.h > 0);
        OT_EXPECT(rect_covers(one, paint));
        ++seen;
    }
    OT_EXPECT(seen == rows);
    optics_ui_release(ui);
}

static void test_damage_rects_null_safety(void) {
    OT_EXPECT(optics_ui_damage_rects(nullptr, nullptr) == 0);
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    /* No frame built yet: no damage, and a null opts must not dereference. */
    OT_EXPECT(optics_ui_damage_rects(ui, nullptr) == 0);
    optics_ui_release(ui);
}

/* A node removed from a FLOW container leaves pixels no other widget covers.
 *
 * The node is detached from its parent's child list immediately but stays in
 * the store for the leave grace window, so a damage walk over the tree cannot
 * reach it. Only a store sweep finds it. Regression for the region that stayed
 * frozen until some unrelated full repaint happened to cover it. */
static void test_removed_child_repaints_its_vacated_band(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 400,
                                                           .height = 200},
                                 &canvas) == OPTICS_GFX_OK);

    char tick[32];
    optics_gfx_rect row_c = {};

    /* Settle a three-row list and capture the row's real bounds. The exact
     * glyph advance depends on the host's font build, so a hard-coded rect
     * would fail on a different FreeType/HarfBuzz version for reasons that
     * have nothing to do with damage. */
    for (int i = 0; i < 4; i++) {
        snprintf(tick, sizeof tick, "tick=%d", i);
        optics_ui_begin(ui, &IN0);
        optics_ui_label(ui, &(optics_ui_label_opts){.text = tick, .box = {.id = "ticker"}});
        optics_ui_column_begin(ui,
                               &(optics_ui_layout_opts){.box = {.id = "list", .min_width = 120}});
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "row-a"});
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "row-b"});
        optics_ui_response row_c_node =
            optics_ui_label(ui, &(optics_ui_label_opts){.text = "row-c"});
        optics_ui_column_end(ui);
        optics_ui_test_end(ui);
        if (i == 3) {
            OT_EXPECT(row_c_node.id != 0);
            row_c = optics_ui_node_bounds(optics_ui_find(ui, row_c_node.id));
        }
        render_frame(ui, canvas);
    }
    OT_EXPECT(row_c.w > 0.0f && row_c.h > 0.0f);

    /* Drop the trailing row. The ticker changes in the same frame, so the
     * "no region named" viewport fallback cannot mask an omission here. */
    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "tick=9", .box = {.id = "ticker"}});
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.id = "list", .min_width = 120}});
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "row-a"});
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "row-b"});
    optics_ui_column_end(ui);
    optics_ui_test_end(ui);

    uint32_t count = 0;
    const optics_gfx_rect *rects = damage_rects(ui, &count);
    OT_EXPECT(count > 0);

    /* The vacated band must be covered by at least one reported rect. */
    bool covered = false;
    for (uint32_t i = 0; i < count && !covered; i++)
        covered = rect_covers(rects[i], row_c);
    OT_EXPECT(covered);

    /* Localization holds: a couple of small strips, not the whole display the
     * pre-ADR-0143 fallback would have reported. */
    OT_EXPECT(count <= 4);
    for (uint32_t i = 0; i < count; i++)
        OT_EXPECT(rects[i].w < 200.0f);

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

/* A removed subtree is erased through its children: the departed container
 * paints nothing itself, so its own bounds are not where the pixels are. */
static void test_removed_container_repaints_its_children(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 400,
                                                           .height = 200},
                                 &canvas) == OPTICS_GFX_OK);

    for (int i = 0; i < 4; i++) {
        optics_ui_begin(ui, &IN0);
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "header", .box = {.id = "header"}});
        optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.id = "panel"}});
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "inner-text"});
        optics_ui_column_end(ui);
        optics_ui_test_end(ui);
        render_frame(ui, canvas);
    }

    /* Remove the whole panel; the header changes with it. */
    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "header2", .box = {.id = "header"}});
    optics_ui_test_end(ui);

    uint32_t count = 0;
    const optics_gfx_rect *rects = damage_rects(ui, &count);
    OT_EXPECT(count > 0);
    /* `inner-text` is laid out below the header, so some rect must reach past
     * the header's band. */
    bool below = false;
    for (uint32_t i = 0; i < count && !below; i++)
        below = rects[i].y + rects[i].h > 20.0f;
    OT_EXPECT(below);

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

/* The departed region must not depend on what else the frame built.
 *
 * A LEAVING node's command list lives in the per-frame arena, which `optics_ui_begin`
 * rewinds and immediately recycles. Reading damage out of it made the reported
 * region follow whatever this frame happened to allocate there: measured, one
 * unrelated label appearing elsewhere moved a departed row's damage from
 * `{0,65 36x20}` to `{0,73 291x20}`. Damage must come from snapshot-persisted
 * geometry, and this asserts the invariance directly — same UI history, only
 * the amount of unrelated content differs.
 */
static void test_departed_damage_is_independent_of_unrelated_content(void) {
    optics_gfx_rect expect = {};
    bool have_expect = false;
    for (int fillers = 0; fillers <= 40; fillers = fillers ? fillers * 8 : 1) {
        optics_ui *ui = nullptr;
        optics_gfx_canvas *canvas = nullptr;
        OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_canvas_create(
                      &(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                .scale = 1.0f,
                                                .width = 900,
                                                .height = 400},
                      &canvas) == OPTICS_GFX_OK);

        optics_gfx_rect row_c = {};
        for (int i = 0; i < 4; i++) {
            optics_ui_begin(ui, &WIDE_IN);
            optics_ui_label(ui, &(optics_ui_label_opts){.text = "ticker", .box = {.id = "ticker"}});
            optics_ui_column_begin(
                ui, &(optics_ui_layout_opts){.box = {.id = "list", .min_width = 120}});
            optics_ui_label(ui, &(optics_ui_label_opts){.text = "row-a"});
            optics_ui_label(ui, &(optics_ui_label_opts){.text = "row-b"});
            optics_ui_response row_c_node =
                optics_ui_label(ui, &(optics_ui_label_opts){.text = "row-c"});
            optics_ui_column_end(ui);
            optics_ui_test_end(ui);
            if (i == 3) {
                OT_EXPECT(row_c_node.id != 0);
                row_c = optics_ui_node_bounds(optics_ui_find(ui, row_c_node.id));
            }
            render_frame(ui, canvas);
        }
        OT_EXPECT(row_c.w > 0.0f && row_c.h > 0.0f);

        optics_ui_begin(ui, &WIDE_IN);
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "tick=9", .box = {.id = "ticker"}});
        optics_ui_column_begin(ui,
                               &(optics_ui_layout_opts){.box = {.id = "list", .min_width = 120}});
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "row-a"});
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "row-b"});
        optics_ui_column_end(ui);
        for (int i = 0; i < fillers; i++)
            optics_ui_label(
                ui, &(optics_ui_label_opts){.text = "the quick brown fox jumps over 0123456789",
                                            .box = {.id = "filler"}});
        optics_ui_test_end(ui);

        uint32_t count = 0;
        const optics_gfx_rect *rects = damage_rects(ui, &count);
        optics_gfx_rect departed = {};
        for (uint32_t i = 0; i < count && departed.w == 0.0f; i++)
            if (rect_covers(rects[i], row_c))
                departed = rects[i];
        OT_EXPECT(departed.w > 0.0f && departed.h > 0.0f);

        /* The first iteration defines the expected region; unrelated content
         * must not move or resize it on later iterations. */
        if (!have_expect) {
            expect = departed;
            have_expect = true;
        } else {
            OT_EXPECT_NEAR(departed.x, expect.x, 0.01f);
            OT_EXPECT_NEAR(departed.y, expect.y, 0.01f);
            OT_EXPECT_NEAR(departed.w, expect.w, 0.01f);
            OT_EXPECT_NEAR(departed.h, expect.h, 0.01f);
        }

        optics_gfx_canvas_release(canvas);
        optics_ui_release(ui);
    }
}

static void tooltip_pair(optics_ui *ui, float y) {
    optics_ui_input input = IN0;
    input.dt_seconds = 0.5f;
    input.cursor = (optics_gfx_point){4, y};
    optics_ui_begin(ui, &input);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "upper", .box = {.tooltip = "same"}});
    optics_ui_spacer(ui, 70);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "lower", .box = {.tooltip = "same"}});
    optics_ui_end(ui);
}

static void test_tooltip_move_covers_both_boxes(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    for (int i = 0; i < 3; ++i) {
        tooltip_pair(ui, 4);
        optics_ui_scene_snapshot *snapshot = nullptr;
        OT_EXPECT(optics_ui_snapshot_create(ui, &snapshot) == OPTICS_GFX_OK);
        OT_EXPECT(optics_ui_snapshot_activate(ui, snapshot) == OPTICS_GFX_OK);
        optics_ui_snapshot_release(snapshot);
    }
    const optics_gfx_rect lower = optics_ui_node_bounds(optics_ui_node_next_sibling(
        optics_ui_node_next_sibling(optics_ui_node_first_child(optics_ui_root(ui)))));
    /* Skip presenting the delay frame to compare both visible boxes. */
    tooltip_pair(ui, lower.y + 4);
    tooltip_pair(ui, lower.y + 4);
    uint32_t count = 0;
    const optics_gfx_rect *rects = damage_rects(ui, &count);
    bool old_box = false, new_box = false;
    for (uint32_t i = 0; i < count; ++i) {
        const float bottom = rects[i].y + rects[i].h;
        old_box |= rects[i].y < lower.y && bottom > 22;
        new_box |= bottom > lower.y + lower.h + 4;
    }
    OT_EXPECT(old_box && new_box);
    optics_ui_release(ui);
}

/* A tooltip is painted *below* its anchor, with padding — so reporting the anchor
 * reports a band the tooltip does not occupy and misses the one it does. This is
 * not hypothetical: the anchor is the widget's own rect, the painted box starts at
 * `anchor.y + anchor.h + 4`, and neither contains the other.
 *
 * The assertion is deliberately geometric rather than count-based: on the frame
 * the tooltip disappears, some reported rect must reach into the band below the
 * anchor, because that is where the ghost of the dismissed tooltip still is. */
static void test_tooltip_dismissal_damages_the_below_anchor_band(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 400,
                                                           .height = 200},
                                 &canvas) == OPTICS_GFX_OK);

    optics_ui_input away = IN0;
    away.cursor = (optics_gfx_point){380, 180};
    optics_ui_input hover = IN0;
    hover.cursor = (optics_gfx_point){4, 4};
    optics_ui_label_opts label = {.text = "hover me", .box = {.id = "target", .tooltip = "1234"}};
    for (int i = 0; i < 4; i++) {
        optics_ui_begin(ui, &away);
        optics_ui_label(ui, &label);
        optics_ui_test_end(ui);
        render_frame(ui, canvas);
    }

    /* Publish one visible tooltip and let any hover motion settle. */
    for (int i = 0; i < 60; i++) {
        optics_ui_begin(ui, &hover);
        optics_ui_label(ui, &label);
        optics_ui_test_end(ui);
    }
    render_frame(ui, canvas);
    optics_ui_begin(ui, &hover);
    optics_ui_label(ui, &label);
    optics_ui_end(ui);
    OT_EXPECT(!optics_ui_frame_needs_repaint(ui));
    OT_EXPECT(optics_ui_damage_rects(ui, &(optics_ui_damage_opts){}) == 0);

    /* Same label, different tooltip bytes. Skip presentation twice, then
     * revert to the displayed text. No discarded frame becomes the baseline. */
    label.box.tooltip = "4321";
    for (int i = 0; i < 2; ++i) {
        optics_ui_begin(ui, &hover);
        optics_ui_label(ui, &label);
        optics_ui_end(ui);
        OT_EXPECT(optics_ui_frame_needs_repaint(ui));
        OT_EXPECT(optics_ui_damage_rects(ui, &(optics_ui_damage_opts){}) > 0);
    }
    label.box.tooltip = "1234";
    optics_ui_begin(ui, &hover);
    optics_ui_label(ui, &label);
    optics_ui_end(ui);
    OT_EXPECT(!optics_ui_frame_needs_repaint(ui));

    /* Dismiss. Query before activation, while the old pixels are on screen. */
    optics_ui_begin(ui, &away);
    optics_ui_label(ui, &label);
    optics_ui_end(ui);
    OT_EXPECT(optics_ui_frame_needs_repaint(ui));

    uint32_t count = 0;
    const optics_gfx_rect *rects = damage_rects(ui, &count);
    OT_EXPECT(count > 0);
    /* The anchor is the label's rect (y == 0, height ~19) and the painted box
     * starts below it. At least one rect must reach past the anchor's bottom
     * edge, or the dismissed tooltip's band is never repainted. */
    bool below = false;
    for (uint32_t i = 0; i < count && !below; i++)
        below = rects[i].y + rects[i].h > 22.0f;
    OT_EXPECT(below);

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

/* An icon blits a baked coverage mask with a halo covering half its stroke, the
 * outline twice over, and the AA fringe (render/icon_mask.c). Those pixels extend
 * past the command rect on every side. Damage that reported the rect alone left
 * the fringe frozen when a theme or hover change moved the icon — visible as a
 * ghost outline that survived until an unrelated full repaint. */
static void test_icon_damage_reaches_past_its_command_rect(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 200,
                                                           .height = 200},
                                 &canvas) == OPTICS_GFX_OK);

    for (int i = 0; i < 4; i++) {
        optics_ui_begin(ui, &IN0);
        optics_ui_icon(ui, &(optics_ui_icon_opts){.id = OPTICS_UI_ICON_CHEVRON_RIGHT,
                                                  .box = {.id = "ic"},
                                                  .size = 16.0f});
        optics_ui_test_end(ui);
        render_frame(ui, canvas);
    }

    /* A colour change repaints the icon, halo included. */
    optics_ui_begin(ui, &IN0);
    optics_ui_icon(ui, &(optics_ui_icon_opts){.id = OPTICS_UI_ICON_CHEVRON_RIGHT,
                                              .box = {.id = "ic"},
                                              .size = 16.0f,
                                              .color = 0xFFFF0000u});
    optics_ui_test_end(ui);

    uint32_t count = 0;
    const optics_gfx_rect *rects = damage_rects(ui, &count);
    OT_EXPECT(count == 1);
    if (count == 1) {
        /* The command rect is 16x16; the halo is at least one pixel on each side
         * for a fill run and more for a stroked one. A reported width of exactly
         * 16 would mean the halo is not covered. */
        OT_EXPECT(rects[0].w > 16.0f);
        OT_EXPECT(rects[0].h > 16.0f);
    }

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

/* ------------------------------------------------------------------ */
/*  Caret blink is a phase, not a level (ADR-0151)                     */
/* ------------------------------------------------------------------ */

/* A focused text widget used to make every frame "needs repaint" for as long
 * as it held focus, because the query tested `caret_rect.w > 0`. That is a
 * constant, not a transition, and it is what made a host with any focused
 * field unable to quiesce (and made the compositor re-composite an identical
 * caret at display rate). The three properties below pin the replacement:
 * existence alone is not damage, a flip is, and settling is reachable. */
static char g_field_buf[64];

static void build_text_frame(optics_ui *ui, float dt) {
    optics_ui_input in = IN0;
    in.dt_seconds = dt;
    optics_ui_begin(ui, &in);
    optics_ui_textedit(ui, &(optics_ui_textedit_opts){.box = {.id = "field"},
                                                      .buf = g_field_buf,
                                                      .cap = sizeof g_field_buf});
    optics_ui_test_end(ui);
}

/* Build a frame and *skip* presenting it — the state a damage-driven host is
 * in between a flip it has not yet painted and the frame that will paint it.
 * `test_end` would activate a snapshot and thereby consume the flip, which is
 * exactly what a skipped frame must not do. */
static void build_text_frame_unpresented(optics_ui *ui, float dt) {
    optics_ui_input in = IN0;
    in.dt_seconds = dt;
    optics_ui_begin(ui, &in);
    optics_ui_textedit(ui, &(optics_ui_textedit_opts){.box = {.id = "field"},
                                                      .buf = g_field_buf,
                                                      .cap = sizeof g_field_buf});
    optics_ui_end(ui);
    OT_EXPECT(optics_ui_test_overflow(ui) == 0);
}

/* Focus the text field by pressing inside it, then settle three frames so
 * "nothing changed" is the baseline the caret assertions start from. */
static void focus_text_field(optics_ui *ui, optics_gfx_canvas *canvas) {
    /* One build first: hit-testing reads the *presented* rect, which is zero
     * until a frame has been arranged. */
    build_text_frame(ui, 0.016f);
    render_frame(ui, canvas);
    optics_ui_input press = IN0;
    press.cursor = (optics_gfx_point){20, 14};
    press.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    press.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &press);
    optics_ui_textedit(ui, &(optics_ui_textedit_opts){.box = {.id = "field"},
                                                      .buf = g_field_buf,
                                                      .cap = sizeof g_field_buf});
    optics_ui_test_end(ui);
    render_frame(ui, canvas);
    for (int i = 0; i < 3; i++) {
        build_text_frame(ui, 0.016f);
        render_frame(ui, canvas);
    }
    OT_EXPECT(optics_ui_caret_rect(ui).w > 0.0f); /* there is a caret */
}

static void test_caret_existence_is_not_damage(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 400,
                                                           .height = 200},
                                 &canvas) == OPTICS_GFX_OK);

    /* Focus the field so a caret exists (a press inside its box), then let
     * the first frames settle. */
    focus_text_field(ui, canvas);

    /* Within one blink half-cycle nothing changes: a caret that merely exists
     * must not be damage. 0.5 s of 16 ms frames stays inside the 530 ms half
     * period, so no flip can have occurred. */
    bool repainted = false;
    for (int i = 0; i < 20; i++) {
        build_text_frame(ui, 0.016f);
        repainted |= optics_ui_frame_needs_repaint(ui);
        render_frame(ui, canvas);
    }
    OT_EXPECT(!repainted);

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

static void test_caret_flip_is_damage_and_damages_only_its_rect(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 400,
                                                           .height = 200},
                                 &canvas) == OPTICS_GFX_OK);

    focus_text_field(ui, canvas);
    const bool presented = optics_ui_caret_visible(ui);
    OT_EXPECT(!optics_ui_caret_flip_pending(ui));

    /* Step past the half period in one frame and do NOT present it: the phase
     * must flip, and the flip must stay pending until a frame paints it. */
    build_text_frame_unpresented(ui, 0.6f);
    OT_EXPECT(optics_ui_caret_visible(ui) != presented);
    OT_EXPECT(optics_ui_caret_flip_pending(ui));
    OT_EXPECT(optics_ui_frame_needs_repaint(ui));

    /* The damage must be the caret's own box, not the field or the viewport.
     * The blink changes two pixels of accent, so a full-surface repaint here
     * is exactly the amplification this ADR removes. */
    uint32_t count = 0;
    const optics_gfx_rect *rects = damage_rects(ui, &count);
    OT_EXPECT(count >= 1);
    const optics_gfx_rect caret = optics_ui_caret_rect(ui);
    bool covered = false;
    for (uint32_t i = 0; i < count; i++)
        covered |= rects[i].x <= caret.x && rects[i].y <= caret.y &&
                   rects[i].x + rects[i].w >= caret.x + caret.w &&
                   rects[i].y + rects[i].h >= caret.y + caret.h;
    OT_EXPECT(covered);
    /* Localization, not merely coverage: a blink must not cost the whole
     * surface. The field may span the page width, so the bound that matters is
     * the damaged *area* against the viewport, not a single rect's width. */
    double area = 0.0;
    for (uint32_t i = 0; i < count; i++)
        area += (double)rects[i].w * (double)rects[i].h;
    OT_EXPECT(area < 0.5 * 400.0 * 200.0);

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

static void test_caret_clock_live_tracks_focus_and_switch(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    build_text_frame(ui, 0.016f);
    OT_EXPECT(!optics_ui_caret_clock_live(ui)); /* nothing focused: no clock owed */

    /* A press inside the field's box focuses it; one plain build first so
     * hit-testing has an arranged rect to test against. */
    build_text_frame(ui, 0.016f);
    optics_ui_input press = IN0;
    press.cursor = (optics_gfx_point){20, 14};
    press.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    press.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &press);
    optics_ui_textedit(ui, &(optics_ui_textedit_opts){.box = {.id = "field"},
                                                      .buf = g_field_buf,
                                                      .cap = sizeof g_field_buf});
    optics_ui_test_end(ui);
    build_text_frame(ui, 0.016f);
    OT_EXPECT(optics_ui_caret_clock_live(ui));

    /* A disabled blink is a solid caret: no clock, and therefore no idle tick
     * on a host that would otherwise quiesce. */
    optics_ui_set_caret_blink(ui, 0.0f);
    build_text_frame(ui, 0.016f);
    OT_EXPECT(!optics_ui_caret_clock_live(ui));
    OT_EXPECT(optics_ui_caret_visible(ui));

    optics_ui_release(ui);
}

static void test_host_owned_caret_reports_no_damage_or_clock(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 400,
                                                           .height = 200},
                                 &canvas) == OPTICS_GFX_OK);

    /* An app-owned editing surface (ADR-0151): the app paints its own caret
     * with its own clock, and ui only records the geometry so the platform
     * layer can place the IME candidate window. ui must therefore report
     * neither damage nor a clock for it — otherwise two clocks drive one
     * caret, and ui manufactures flips the app's painter never made. */
    for (int i = 0; i < 3; i++) {
        optics_ui_begin(ui, &IN0);
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "status"});
        optics_ui_test_end(ui);
        render_frame(ui, canvas);
    }

    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "status"});
    optics_ui_set_caret_rect(ui, (optics_gfx_rect){10, 10, 2, 18});
    optics_ui_test_end(ui);

    OT_EXPECT(optics_ui_caret_rect(ui).w > 0.0f); /* geometry is still available */
    OT_EXPECT(!optics_ui_caret_clock_live(ui));
    OT_EXPECT(!optics_ui_caret_flip_pending(ui));

    /* Stepping well past a blink half-cycle must not make ui claim a flip:
     * the phase is not ui's to advance for this caret. */
    optics_ui_input slow = IN0;
    slow.dt_seconds = 0.6f;
    optics_ui_begin(ui, &slow);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "status"});
    optics_ui_set_caret_rect(ui, (optics_gfx_rect){10, 10, 2, 18});
    optics_ui_test_end(ui);
    OT_EXPECT(!optics_ui_caret_flip_pending(ui));

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

static void test_host_caret_does_not_keep_an_unfocused_context_awake(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    /* No widget holds focus, so nothing in ui paints: a host-reported caret
     * rect alone must leave the context quiescent. */
    for (int i = 0; i < 4; i++) {
        optics_ui_begin(ui, &IN0);
        optics_ui_set_caret_rect(ui, (optics_gfx_rect){10, 10, 2, 18});
        optics_ui_test_end(ui);
    }
    OT_EXPECT(!optics_ui_caret_clock_live(ui));
    OT_EXPECT(!optics_ui_frame_needs_repaint(ui));

    optics_ui_release(ui);
}

/* Parameterized helper: verify that blurring a textfield with a transparent
 * resting border (or border_width == 0 minimalist 1.5px ring) erases EVERY
 * pixel in the outer perimeter (all 4 edges + all 4 rounded corners) under
 * regional damage repainting, across 1x/HiDPI scales and fractional origins. */
static void check_textfield_blur_border_case(float scale, float border_width, float pad) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    const uint32_t dev_w = (uint32_t)(400.0f * scale);
    const uint32_t dev_h = (uint32_t)(200.0f * scale);
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){.scale = scale}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = dev_w,
                                                           .height = dev_h},
                                 &canvas) == OPTICS_GFX_OK);

    optics_ui_theme theme = optics_ui_get_theme(ui);
    theme.color_bg = optics_gfx_color_rgba(21, 24, 35, 255);
    theme.color_surface_sunken = theme.color_bg;
    theme.color_border = 0; /* transparent at rest; accent border only while focused */
    theme.color_accent = optics_gfx_color_rgba(102, 156, 255, 255);
    theme.border_width = border_width;
    theme.focus_ring_width = 1.5f;
    theme.corner_radius = 8.0f;
    optics_ui_set_theme(ui, theme);

    char buf_a[64] = "/home/user/path";
    char buf_b[64] = "";
    optics_gfx_rect rect_a = {};
    optics_gfx_rect rect_b = {};
    const optics_gfx_color bg_clear = optics_gfx_color_rgba(32, 36, 51, 255);

    for (int i = 0; i < 3; i++) {
        optics_ui_begin(ui, &IN0);
        optics_ui_row_begin(
            ui, &(optics_ui_layout_opts){.padding = optics_ui_insets_all(pad), .gap = 16.0f});
        optics_ui_response ra = optics_ui_textedit(
            ui, &(optics_ui_textedit_opts){.box = {.id = "tf_a", .width = 150.0f, .height = 32.0f},
                                           .buf = buf_a,
                                           .cap = sizeof buf_a});
        optics_ui_response rb = optics_ui_textedit(
            ui, &(optics_ui_textedit_opts){.box = {.id = "tf_b", .width = 150.0f, .height = 32.0f},
                                           .buf = buf_b,
                                           .cap = sizeof buf_b});
        optics_ui_row_end(ui);
        optics_ui_test_end(ui);
        rect_a = ra.rect;
        rect_b = rb.rect;
        OT_EXPECT(optics_gfx_canvas_begin(canvas, &(optics_gfx_canvas_pass_desc){
                                                      .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                      .clear_color = &bg_clear}) == OPTICS_GFX_OK);
        OT_EXPECT(optics_ui_test_snapshot_render(ui, canvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
    }

    /* Click inside `tf_a` to focus it and paint its accent border. */
    optics_ui_input click_a = IN0;
    click_a.cursor = (optics_gfx_point){rect_a.x + 20.0f, rect_a.y + 16.0f};
    click_a.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    click_a.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &click_a);
    optics_ui_row_begin(
        ui, &(optics_ui_layout_opts){.padding = optics_ui_insets_all(pad), .gap = 16.0f});
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf_a", .width = 150.0f, .height = 32.0f},
                                       .buf = buf_a,
                                       .cap = sizeof buf_a});
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf_b", .width = 150.0f, .height = 32.0f},
                                       .buf = buf_b,
                                       .cap = sizeof buf_b});
    optics_ui_row_end(ui);
    optics_ui_test_end(ui);
    OT_EXPECT(optics_gfx_canvas_begin(canvas, &(optics_gfx_canvas_pass_desc){
                                                  .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                  .clear_color = &bg_clear}) == OPTICS_GFX_OK);
    OT_EXPECT(optics_ui_test_snapshot_render(ui, canvas) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);

    /* Settle one quiet frame so `tf_a` is focused and steady on screen. */
    optics_ui_begin(ui, &IN0);
    optics_ui_row_begin(
        ui, &(optics_ui_layout_opts){.padding = optics_ui_insets_all(pad), .gap = 16.0f});
    optics_ui_response focused_a = optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf_a", .width = 150.0f, .height = 32.0f},
                                       .buf = buf_a,
                                       .cap = sizeof buf_a});
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf_b", .width = 150.0f, .height = 32.0f},
                                       .buf = buf_b,
                                       .cap = sizeof buf_b});
    optics_ui_row_end(ui);
    optics_ui_test_end(ui);
    OT_EXPECT(focused_a.focused);
    OT_EXPECT(optics_gfx_canvas_begin(canvas, &(optics_gfx_canvas_pass_desc){
                                                  .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                  .clear_color = &bg_clear}) == OPTICS_GFX_OK);
    OT_EXPECT(optics_ui_test_snapshot_render(ui, canvas) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);

    /* Confirm the focused border genuinely paints outside `rect_a` (in device px). */
    const int32_t box_x0 = (int32_t)floorf(rect_a.x * scale);
    const int32_t box_y0 = (int32_t)floorf(rect_a.y * scale);
    const int32_t box_x1 = (int32_t)ceilf((rect_a.x + rect_a.w) * scale);
    const int32_t box_y1 = (int32_t)ceilf((rect_a.y + rect_a.h) * scale);
    uint32_t w = 0, h = 0, stride = 0;
    const uint8_t *fb = optics_gfx_canvas_read_pixels(canvas, &w, &h, &stride);
    const uint8_t *p_top = fb + (size_t)(box_y0 - 1) * stride + (size_t)((box_x0 + box_x1) / 2) * 4;
    OT_EXPECT(p_top[2] > 70); /* blue channel well above toolbar bg (51) */

    /* Now click `tf_b`: frame 1 moves focus to `tf_b` (and must flag
     * `anim_pending` so a damage-driven host schedules frame 2 without waiting
     * for mouse release), frame 2 builds `tf_a` unfocused. Both frames repaint
     * regionally using ONLY `damage_rects` scaled to device pixels. */
    optics_ui_input click_b = IN0;
    click_b.cursor = (optics_gfx_point){rect_b.x + 20.0f, rect_b.y + 16.0f};
    click_b.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    click_b.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &click_b);
    optics_ui_row_begin(
        ui, &(optics_ui_layout_opts){.padding = optics_ui_insets_all(pad), .gap = 16.0f});
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf_a", .width = 150.0f, .height = 32.0f},
                                       .buf = buf_a,
                                       .cap = sizeof buf_a});
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf_b", .width = 150.0f, .height = 32.0f},
                                       .buf = buf_b,
                                       .cap = sizeof buf_b});
    optics_ui_row_end(ui);
    optics_ui_end(ui);
    OT_EXPECT(optics_ui_anim_pending(ui));
    {
        uint32_t count = 0;
        const optics_gfx_rect *rects = damage_rects(ui, &count);
        OT_EXPECT(count >= 1);
        optics_gfx_rect dev_rects[OPTICS_UI_DAMAGE_RECTS_CAPACITY];
        for (uint32_t i = 0; i < count; i++) {
            float x0 = floorf(rects[i].x * scale);
            float y0 = floorf(rects[i].y * scale);
            float x1 = ceilf((rects[i].x + rects[i].w) * scale);
            float y1 = ceilf((rects[i].y + rects[i].h) * scale);
            dev_rects[i] = (optics_gfx_rect){x0, y0, x1 - x0, y1 - y0};
        }
        optics_ui_scene_snapshot *snap = nullptr;
        OT_EXPECT(optics_ui_snapshot_create(ui, &snap) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_canvas_begin(canvas,
                                          &(optics_gfx_canvas_pass_desc){
                                              .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                              .clear_color = &bg_clear,
                                              .damage = {.rects = dev_rects, .count = count}}) ==
                  OPTICS_GFX_OK);
        OT_EXPECT(optics_ui_snapshot_submit(snap, canvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_ui_snapshot_activate(ui, snap) == OPTICS_GFX_OK);
        optics_ui_snapshot_release(snap);
    }

    /* Frame 2: `tf_a` now builds unfocused (border removed). */
    optics_ui_begin(ui, &IN0);
    optics_ui_row_begin(
        ui, &(optics_ui_layout_opts){.padding = optics_ui_insets_all(pad), .gap = 16.0f});
    optics_ui_response blurred_a = optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf_a", .width = 150.0f, .height = 32.0f},
                                       .buf = buf_a,
                                       .cap = sizeof buf_a});
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf_b", .width = 150.0f, .height = 32.0f},
                                       .buf = buf_b,
                                       .cap = sizeof buf_b});
    optics_ui_row_end(ui);
    optics_ui_end(ui);
    OT_EXPECT(!blurred_a.focused);
    OT_EXPECT(!optics_ui_anim_pending(ui));

    uint32_t blur_count = 0;
    const optics_gfx_rect *blur_rects = damage_rects(ui, &blur_count);
    OT_EXPECT(blur_count >= 1);
    const optics_gfx_rect outer_border = {
        floorf(rect_a.x) - 1.0f,
        floorf(rect_a.y) - 1.0f,
        ceilf(rect_a.x + rect_a.w) - floorf(rect_a.x) + 2.0f,
        ceilf(rect_a.y + rect_a.h) - floorf(rect_a.y) + 2.0f,
    };
    bool covers_outer = false;
    for (uint32_t i = 0; i < blur_count; i++)
        covers_outer |= rect_covers(blur_rects[i], outer_border);
    OT_EXPECT(covers_outer);

    {
        optics_gfx_rect dev_rects[OPTICS_UI_DAMAGE_RECTS_CAPACITY];
        for (uint32_t i = 0; i < blur_count; i++) {
            float x0 = floorf(blur_rects[i].x * scale);
            float y0 = floorf(blur_rects[i].y * scale);
            float x1 = ceilf((blur_rects[i].x + blur_rects[i].w) * scale);
            float y1 = ceilf((blur_rects[i].y + blur_rects[i].h) * scale);
            dev_rects[i] = (optics_gfx_rect){x0, y0, x1 - x0, y1 - y0};
        }
        optics_ui_scene_snapshot *snap = nullptr;
        OT_EXPECT(optics_ui_snapshot_create(ui, &snap) == OPTICS_GFX_OK);
        OT_EXPECT(
            optics_gfx_canvas_begin(
                canvas, &(optics_gfx_canvas_pass_desc){
                            .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                            .clear_color = &bg_clear,
                            .damage = {.rects = dev_rects, .count = blur_count}}) == OPTICS_GFX_OK);
        OT_EXPECT(optics_ui_snapshot_submit(snap, canvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_ui_snapshot_activate(ui, snap) == OPTICS_GFX_OK);
        optics_ui_snapshot_release(snap);
    }

    /* Scan the ENTIRE 4-device-pixel halo outside `tf_a` (all four sides AND
     * all four rounded corners) — every pixel must equal `bg_clear` (32,36,51). */
    fb = optics_gfx_canvas_read_pixels(canvas, &w, &h, &stride);
    const int32_t halo = 4;
    uint32_t stale_pixels = 0;
    for (int32_t py = box_y0 - halo; py < box_y1 + halo; py++) {
        for (int32_t px = box_x0 - halo; px < box_x1 + halo; px++) {
            if (px >= box_x0 && px < box_x1 && py >= box_y0 && py < box_y1)
                continue;
            const uint8_t *p = fb + (size_t)py * stride + (size_t)px * 4;
            if (p[0] != 32 || p[1] != 36 || p[2] != 51 || p[3] != 255)
                stale_pixels++;
        }
    }
    OT_EXPECT(stale_pixels == 0);

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

static void test_textfield_blur_erases_outer_focus_border(void) {
    check_textfield_blur_border_case(1.0f, 1.0f, 16.0f); /* 1x standard 1px focus border */
    check_textfield_blur_border_case(2.0f, 1.0f, 16.0f); /* 2x HiDPI 1px focus border */
    check_textfield_blur_border_case(1.0f, 0.0f,
                                     16.0f); /* minimalist 0px rest / 1.5px focus ring */
    check_textfield_blur_border_case(1.0f, 0.5f, 16.4f); /* fractional origin + hairline border */
}

/* Mid-frame or post-build focus changes (optics_ui_set_focus, click-outside
 * dismissal, Tab traversal) must request one follow-up frame via anim_pending
 * so damage-driven hosts paint the updated border immediately, then settle. */
static void test_focus_transition_requests_followup_frame(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    char buf_a[32] = "alpha";
    char buf_b[32] = "beta";

    for (int i = 0; i < 2; i++) {
        optics_ui_begin(ui, &IN0);
        optics_ui_row_begin(
            ui, &(optics_ui_layout_opts){.padding = optics_ui_insets_all(12.0f), .gap = 12.0f});
        optics_ui_textedit(
            ui, &(optics_ui_textedit_opts){.box = {.id = "fa", .width = 120.0f, .height = 28.0f},
                                           .buf = buf_a,
                                           .cap = sizeof buf_a});
        optics_ui_textedit(
            ui, &(optics_ui_textedit_opts){.box = {.id = "fb", .width = 120.0f, .height = 28.0f},
                                           .buf = buf_b,
                                           .cap = sizeof buf_b});
        optics_ui_row_end(ui);
        optics_ui_test_end(ui);
    }
    OT_EXPECT(!optics_ui_anim_pending(ui));

    /* 1. Programmatic focus (e.g. Ctrl+L) after widget build. */
    optics_ui_begin(ui, &IN0);
    optics_ui_row_begin(
        ui, &(optics_ui_layout_opts){.padding = optics_ui_insets_all(12.0f), .gap = 12.0f});
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "fa", .width = 120.0f, .height = 28.0f},
                                       .buf = buf_a,
                                       .cap = sizeof buf_a});
    optics_ui_set_focus(ui, optics_ui_current_id(ui, "fa"));
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "fb", .width = 120.0f, .height = 28.0f},
                                       .buf = buf_b,
                                       .cap = sizeof buf_b});
    optics_ui_row_end(ui);
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_anim_pending(ui));

    /* Next quiet frame settles immediately. */
    optics_ui_begin(ui, &IN0);
    optics_ui_row_begin(
        ui, &(optics_ui_layout_opts){.padding = optics_ui_insets_all(12.0f), .gap = 12.0f});
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "fa", .width = 120.0f, .height = 28.0f},
                                       .buf = buf_a,
                                       .cap = sizeof buf_a});
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "fb", .width = 120.0f, .height = 28.0f},
                                       .buf = buf_b,
                                       .cap = sizeof buf_b});
    optics_ui_row_end(ui);
    optics_ui_test_end(ui);
    OT_EXPECT(!optics_ui_anim_pending(ui));

    /* 2. Tab traversal (happens in optics_ui_end after widgets built). */
    optics_ui_input tab_in = IN0;
    tab_in.key_count = 1;
    tab_in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_TAB, .pressed = true};
    optics_ui_begin(ui, &tab_in);
    optics_ui_row_begin(
        ui, &(optics_ui_layout_opts){.padding = optics_ui_insets_all(12.0f), .gap = 12.0f});
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "fa", .width = 120.0f, .height = 28.0f},
                                       .buf = buf_a,
                                       .cap = sizeof buf_a});
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "fb", .width = 120.0f, .height = 28.0f},
                                       .buf = buf_b,
                                       .cap = sizeof buf_b});
    optics_ui_row_end(ui);
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_anim_pending(ui));

    /* 3. Click outside any focusable widget clears focus in optics_ui_end. */
    optics_ui_input miss = IN0;
    miss.cursor = (optics_gfx_point){390.0f, 190.0f};
    miss.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    miss.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &miss);
    optics_ui_row_begin(
        ui, &(optics_ui_layout_opts){.padding = optics_ui_insets_all(12.0f), .gap = 12.0f});
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "fa", .width = 120.0f, .height = 28.0f},
                                       .buf = buf_a,
                                       .cap = sizeof buf_a});
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "fb", .width = 120.0f, .height = 28.0f},
                                       .buf = buf_b,
                                       .cap = sizeof buf_b});
    optics_ui_row_end(ui);
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_anim_pending(ui));

    /* Quiet frame after clear settles with no pending animation. */
    optics_ui_begin(ui, &IN0);
    optics_ui_row_begin(
        ui, &(optics_ui_layout_opts){.padding = optics_ui_insets_all(12.0f), .gap = 12.0f});
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "fa", .width = 120.0f, .height = 28.0f},
                                       .buf = buf_a,
                                       .cap = sizeof buf_a});
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "fb", .width = 120.0f, .height = 28.0f},
                                       .buf = buf_b,
                                       .cap = sizeof buf_b});
    optics_ui_row_end(ui);
    optics_ui_test_end(ui);
    OT_EXPECT(!optics_ui_anim_pending(ui));

    optics_ui_release(ui);
}

/* A fixed-width label whose text shrinks still vacates the old glyphs' pixels
 * even though its layout box (`final_rect`) did not change. */
static void test_shrinking_label_damages_vacated_glyphs(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 400,
                                                           .height = 200},
                                 &canvas) == OPTICS_GFX_OK);

    const optics_ui_label_opts long_lbl = {
        .text = "wide label content",
        .box = {.id = "lbl", .width = 240.0f},
    };
    const optics_ui_label_opts short_lbl = {
        .text = "a",
        .box = {.id = "lbl", .width = 240.0f},
    };

    for (int i = 0; i < 3; i++) {
        optics_ui_begin(ui, &IN0);
        optics_ui_label(ui, &long_lbl);
        optics_ui_test_end(ui);
        render_frame(ui, canvas);
    }

    /* Record the wide glyph extent by changing to a same-length string first,
     * then shrink to "a" and verify the damage still spans the wide glyphs. */
    const optics_ui_label_opts long_lbl2 = {
        .text = "wide label contenx",
        .box = {.id = "lbl", .width = 240.0f},
    };
    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &long_lbl2);
    optics_ui_end(ui);
    uint32_t wide_count = 0;
    const optics_gfx_rect *wide_rects = damage_rects(ui, &wide_count);
    OT_EXPECT(wide_count == 1);
    const optics_gfx_rect wide_extent = wide_rects[0];
    {
        optics_ui_scene_snapshot *snap = nullptr;
        OT_EXPECT(optics_ui_snapshot_create(ui, &snap) == OPTICS_GFX_OK);
        OT_EXPECT(optics_ui_snapshot_activate(ui, snap) == OPTICS_GFX_OK);
        optics_ui_snapshot_release(snap);
    }

    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &short_lbl);
    optics_ui_end(ui);
    uint32_t shrink_count = 0;
    const optics_gfx_rect *shrink_rects = damage_rects(ui, &shrink_count);
    OT_EXPECT(shrink_count >= 1);
    bool covers_wide = false;
    for (uint32_t i = 0; i < shrink_count; i++)
        covers_wide |= rect_covers(shrink_rects[i], wide_extent);
    OT_EXPECT(covers_wide);

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

/* Unhovering a stretched selectable row removes its background rect while its
 * icon and text remain — shrinking `node_paint_bounds` without changing
 * `final_rect`. Regional damage must still cover the full row so a damage-
 * scoped repaint erases the outer hover pill instead of leaving a stale frame
 * around the icon+text box. */
static void test_selectable_unhover_erases_full_row_background(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 240,
                                                           .height = 100},
                                 &canvas) == OPTICS_GFX_OK);

    optics_ui_theme theme = optics_ui_theme_dark();
    theme.color_bg = optics_gfx_color_rgba(25, 28, 40, 255);
    theme.color_hover = optics_gfx_color_rgba(255, 255, 255, 48);
    theme.corner_radius = 8.0f;
    optics_ui_set_theme(ui, theme);

    const optics_gfx_color sidebar_bg = optics_gfx_color_rgba(28, 32, 46, 255);
    const optics_ui_input base_in = {.display_size = {240, 100}, .dt_seconds = 0.016f};
    optics_gfx_rect row_rect = {};

    /* Frame 1-2: settle resting state. */
    for (int i = 0; i < 2; i++) {
        optics_ui_begin(ui, &base_in);
        optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.id = "sb", .width = 200.0f},
                                                            .padding = optics_ui_insets_all(6.0f),
                                                            .cross = OPTICS_UI_STRETCH,
                                                            .bg = sidebar_bg});
        optics_ui_response r = optics_ui_selectable(
            ui, &(optics_ui_selectable_opts){.box = {.id = "dl", .height = 30.0f},
                                             .label = "Downloads",
                                             .icon = OPTICS_UI_ICON_CHEVRON_RIGHT,
                                             .icon_size = 18.0f,
                                             .selected = false});
        optics_ui_column_end(ui);
        optics_ui_end(ui);
        row_rect = r.rect;
        optics_ui_scene_snapshot *snap = nullptr;
        OT_EXPECT(optics_ui_snapshot_create(ui, &snap) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_canvas_begin(
                      canvas,
                      &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                     .clear_color = &sidebar_bg}) == OPTICS_GFX_OK);
        OT_EXPECT(optics_ui_snapshot_submit(snap, canvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_ui_snapshot_activate(ui, snap) == OPTICS_GFX_OK);
        optics_ui_snapshot_release(snap);
    }

    /* Frame 3: hover inside "Downloads" and paint regionally. */
    optics_ui_input hover_in = base_in;
    hover_in.cursor = (optics_gfx_point){row_rect.x + 20.0f, row_rect.y + 15.0f};
    optics_ui_begin(ui, &hover_in);
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.id = "sb", .width = 200.0f},
                                                        .padding = optics_ui_insets_all(6.0f),
                                                        .cross = OPTICS_UI_STRETCH,
                                                        .bg = sidebar_bg});
    optics_ui_response hovered =
        optics_ui_selectable(ui, &(optics_ui_selectable_opts){.box = {.id = "dl", .height = 30.0f},
                                                              .label = "Downloads",
                                                              .icon = OPTICS_UI_ICON_CHEVRON_RIGHT,
                                                              .icon_size = 18.0f,
                                                              .selected = false});
    optics_ui_column_end(ui);
    optics_ui_end(ui);
    OT_EXPECT(hovered.hovered);
    {
        uint32_t count = 0;
        const optics_gfx_rect *rects = damage_rects(ui, &count);
        OT_EXPECT(count >= 1);
        optics_ui_scene_snapshot *snap = nullptr;
        OT_EXPECT(optics_ui_snapshot_create(ui, &snap) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_canvas_begin(
                      canvas, &(optics_gfx_canvas_pass_desc){
                                  .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                  .clear_color = &sidebar_bg,
                                  .damage = {.rects = rects, .count = count}}) == OPTICS_GFX_OK);
        OT_EXPECT(optics_ui_snapshot_submit(snap, canvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_ui_snapshot_activate(ui, snap) == OPTICS_GFX_OK);
        optics_ui_snapshot_release(snap);
    }

    /* Confirm the right-side hover fill (outside the icon+text box) actually painted. */
    uint32_t w = 0, h = 0, stride = 0;
    const uint8_t *fb = optics_gfx_canvas_cpu_pixels(canvas, &w, &h, &stride);
    const uint32_t probe_y = (uint32_t)(row_rect.y + row_rect.h * 0.5f);
    const uint32_t probe_left_x = (uint32_t)(row_rect.x + 2.0f);
    const uint32_t probe_right_x = (uint32_t)(row_rect.x + row_rect.w - 4.0f);
    const uint8_t *p_right = fb + (size_t)probe_y * stride + (size_t)probe_right_x * 4;
    OT_EXPECT(p_right[0] > 35);

    /* Frame 4+: move cursor off "Downloads"; damage must cover the entire row
     * while the hover wash eases out, and regional repaint must clear the outer
     * edges back to sidebar_bg once settled. */
    optics_ui_input leave_in = base_in;
    leave_in.cursor = (optics_gfx_point){row_rect.x + 20.0f, row_rect.y + row_rect.h + 10.0f};
    for (int step = 0; step < 60; step++) {
        optics_ui_begin(ui, &leave_in);
        optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.id = "sb", .width = 200.0f},
                                                            .padding = optics_ui_insets_all(6.0f),
                                                            .cross = OPTICS_UI_STRETCH,
                                                            .bg = sidebar_bg});
        optics_ui_response unhovered = optics_ui_selectable(
            ui, &(optics_ui_selectable_opts){.box = {.id = "dl", .height = 30.0f},
                                             .label = "Downloads",
                                             .icon = OPTICS_UI_ICON_CHEVRON_RIGHT,
                                             .icon_size = 18.0f,
                                             .selected = false});
        optics_ui_column_end(ui);
        optics_ui_end(ui);
        OT_EXPECT(!unhovered.hovered);

        uint32_t leave_count = 0;
        const optics_gfx_rect *leave_rects = damage_rects(ui, &leave_count);
        if (step == 0) {
            OT_EXPECT(leave_count >= 1);
            bool covers_row = false;
            for (uint32_t i = 0; i < leave_count; i++)
                covers_row |= rect_covers(leave_rects[i], row_rect);
            OT_EXPECT(covers_row);
        }
        if (leave_count > 0) {
            optics_ui_scene_snapshot *snap = nullptr;
            OT_EXPECT(optics_ui_snapshot_create(ui, &snap) == OPTICS_GFX_OK);
            OT_EXPECT(optics_gfx_canvas_begin(
                          canvas, &(optics_gfx_canvas_pass_desc){
                                      .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                      .clear_color = &sidebar_bg,
                                      .damage = {.rects = leave_rects,
                                                 .count = leave_count}}) == OPTICS_GFX_OK);
            OT_EXPECT(optics_ui_snapshot_submit(snap, canvas) == OPTICS_GFX_OK);
            OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
            OT_EXPECT(optics_ui_snapshot_activate(ui, snap) == OPTICS_GFX_OK);
            optics_ui_snapshot_release(snap);
        }
        if (!optics_ui_anim_pending(ui))
            break;
    }

    fb = optics_gfx_canvas_cpu_pixels(canvas, &w, &h, &stride);
    const uint8_t *pl = fb + (size_t)probe_y * stride + (size_t)probe_left_x * 4;
    const uint8_t *pr = fb + (size_t)probe_y * stride + (size_t)probe_right_x * 4;
    OT_EXPECT(pl[0] == 28 && pl[1] == 32 && pl[2] == 46 && pl[3] == 255);
    OT_EXPECT(pr[0] == 28 && pr[1] == 32 && pr[2] == 46 && pr[3] == 255);

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

/* Clearing a container's background to transparent leaves it with empty
 * `node_paint_bounds`, yet the previously painted background box must still
 * appear in `damage_rects`. */
static void test_container_bg_clear_damages_vacated_box(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    const optics_gfx_color sel = optics_gfx_color_rgba(102, 156, 255, 80);
    optics_ui_begin(ui, &IN0);
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){
                                .box = {.id = "row", .width = 180.0f, .height = 36.0f}, .bg = sel});
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "file.txt"});
    optics_ui_row_end(ui);
    optics_ui_test_end(ui);

    optics_ui_begin(ui, &IN0);
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){
                                .box = {.id = "row", .width = 180.0f, .height = 36.0f}, .bg = 0});
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "file.txt"});
    optics_ui_row_end(ui);
    optics_ui_end(ui);

    uint32_t count = 0;
    const optics_gfx_rect *rects = damage_rects(ui, &count);
    OT_EXPECT(count >= 1);
    const optics_gfx_rect expected = {0, 0, 180.0f, 36.0f};
    bool covered = false;
    for (uint32_t i = 0; i < count; i++)
        covered |= rect_covers(rects[i], expected);
    OT_EXPECT(covered);

    optics_ui_release(ui);
}

/* A FLOW leaf changed on a skipped (unactivated) frame must remain in
 * `damage_rects` on a subsequent frame even when another FLOW leaf changes. */
static void test_skipped_frame_preserves_flow_node_damage(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    /* Establish steady baseline and activate. */
    for (int i = 0; i < 2; i++) {
        optics_ui_begin(ui, &IN0);
        optics_ui_column_begin(ui, &(optics_ui_layout_opts){.gap = 40.0f});
        optics_ui_label(ui, &(optics_ui_label_opts){.box = {.id = "a"}, .text = "alpha"});
        optics_ui_label(ui, &(optics_ui_label_opts){.box = {.id = "b"}, .text = "beta"});
        optics_ui_column_end(ui);
        optics_ui_test_end(ui);
    }

    /* Frame N: mutate A, do NOT activate (simulating a skipped/superseded frame). */
    optics_ui_begin(ui, &IN0);
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.gap = 40.0f});
    optics_ui_label(ui, &(optics_ui_label_opts){.box = {.id = "a"}, .text = "ALPHA"});
    optics_ui_label(ui, &(optics_ui_label_opts){.box = {.id = "b"}, .text = "beta"});
    optics_ui_column_end(ui);
    optics_ui_end(ui);
    uint32_t a_count = 0;
    const optics_gfx_rect *a_rects = damage_rects(ui, &a_count);
    OT_EXPECT(a_count == 1);
    const optics_gfx_rect rect_a = a_rects[0];

    /* Frame N+1: keep A mutated, mutate B. Both A and B must be damaged. */
    optics_ui_begin(ui, &IN0);
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.gap = 40.0f});
    optics_ui_label(ui, &(optics_ui_label_opts){.box = {.id = "a"}, .text = "ALPHA"});
    optics_ui_label(ui, &(optics_ui_label_opts){.box = {.id = "b"}, .text = "BETA"});
    optics_ui_column_end(ui);
    optics_ui_end(ui);
    uint32_t both_count = 0;
    const optics_gfx_rect *both_rects = damage_rects(ui, &both_count);
    OT_EXPECT(both_count >= 2);
    bool covers_a = false;
    for (uint32_t i = 0; i < both_count; i++)
        covers_a |= rect_covers(both_rects[i], rect_a);
    OT_EXPECT(covers_a);

    optics_ui_release(ui);
}

/* Right-aligned (`OPTICS_UI_END`) labels place `rel.x` past the box midpoint;
 * `optics_ui__cmd_rel_rect` must measure width to the trailing edge
 * (`box.w - rel.x`), not `box.w - 2 * rel.x`, which previously collapsed their
 * paint extent to zero. */
static void test_right_aligned_label_reports_localized_damage(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    for (int i = 0; i < 2; i++) {
        optics_ui_begin(ui, &IN0);
        optics_ui_label(ui, &(optics_ui_label_opts){.box = {.id = "sz", .width = 200.0f},
                                                    .text = "12 KB",
                                                    .align = OPTICS_UI_END});
        optics_ui_test_end(ui);
    }

    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){.box = {.id = "sz", .width = 200.0f},
                                                .text = "9 KB",
                                                .align = OPTICS_UI_END});
    optics_ui_end(ui);

    uint32_t count = 0;
    const optics_gfx_rect *rects = damage_rects(ui, &count);
    OT_EXPECT(count == 1);
    if (count == 1) {
        /* Damage must sit on the right side of the 200px box, not fall back to
         * the full 400x200 viewport or collapse to zero. */
        OT_EXPECT(rects[0].x > 100.0f);
        OT_EXPECT(rects[0].x + rects[0].w <= 200.0f);
        OT_EXPECT(rects[0].w > 0.0f && rects[0].w < 100.0f);
    }

    optics_ui_release(ui);
}

/* Multi-line wrapped labels emit lines whose `rel.y` is in the bottom half of
 * the node box; `optics_ui__cmd_rel_rect` must resolve height against
 * `box.h - rel.y` so bottom lines are included in damage bounds. */
static void test_wrapped_label_bottom_lines_reported_in_damage(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_gfx_rect box = {};
    for (int i = 0; i < 2; i++) {
        optics_ui_begin(ui, &IN0);
        optics_ui_label(ui, &(optics_ui_label_opts){
                                .box = {.id = "wrap", .max_width = 90.0f},
                                .text = "alpha beta gamma delta epsilon zeta eta theta",
                                .wrap = true,
                            });
        optics_ui_test_end(ui);
        box = optics_ui_node_bounds(optics_ui_node_first_child(optics_ui_root(ui)));
    }
    OT_EXPECT(box.h > 40.0f);

    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .box = {.id = "wrap", .max_width = 90.0f},
                            .text = "alpha beta gamma delta epsilon zeta eta omega",
                            .wrap = true,
                        });
    optics_ui_end(ui);

    uint32_t count = 0;
    const optics_gfx_rect *rects = damage_rects(ui, &count);
    OT_EXPECT(count >= 1);
    optics_gfx_rect u = {0, 0, 0, 0};
    for (uint32_t i = 0; i < count; i++)
        u = optics_gfx_rect_union(u, rects[i]);
    OT_EXPECT(u.y + u.h >= box.y + box.h - 1.0f);
    OT_EXPECT(u.w <= 95.0f);

    optics_ui_release(ui);
}

/* Regression: switching theme polarity changes `theme.color_bg`, which hosts
 * use as the canvas clear colour and no widget draw command paints. Damage
 * tracking must report the full viewport so regional repaint clears the whole
 * surface rather than cutting light boxes out of a stale dark background. */
static void test_theme_bg_change_damages_full_viewport(void) {
    optics_ui *ui = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    const optics_ui_theme initial_theme = optics_ui_theme_dark();
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){.theme = &initial_theme}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(
        optics_gfx_canvas_create(&(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                                           .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                                           .scale = 1.0f,
                                                           .width = 400,
                                                           .height = 200},
                                 &canvas) == OPTICS_GFX_OK);

    /* Settle in dark theme. */
    for (int i = 0; i < 2; i++) {
        optics_ui_begin(ui, &IN0);
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "Hello"});
        optics_ui_end(ui);
        optics_ui_scene_snapshot *snap = nullptr;
        OT_EXPECT(optics_ui_snapshot_create(ui, &snap) == OPTICS_GFX_OK);
        optics_gfx_color clear = optics_ui_get_theme(ui).color_bg;
        OT_EXPECT(optics_gfx_canvas_begin(canvas, &(optics_gfx_canvas_pass_desc){
                                                      .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                      .clear_color = &clear}) == OPTICS_GFX_OK);
        OT_EXPECT(optics_ui_snapshot_submit(snap, canvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
        OT_EXPECT(optics_ui_snapshot_activate(ui, snap) == OPTICS_GFX_OK);
        optics_ui_snapshot_release(snap);
    }

    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "Hello"});
    optics_ui_end(ui);
    OT_EXPECT(!optics_ui_frame_needs_repaint(ui));

    /* Switch to light theme and repaint regionally using ONLY `damage_rects`. */
    optics_ui_set_theme(ui, optics_ui_theme_default());
    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "Hello"});
    optics_ui_end(ui);

    OT_EXPECT(optics_ui_frame_needs_repaint(ui));
    uint32_t count = 0;
    const optics_gfx_rect *rects = damage_rects(ui, &count);
    OT_EXPECT(count == 1);
    OT_EXPECT(rect_covers(rects[0], (optics_gfx_rect){0, 0, 400, 200}));

    optics_ui_scene_snapshot *snap = nullptr;
    OT_EXPECT(optics_ui_snapshot_create(ui, &snap) == OPTICS_GFX_OK);
    optics_gfx_color light_clear = optics_ui_get_theme(ui).color_bg;
    OT_EXPECT(optics_gfx_canvas_begin(
                  canvas, &(optics_gfx_canvas_pass_desc){
                              .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                              .clear_color = &light_clear,
                              .damage = {.rects = rects, .count = count}}) == OPTICS_GFX_OK);
    OT_EXPECT(optics_ui_snapshot_submit(snap, canvas) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
    OT_EXPECT(optics_ui_snapshot_activate(ui, snap) == OPTICS_GFX_OK);
    optics_ui_snapshot_release(snap);

    /* Bottom-right corner (far from the top-left label) must be cleared to light. */
    uint32_t w = 0, h = 0, stride = 0;
    const uint8_t *fb = optics_gfx_canvas_read_pixels(canvas, &w, &h, &stride);
    const uint8_t *corner = fb + (size_t)190 * stride + (size_t)390 * 4;
    OT_EXPECT(corner[0] > 230 && corner[1] > 230 && corner[2] > 230);

    /* Next steady-state frame settles with zero damage. */
    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "Hello"});
    optics_ui_end(ui);
    OT_EXPECT(!optics_ui_frame_needs_repaint(ui));

    optics_gfx_canvas_release(canvas);
    optics_ui_release(ui);
}

/* Switching theme mid-frame (e.g. inside a button click handler) must request
 * one follow-up frame so widgets built earlier in the pass converge immediately
 * even under reduced motion. */
static void test_mid_frame_theme_change_requests_settle_frame(void) {
    optics_ui *ui = nullptr;
    const optics_ui_theme initial_theme = optics_ui_theme_dark();
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){.theme = &initial_theme}, &ui) == OPTICS_GFX_OK);
    optics_ui_set_reduced_motion(ui, true);

    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "Before"});
    optics_ui_set_theme(ui, optics_ui_theme_default());
    optics_ui_end(ui);
    OT_EXPECT(optics_ui_anim_pending(ui));

    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "Before"});
    optics_ui_end(ui);
    OT_EXPECT(!optics_ui_anim_pending(ui));

    optics_ui_release(ui);
}

/* Scoped theme overrides that restore the opening theme before optics_ui_end
 * leave the frame converged and must not request an infinite follow-up loop. */
static void test_scoped_theme_override_does_not_force_anim_pending(void) {
    optics_ui *ui = nullptr;
    optics_ui_theme dark = optics_ui_theme_dark();
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){.theme = &dark}, &ui) == OPTICS_GFX_OK);
    optics_ui_set_reduced_motion(ui, true);

    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "Header"});
    optics_ui_set_theme(ui, optics_ui_theme_default());
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "Scoped"});
    optics_ui_set_theme(ui, dark);
    optics_ui_end(ui);
    OT_EXPECT(!optics_ui_anim_pending(ui));

    optics_ui_release(ui);
}

static void poison_theme_padding(optics_ui_theme *t, unsigned char fill) {
    unsigned char *bytes = (unsigned char *)t;
    size_t gap_start = offsetof(optics_ui_theme, border_width) + sizeof(t->border_width);
    size_t gap_end = offsetof(optics_ui_theme, font);
    if (gap_end > gap_start)
        memset(bytes + gap_start, fill, gap_end - gap_start);
    gap_start = offsetof(optics_ui_theme, scrollbar_auto_hide) + sizeof(t->scrollbar_auto_hide);
    gap_end = offsetof(optics_ui_theme, slider_track_thickness);
    if (gap_end > gap_start)
        memset(bytes + gap_start, fill, gap_end - gap_start);
    size_t tail_start = offsetof(optics_ui_theme, focus_ring_width) + sizeof(t->focus_ring_width);
    if (sizeof(*t) > tail_start)
        memset(bytes + tail_start, fill, sizeof(*t) - tail_start);
}

/* Struct padding inside optics_ui_theme is unspecified across struct copies
 * and by-value ABI boundaries (C23 6.2.6.1p6). Differing padding bytes in an
 * otherwise identical restored theme must never trigger a spurious settle frame. */
static void test_scoped_theme_override_ignores_padding_bytes(void) {
    optics_ui *ui = nullptr;
    optics_ui_theme dark_a = optics_ui_theme_dark();
    optics_ui_theme dark_b = optics_ui_theme_dark();
    poison_theme_padding(&dark_a, 0xAA);
    poison_theme_padding(&dark_b, 0x55);

    OT_EXPECT(optics_ui_create(&(optics_ui_desc){.theme = &dark_a}, &ui) == OPTICS_GFX_OK);
    optics_ui_set_reduced_motion(ui, true);

    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "Header"});
    optics_ui_set_theme(ui, optics_ui_theme_default());
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "Scoped"});
    optics_ui_set_theme(ui, dark_b);
    optics_ui_end(ui);
    OT_EXPECT(!optics_ui_anim_pending(ui));

    optics_ui_release(ui);
}

int main(void) {
    test_null_safety();
    test_first_frames_repaint_then_settle();
    test_leaf_change_repaints();
    test_place_open_close_repaints();
    test_damage_rect_bounds();
    test_placed_band_damage_rect_bounds();
    test_disjoint_bands_stay_disjoint();
    test_the_list_is_strictly_more_informative_than_its_union();
    test_flow_leaf_reports_its_glyphs_not_its_column();
    test_count_only_query_matches_the_written_list();
    test_centered_text_damage_follows_the_glyphs();
    test_overflow_collapses_to_one_bounding_box();
    test_damage_overflow_without_viewport();
    test_damage_rects_null_safety();
    test_removed_child_repaints_its_vacated_band();
    test_removed_container_repaints_its_children();
    test_departed_damage_is_independent_of_unrelated_content();
    test_tooltip_dismissal_damages_the_below_anchor_band();
    test_tooltip_move_covers_both_boxes();
    test_icon_damage_reaches_past_its_command_rect();
    test_caret_existence_is_not_damage();
    test_caret_flip_is_damage_and_damages_only_its_rect();
    test_caret_clock_live_tracks_focus_and_switch();
    test_host_owned_caret_reports_no_damage_or_clock();
    test_host_caret_does_not_keep_an_unfocused_context_awake();
    test_textfield_blur_erases_outer_focus_border();
    test_focus_transition_requests_followup_frame();
    test_shrinking_label_damages_vacated_glyphs();
    test_selectable_unhover_erases_full_row_background();
    test_container_bg_clear_damages_vacated_box();
    test_skipped_frame_preserves_flow_node_damage();
    test_right_aligned_label_reports_localized_damage();
    test_wrapped_label_bottom_lines_reported_in_damage();
    test_theme_bg_change_damages_full_viewport();
    test_mid_frame_theme_change_requests_settle_frame();
    test_scoped_theme_override_does_not_force_anim_pending();
    test_scoped_theme_override_ignores_padding_bytes();
    return OT_REPORT();
}
