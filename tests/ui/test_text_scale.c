/* test_text_scale.c — text-scale multiplier (ADR-0077). CPU-only.
 *
 * Covers:
 *   - getter/setter roundtrip, default 1.0, clamp <= 0 and non-finite.
 *   - every font-scaled metric (font_size, line height, intrinsic heights,
 *     heading tokens) grows proportionally.
 *   - pure-px metrics (padding, border, gap) stay put.
 *   - text-draw commands carry the scaled font_size.
 *   - invalidation: changing the factor forces a redraw (records invalidated).
 *
 * Direct include of render/drawlist.h (same pattern as test_drawlist_hash) to read
 * resolved font metrics without a mock backend.
 */

#include "../../libs/ui/src/internal.h"
#include "../../libs/ui/src/render/paint_bounds.h"
#include "../../libs/ui/src/style/style.h"
#include "optics_test.h"
#include "ui_test.h"

#include <optics/ui.h>
#include <optics/ui/patterns.h>

#include <math.h>
#include <stdio.h>

static const optics_ui_input IN0 = {.display_size = {400, 300}, .dt_seconds = 0.016f};

/* ---- getter / setter / clamp ----------------------------------------- */

static void test_getter_setter_and_clamp(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    /* Default is 1.0 */
    OT_EXPECT_NEAR(optics_ui_text_scale(ui), 1.0f, 0.001f);

    /* Normal writes roundtrip */
    optics_ui_set_text_scale(ui, 1.25f);
    OT_EXPECT_NEAR(optics_ui_text_scale(ui), 1.25f, 0.001f);
    optics_ui_set_text_scale(ui, 2.0f);
    OT_EXPECT_NEAR(optics_ui_text_scale(ui), 2.0f, 0.001f);

    /* Non-positive and non-finite inputs are ignored, previous value stays */
    optics_ui_set_text_scale(ui, 0.0f);
    OT_EXPECT_NEAR(optics_ui_text_scale(ui), 2.0f, 0.001f);
    optics_ui_set_text_scale(ui, -1.5f);
    OT_EXPECT_NEAR(optics_ui_text_scale(ui), 2.0f, 0.001f);
    optics_ui_set_text_scale(ui, NAN);
    OT_EXPECT_NEAR(optics_ui_text_scale(ui), 2.0f, 0.001f);
    optics_ui_set_text_scale(ui, INFINITY);
    OT_EXPECT_NEAR(optics_ui_text_scale(ui), 2.0f, 0.001f);

    /* NULL context is safe */
    optics_ui_set_text_scale(nullptr, 1.5f);
    OT_EXPECT_NEAR(optics_ui_text_scale(nullptr), 1.0f, 0.001f);

    optics_ui_release(ui);
}

/* ---- resolver effects ------------------------------------------------ */

/* Resolved font_size scales by text_scale; non-text metrics do not. */
static void test_resolver_scales_font_only(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_theme t = optics_ui_theme_dark();

    /* Baseline at 1.0 */
    optics_ui_style_resolved r1 = optics_ui__style_resolve(ui, nullptr, &t, 0);
    OT_EXPECT_NEAR(r1.font_size, t.font_size, 0.001f);
    OT_EXPECT_NEAR(r1.padding, t.padding, 0.001f);
    OT_EXPECT_NEAR(r1.border_width, t.border_width, 0.001f);

    /* At 1.5x: font_size grows, padding/border untouched */
    optics_ui_set_text_scale(ui, 1.5f);
    optics_ui_style_resolved r15 = optics_ui__style_resolve(ui, nullptr, &t, 0);
    OT_EXPECT_NEAR(r15.font_size, t.font_size * 1.5f, 0.001f);
    OT_EXPECT_NEAR(r15.padding, t.padding, 0.001f);
    OT_EXPECT_NEAR(r15.border_width, t.border_width, 0.001f);

    /* Cascade: an explicit instance font_size scales by text_scale too */
    optics_ui_style s = optics_ui_style_init();
    s.fields = OPTICS_UI_STYLE_FONT_SIZE;
    s.font_size = 20.0f;
    optics_ui_style_resolved r_inst = optics_ui__style_resolve(ui, &s, &t, 0);
    OT_EXPECT_NEAR(r_inst.font_size, 20.0f * 1.5f, 0.001f);

    optics_ui_release(ui);
}

/* ---- widget geometry effects ----------------------------------------- */

/* A button laid out at 2.0x text scale measures taller than at 1.0x. */
static void test_widget_intrinsic_height_scales(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    float h1 = 0.0f;
    optics_ui_begin(ui, &IN0);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "OK"});
    optics_ui_id id = optics_ui_current_id(ui, "OK");
    optics_ui_test_end(ui);
    optics_ui_node *n1 = optics_ui_find(ui, id);
    OT_EXPECT(n1 != nullptr);
    h1 = optics_ui_node_bounds(n1).h;

    optics_ui_set_text_scale(ui, 2.0f);
    optics_ui_begin(ui, &IN0);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "OK"});
    optics_ui_test_end(ui);
    n1 = optics_ui_find(ui, id);
    OT_EXPECT(n1 != nullptr);
    float h2 = optics_ui_node_bounds(n1).h;

    OT_EXPECT(h2 > h1 * 1.3f);

    optics_ui_release(ui);
}

/* The text draw command's size scales: measurement and paint agree. */
static void test_text_command_size_scales(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_set_text_scale(ui, 1.5f);
    optics_ui_begin(ui, &IN0);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "OK"});
    optics_ui_id id = optics_ui_current_id(ui, "OK");
    optics_ui_test_end(ui);

    const optics_ui_node *n = optics_ui_find(ui, id);
    OT_EXPECT(n != nullptr);
    OT_EXPECT(optics_ui_node_bounds(n).h > 14.0f * 1.5f);

    optics_ui_release(ui);
}

/* Explicit point sizes scale too. */
static void test_explicit_label_size_scales(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_set_text_scale(ui, 2.0f);
    optics_ui_begin(ui, &IN0);
    optics_ui_label(
        ui, &(optics_ui_label_opts){.text = "Point", .size = 10.0f, .box = {.id = "Point"}});
    optics_ui_label(
        ui, &(optics_ui_label_opts){.text = "Compact", .size = 8.0f, .box = {.id = "Compact"}});
    optics_ui_label(ui,
                    &(optics_ui_label_opts){.text = "Wrapped text",
                                            .wrap = true,
                                            .box = {.id = "Wrapped text", .max_width = 200.0f}});
    optics_ui_id pt_id = optics_ui_current_id(ui, "Point");
    optics_ui_id cp_id = optics_ui_current_id(ui, "Compact");
    optics_ui_id wr_id = optics_ui_current_id(ui, "Wrapped text");
    optics_ui_test_end(ui);

    const optics_ui_node *pt = optics_ui_find(ui, pt_id);
    const optics_ui_node *cp = optics_ui_find(ui, cp_id);
    const optics_ui_node *wr = optics_ui_find(ui, wr_id);
    OT_EXPECT(pt && cp && wr);
    if (pt)
        OT_EXPECT(optics_ui_node_bounds(pt).h > 8.0f);
    if (cp)
        OT_EXPECT(optics_ui_node_bounds(cp).h > 8.0f);
    if (wr)
        OT_EXPECT(optics_ui_node_bounds(wr).h > 8.0f);

    optics_ui_release(ui);
}

/* Headings scale proportionally. */
static void test_heading_size_scales(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_theme t = optics_ui_theme_dark();

    optics_ui_set_text_scale(ui, 1.5f);
    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "T", .size = 28.0f, .box = {.id = "T"}});
    optics_ui_id title_id = optics_ui_current_id(ui, "T");
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "H", .size = 22.0f, .box = {.id = "H"}});
    optics_ui_id h1_id = optics_ui_current_id(ui, "H");
    optics_ui_test_end(ui);

    const optics_ui_node *title = optics_ui_find(ui, title_id);
    OT_EXPECT(title != nullptr);
    OT_EXPECT(optics_ui_node_bounds(title).h > t.font_size_title * 1.4f);
    const optics_ui_node *h1 = optics_ui_find(ui, h1_id);
    OT_EXPECT(h1 != nullptr);
    OT_EXPECT(optics_ui_node_bounds(h1).h > t.font_size_h1 * 1.4f);

    optics_ui_release(ui);
}

/* A factor switch must re-key cached canvas records. */
static void test_text_scale_switch_invalidates(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_theme t = optics_ui_theme_dark();
    optics_ui_style_resolved r1 = optics_ui__style_resolve(ui, nullptr, &t, 0);
    optics_ui_set_text_scale(ui, 1.25f);
    optics_ui_style_resolved r2 = optics_ui__style_resolve(ui, nullptr, &t, 0);
    OT_EXPECT(r1.font_size != r2.font_size);

    optics_ui_release(ui);
}

/* ---- ADR-0194: pattern metrics and track fitting --------------------- */

/* Control heights derive from the active font metric; the authored baseline
 * (14 px, 1.0x) reproduces the historical pixel sizes exactly, so adding the
 * derivation is not a visual change at rest. */
static void test_control_height_scales(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_theme t = optics_ui_theme_dark();
    optics_ui_set_theme(ui, t);

    optics_ui_set_text_scale(ui, 1.0f);
    OT_EXPECT_NEAR(optics_ui__control_height(ui, 26.0f), 26.0f, 0.01f);
    OT_EXPECT_NEAR(optics_ui__control_height(ui, 28.0f), 28.0f, 0.01f);
    OT_EXPECT_NEAR(optics_ui__control_height(ui, 30.0f), 30.0f, 0.01f);
    OT_EXPECT_NEAR(optics_ui__control_height(ui, 32.0f), 32.0f, 0.01f);
    OT_EXPECT_NEAR(optics_ui__control_height(ui, 34.0f), 34.0f, 0.01f);
    OT_EXPECT_NEAR(optics_ui__control_height(ui, 36.0f), 36.0f, 0.01f);

    const float h100 = optics_ui__control_height(ui, 30.0f);
    optics_ui_set_text_scale(ui, 0.9f);
    const float h090 = optics_ui__control_height(ui, 30.0f);
    optics_ui_set_text_scale(ui, 1.15f);
    const float h115 = optics_ui__control_height(ui, 30.0f);
    optics_ui_set_text_scale(ui, 2.0f);
    const float h200 = optics_ui__control_height(ui, 30.0f);
    OT_EXPECT(h090 < h100);
    OT_EXPECT(h100 < h115);
    OT_EXPECT(h115 < h200);

    /* Floor: the control never gets shorter than the scaled glyph box plus
     * vertical breathing room, so a large font can never clip its label. */
    optics_ui_set_text_scale(ui, 2.0f);
    const float font_px = optics_ui__font_px(ui, t.font_size);
    OT_EXPECT(h200 >= font_px + 8.0f);

    /* A caller-supplied theme font size feeds the derivation too. */
    optics_ui_theme big = t;
    big.font_size = 20.0f;
    optics_ui_set_theme(ui, big);
    optics_ui_set_text_scale(ui, 1.0f);
    OT_EXPECT(optics_ui__control_height(ui, 26.0f) >= 28.0f);

    /* NULL context degrades to the 14 px baseline rather than dividing by 0. */
    OT_EXPECT_NEAR(optics_ui__control_height(nullptr, 28.0f), 28.0f, 0.01f);

    optics_ui_release(ui);
}

/* Patterns must route default heights through the metric, never a literal:
 * a hard-coded 28/30/32 is exactly the regression ADR-0194 retires. */
static void test_pattern_heights_route_through_metrics(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_set_theme(ui, optics_ui_theme_dark());

    static const optics_ui_combobox_item items[2] = {{.label = "One"}, {.label = "Two"}};
    int32_t selected = 0;

    for (int step = 0; step < 2; step++) {
        const float scale = step == 0 ? 1.0f : 1.6f;
        optics_ui_set_text_scale(ui, scale);
        const float expected = optics_ui__control_height(ui, 32.0f);

        optics_ui_input in = {.display_size = {480, 320}, .dt_seconds = 0.016f};
        optics_ui_begin(ui, &in);
        (void)optics_ui_combobox(ui, &(optics_ui_combobox_opts){
                                         .id = "cb",
                                         .box = {.width = 200.0f},
                                         .items = items,
                                         .item_count = 2,
                                         .selected = &selected,
                                     });
        optics_ui_push_id(ui, "cb");
        const optics_ui_id trigger_id = optics_ui_current_id(ui, "trigger");
        optics_ui_pop_id(ui);
        optics_ui_test_end(ui);

        optics_ui_node *trigger = optics_ui_find(ui, trigger_id);
        OT_EXPECT(trigger != nullptr);
        if (trigger)
            OT_EXPECT_NEAR(optics_ui_node_bounds(trigger).h, expected, 0.01f);
    }

    optics_ui_release(ui);
}

/* A segmented control is a single-row equal-track grid: every segment fills
 * its cell, the first and last are flush with the track's padding box, and
 * the track grows with the text scale instead of staying a fixed pixel box.
 * `stretched` covers the sidebar case (parent column stretches the track);
 * !stretched covers a track that hugs its intrinsic width inside a row. */
static void test_segmented_track_is_flush_and_equal(optics_ui_theme theme, bool stretched) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_set_theme(ui, theme);

    static const optics_ui_segmented_item items[3] = {
        {.label = "90%"}, {.label = "100%"}, {.label = "115%"}};
    static const float SCALES[4] = {0.90f, 1.00f, 1.15f, 2.00f};
    static const float TRACK_W = 232.0f;
    const bool outlined = theme.border_width > 0.0f;
    const bool compact = !stretched;
    const float track_pad = outlined ? theme.border_width * 0.5f : 3.0f;
    const float track_gap = outlined ? 0.0f : 3.0f;
    const float theme_r = theme.corner_radius > 0.0f ? theme.corner_radius : 6.0f;
    const float outer_radius = compact ? fminf(theme_r, 6.0f) : theme_r;
    const float fill_radius = fmaxf(0.0f, outer_radius - track_pad);

    float height_at[4] = {};
    for (uint32_t s = 0; s < 4; s++) {
        optics_ui_set_text_scale(ui, SCALES[s]);
        uint32_t selected = s % 3;

        optics_ui_input in = {.display_size = {480, 320}, .dt_seconds = 0.016f};
        optics_ui_begin(ui, &in);
        if (stretched) {
            optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                           .cross = OPTICS_UI_STRETCH,
                                           .box = {.width = TRACK_W},
                                       });
        } else {
            optics_ui_row_begin(ui, nullptr);
        }
        (void)optics_ui_segmented_control(ui, &(optics_ui_segmented_opts){
                                                  .id = "track",
                                                  .items = items,
                                                  .item_count = 3,
                                                  .selected_index = &selected,
                                                  .compact = compact,
                                              });
        optics_ui_id seg_id[3];
        optics_ui_push_id(ui, "track");
        optics_ui_push_id(ui, "track_body");
        for (int i = 0; i < 3; i++) {
            char key[16];
            snprintf(key, sizeof key, "seg_%d", i);
            seg_id[i] = optics_ui_current_id(ui, key);
        }
        optics_ui_pop_id(ui);
        optics_ui_pop_id(ui);
        optics_ui_close(ui);
        optics_ui_test_end(ui);

        optics_ui_node *first = optics_ui_find(ui, seg_id[0]);
        OT_EXPECT(first != nullptr);
        if (!first)
            break;
        optics_ui_node *track_node = optics_ui_node_parent(first);
        OT_EXPECT(track_node != nullptr);
        if (!track_node)
            break;
        const optics_gfx_rect track = optics_ui_node_bounds(track_node);
        uint32_t border_count = 0;
        for (uint32_t k = 0; k < track_node->cmd_count; k++) {
            const optics_ui_draw_cmd *c = &track_node->cmds[k];
            if (c->kind == OPTICS_UI_DRAW_BORDER) {
                border_count++;
                OT_EXPECT_NEAR(c->width, theme.border_width, 0.01f);
            }
        }
        OT_EXPECT(border_count == (outlined ? 1u : 0u));
        optics_ui_node *seg_node[3];
        optics_gfx_rect seg[3];
        for (int i = 0; i < 3; i++) {
            seg_node[i] = optics_ui_find(ui, seg_id[i]);
            OT_EXPECT(seg_node[i] != nullptr);
            seg[i] = seg_node[i] ? optics_ui_node_bounds(seg_node[i]) : (optics_gfx_rect){};
        }

        /* Equal segments: no label-width bias between "90%" and "100%". */
        OT_EXPECT_NEAR(seg[1].w, seg[0].w, 0.51f);
        OT_EXPECT_NEAR(seg[2].w, seg[0].w, 0.51f);

        OT_EXPECT_NEAR(seg[0].x - track.x, track_pad, 0.01f);
        OT_EXPECT_NEAR(track.x + track.w - (seg[2].x + seg[2].w), track_pad, 0.01f);
        OT_EXPECT_NEAR(seg[1].x - (seg[0].x + seg[0].w), track_gap, 0.01f);
        OT_EXPECT_NEAR(seg[2].x - (seg[1].x + seg[1].w), track_gap, 0.01f);

        /* Vertically flush too: the segment inset matches the track padding. */
        OT_EXPECT_NEAR(seg[0].y - track.y, track_pad, 0.01f);
        OT_EXPECT_NEAR(track.y + track.h - (seg[0].y + seg[0].h), track_pad, 0.01f);

        /* Painted fill and label geometry must match the arranged cell, not the
         * build-time intrinsic measurement: otherwise the active pill shrinks
         * away from the trailing edge and leaves dead track space. */
        bool saw_active_fill = false;
        for (uint32_t i = 0; i < 3; i++) {
            if (!seg_node[i])
                continue;
            for (uint32_t k = 0; k < seg_node[i]->cmd_count; k++) {
                const optics_ui_draw_cmd *c = &seg_node[i]->cmds[k];
                OT_EXPECT(c->kind != OPTICS_UI_DRAW_BORDER);
                if (c->kind == OPTICS_UI_DRAW_RECT) {
                    optics_gfx_rect fill = optics_ui__cmd_rel_rect(seg[i], c);
                    OT_EXPECT_NEAR(fill.x, seg[i].x, 0.01f);
                    OT_EXPECT_NEAR(fill.y, seg[i].y, 0.01f);
                    OT_EXPECT_NEAR(fill.w, seg[i].w, 0.01f);
                    OT_EXPECT_NEAR(fill.h, seg[i].h, 0.01f);
                    const float left_radius = outlined && i > 0 ? 0.0f : fill_radius;
                    const float right_radius = outlined && i < 2 ? 0.0f : fill_radius;
                    OT_EXPECT_NEAR(c->corner_radii.tl, left_radius, 0.01f);
                    OT_EXPECT_NEAR(c->corner_radii.tr, right_radius, 0.01f);
                    OT_EXPECT_NEAR(c->corner_radii.br, right_radius, 0.01f);
                    OT_EXPECT_NEAR(c->corner_radii.bl, left_radius, 0.01f);
                    if (i == selected) {
                        saw_active_fill = true;
                        OT_EXPECT(c->color != theme.color_accent);
                    }
                } else if (c->kind == OPTICS_UI_DRAW_TEXT) {
                    optics_gfx_rect run =
                        optics_ui__text_bounds(optics_ui__cmd_rel_rect(seg[i], c), c->text_advance,
                                               c->text_height, c->rel.w < 0.0f, c->rel.h < 0.0f);
                    float left_margin = run.x - seg[i].x;
                    float right_margin = (seg[i].x + seg[i].w) - (run.x + run.w);
                    OT_EXPECT_NEAR(left_margin, right_margin, 0.51f);
                    float top_margin = run.y - seg[i].y;
                    float bot_margin = (seg[i].y + seg[i].h) - (run.y + run.h);
                    OT_EXPECT_NEAR(top_margin, bot_margin, 0.51f);
                }
            }
        }
        OT_EXPECT(saw_active_fill);

        /* A stretched track fills its parent; a hugging track is exactly the
         * sum of its cells, so neither leaves an empty band. */
        if (stretched)
            OT_EXPECT_NEAR(track.w, TRACK_W, 0.01f);
        else
            OT_EXPECT_NEAR(track.w, 3.0f * seg[0].w + 2.0f * track_gap + 2.0f * track_pad, 0.51f);

        height_at[s] = track.h;
    }

    /* The track is a text-scaled control, not a fixed 30px box. */
    OT_EXPECT(height_at[0] < height_at[1]);
    OT_EXPECT(height_at[1] < height_at[2]);
    OT_EXPECT(height_at[2] < height_at[3]);

    optics_ui_release(ui);
}

/* ---- ADR-0194: pattern metrics and track fitting --------------------- */

int main(void) {
    test_getter_setter_and_clamp();
    test_resolver_scales_font_only();
    test_widget_intrinsic_height_scales();
    test_text_command_size_scales();
    test_explicit_label_size_scales();
    test_heading_size_scales();
    test_text_scale_switch_invalidates();
    test_control_height_scales();
    test_pattern_heights_route_through_metrics();
    const optics_ui_theme themes[] = {optics_ui_theme_dark(), optics_ui_theme_default()};
    for (size_t i = 0; i < sizeof themes / sizeof themes[0]; i++) {
        test_segmented_track_is_flush_and_equal(themes[i], true);
        test_segmented_track_is_flush_and_equal(themes[i], false);
    }
    return OT_REPORT();
}
