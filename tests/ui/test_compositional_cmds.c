/* test_compositional_cmds.c — the command stream behind ADR-0180 / ADR-0181.
 *
 * White-box (reads node draw commands through the internal header, links the
 * public library only):
 *   - ELLIPSIS is fitted after layout against the SOLVED box: a run a flex
 *     parent shrinks is truncated in the very first frame, a run whose box
 *     grows back is restored in the same frame, trailing-aligned runs follow
 *     the final rect, and custom skins get the same policy through
 *     optics_ui_skin_text.
 *   - Container shadows / selective borders reach the command stream with a
 *     paint extent that covers the blurred halo (damage must not under-report).
 *   - Viewport display lists and images are retained by ui for the frame, so
 *     a caller may release theirs right after the build call.
 */

#include "../../libs/ui/src/internal.h"
#include "../../libs/ui/src/render/paint_bounds.h"
#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui.h>
#include <string.h>

static const char LONG_TEXT[] = "The quick brown fox jumps over the lazy dog, twice over";
static const char ELLIPSIS[] = "\xe2\x80\xa6";

static const optics_ui_draw_cmd *find_cmd(const optics_ui_node *n, optics_ui_draw_kind kind) {
    for (uint32_t i = 0; n && i < n->cmd_count; i++)
        if (n->cmds[i].kind == kind)
            return &n->cmds[i];
    return nullptr;
}

static bool ends_with_ellipsis(const char *s) {
    size_t n = strlen(s);
    return n >= 3 && memcmp(s + n - 3, ELLIPSIS, 3) == 0;
}

/* The fitted run is a proper prefix of the source followed by U+2026. */
static bool is_ellipsized_prefix(const char *run, const char *source) {
    if (!ends_with_ellipsis(run))
        return false;
    size_t keep = strlen(run) - 3;
    return keep < strlen(source) && memcmp(run, source, keep) == 0;
}

static optics_ui_node *nth_child(optics_ui_node *parent, int index) {
    optics_ui_node *c = optics_ui_node_first_child(parent);
    while (c && index-- > 0)
        c = optics_ui_node_next_sibling(c);
    return c;
}

/* Row of `row_w` px: an ELLIPSIS label that flexes, then a fixed 60px button. */
static optics_ui_node *build_shrunk_label(optics_ui *ui, float row_w, optics_ui_align align) {
    optics_ui_input in = {.display_size = {800, 200}, .dt_seconds = 0.016f};
    optics_ui_begin(ui, &in);
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.box = {.id = "row", .width = row_w}});
    (void)optics_ui_label(ui, &(optics_ui_label_opts){
                                  .box = {.id = "title", .flex = 1.0f},
                                  .text = LONG_TEXT,
                                  .align = align,
                                  .overflow = OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS,
                              });
    (void)optics_ui_button(
        ui, &(optics_ui_button_opts){.box = {.id = "go", .width = 60.0f}, .label = "Go"});
    optics_ui_row_end(ui);
    optics_ui_test_end(ui);
    return nth_child(nth_child(optics_ui_root(ui), 0), 0);
}

static void test_ellipsis_fits_solved_box_on_first_frame(void) {
    optics_ui *ui = nullptr;
    OT_REQUIRE(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_node *label = build_shrunk_label(ui, 220.0f, OPTICS_UI_START);
    OT_REQUIRE(label != nullptr);
    const optics_gfx_rect box = label->final_rect;
    /* Layout still measures the full text: the parent did the shrinking. */
    OT_EXPECT(label->measured.x > box.w);

    const optics_ui_draw_cmd *t = find_cmd(label, OPTICS_UI_DRAW_TEXT);
    OT_REQUIRE(t != nullptr);
    OT_EXPECT(is_ellipsized_prefix(t->text, LONG_TEXT));
    OT_EXPECT(t->text_advance > 0.0f);
    OT_EXPECT(t->text_advance <= box.w - t->text_fit_inset + 0.01f);

    /* Steady state: an identical frame produces an identical command hash. */
    label = build_shrunk_label(ui, 220.0f, OPTICS_UI_START);
    OT_EXPECT(label->cmd_hash == label->last_cmd_hash);

    /* The box grows back: the same frame paints the whole run again. */
    label = build_shrunk_label(ui, 780.0f, OPTICS_UI_START);
    t = find_cmd(label, OPTICS_UI_DRAW_TEXT);
    OT_REQUIRE(t != nullptr);
    OT_EXPECT(!ends_with_ellipsis(t->text));
    OT_EXPECT(strcmp(t->text, LONG_TEXT) == 0);
    OT_EXPECT(label->cmd_hash != label->last_cmd_hash);

    optics_ui_release(ui);
}

static void test_ellipsis_trailing_alignment_follows_final_rect(void) {
    optics_ui *ui = nullptr;
    OT_REQUIRE(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_node *label = build_shrunk_label(ui, 240.0f, OPTICS_UI_END);
    OT_REQUIRE(label != nullptr);
    const optics_ui_draw_cmd *t = find_cmd(label, OPTICS_UI_DRAW_TEXT);
    OT_REQUIRE(t != nullptr);
    OT_EXPECT(is_ellipsized_prefix(t->text, LONG_TEXT));
    OT_EXPECT_NEAR(t->rel.w, t->text_advance, 0.01f);

    const optics_gfx_rect box = label->final_rect;
    const optics_gfx_rect run =
        optics_ui__text_bounds(optics_ui__cmd_rel_rect(box, t), t->text_advance, t->text_height,
                               t->rel.w < 0.0f, t->rel.h < 0.0f);
    const float trailing_pad = t->text_fit_inset * 0.5f;
    OT_EXPECT_NEAR(run.x + run.w, box.x + box.w - trailing_pad, 0.5f);
    OT_EXPECT(run.x >= box.x - 0.01f);

    optics_ui_release(ui);
}

static void test_ellipsis_fits_short_text_unchanged(void) {
    optics_ui *ui = nullptr;
    OT_REQUIRE(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_input in = {.display_size = {800, 200}, .dt_seconds = 0.016f};
    optics_ui_begin(ui, &in);
    (void)optics_ui_label(ui,
                          &(optics_ui_label_opts){.box = {.id = "short", .width = 300.0f},
                                                  .text = "Fits",
                                                  .overflow = OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS});
    optics_ui_test_end(ui);
    const optics_ui_draw_cmd *t = find_cmd(nth_child(optics_ui_root(ui), 0), OPTICS_UI_DRAW_TEXT);
    OT_REQUIRE(t != nullptr);
    OT_EXPECT(strcmp(t->text, "Fits") == 0);
    optics_ui_release(ui);
}

static void test_selectable_ellipsis_reserves_icon_column(void) {
    optics_ui *ui = nullptr;
    OT_REQUIRE(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_input in = {.display_size = {800, 200}, .dt_seconds = 0.016f};
    optics_ui_begin(ui, &in);
    (void)optics_ui_selectable(ui, &(optics_ui_selectable_opts){
                                       .box = {.id = "row", .width = 140.0f, .height = 28.0f},
                                       .label = LONG_TEXT,
                                       .icon = OPTICS_UI_ICON_CHEVRON_RIGHT,
                                       .overflow = OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS,
                                   });
    optics_ui_test_end(ui);
    optics_ui_node *row = nth_child(optics_ui_root(ui), 0);
    const optics_ui_draw_cmd *t = find_cmd(row, OPTICS_UI_DRAW_TEXT);
    const optics_ui_draw_cmd *icon = find_cmd(row, OPTICS_UI_DRAW_ICON);
    OT_REQUIRE(t != nullptr && icon != nullptr);
    OT_EXPECT(is_ellipsized_prefix(t->text, LONG_TEXT));
    /* The text column starts after the icon; the fit inset accounts for it. */
    OT_EXPECT(t->text_fit_inset >= icon->rel.x + icon->rel.w);
    OT_EXPECT(t->rel.x + t->text_advance <= row->final_rect.w + 0.01f);
    optics_ui_release(ui);
}

/* A custom label skin receives the caller's policy and forwards it. */
static void ellipsis_forwarding_skin(optics_ui *ui, optics_ui_node *node,
                                     const optics_ui_widget_record *rec) {
    optics_ui_skin_text(ui, &(optics_ui_skin_text_opts){.node = node,
                                                        .rel = {4.0f, 0.0f, 0.0f, -1.0f},
                                                        .color = 0xffffffffu,
                                                        .utf8 = rec->content.label,
                                                        .size_px = 14.0f,
                                                        .overflow = rec->content.overflow,
                                                        .fit_inset = 8.0f});
}

static void test_custom_skin_text_honours_overflow(void) {
    optics_ui *ui = nullptr;
    OT_REQUIRE(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_set_skin(ui, OPTICS_UI_WIDGET_LABEL, ellipsis_forwarding_skin);
    optics_ui_input in = {.display_size = {800, 200}, .dt_seconds = 0.016f};
    optics_ui_begin(ui, &in);
    (void)optics_ui_label(ui,
                          &(optics_ui_label_opts){.box = {.id = "skinned", .width = 120.0f},
                                                  .text = LONG_TEXT,
                                                  .overflow = OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS});
    optics_ui_test_end(ui);
    optics_ui_node *n = nth_child(optics_ui_root(ui), 0);
    const optics_ui_draw_cmd *t = find_cmd(n, OPTICS_UI_DRAW_TEXT);
    OT_REQUIRE(t != nullptr);
    OT_EXPECT(is_ellipsized_prefix(t->text, LONG_TEXT));
    OT_EXPECT(t->text_advance <= n->final_rect.w - 8.0f + 0.01f);
    optics_ui_release(ui);
}

static void test_shadow_and_edges_reach_the_command_stream(void) {
    optics_ui *ui = nullptr;
    OT_REQUIRE(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_input in = {.display_size = {400, 300}, .dt_seconds = 0.016f};
    const optics_ui_shadow shadow = {
        .offset_y = 4.0f, .blur = 10.0f, .spread = 2.0f, .color = 0x40000000u};
    optics_ui_begin(ui, &in);
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .box = {.id = "card", .width = 200.0f, .height = 100.0f},
                                   .bg = 0xff202020u,
                                   .border = 0xff808080u,
                                   .border_width = 1.0f,
                                   .border_edges = OPTICS_UI_EDGE_BOTTOM,
                                   .shadow = shadow,
                               });
    optics_ui_column_end(ui);
    optics_ui_test_end(ui);

    optics_ui_node *card = nth_child(optics_ui_root(ui), 0);
    OT_REQUIRE(card != nullptr && card->cmd_count == 3u);
    /* Painter's order: shadow under fill under border. */
    OT_EXPECT(card->cmds[0].kind == OPTICS_UI_DRAW_SHADOW);
    OT_EXPECT(card->cmds[1].kind == OPTICS_UI_DRAW_RECT);
    OT_EXPECT(card->cmds[2].kind == OPTICS_UI_DRAW_BORDER);
    OT_EXPECT(card->cmds[2].border_edges == OPTICS_UI_EDGE_BOTTOM);

    /* The damage extent covers offset + blur + spread on every side. */
    const optics_gfx_rect box = card->final_rect;
    const optics_gfx_rect e = optics_ui__cmd_paint_extent(box, &card->cmds[0]);
    OT_EXPECT(e.x <= box.x - shadow.blur - shadow.spread);
    OT_EXPECT(e.y + e.h >= box.y + box.h + shadow.offset_y + shadow.blur + shadow.spread);
    OT_EXPECT(e.x + e.w >= box.x + box.w + shadow.blur + shadow.spread);

    /* A shadow with no blur or no alpha emits nothing. */
    optics_ui_begin(ui, &in);
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .box = {.id = "card", .width = 200.0f, .height = 100.0f},
                                   .shadow = {.blur = 0.0f, .color = 0x40000000u},
                               });
    optics_ui_column_end(ui);
    optics_ui_test_end(ui);
    card = nth_child(optics_ui_root(ui), 0);
    OT_EXPECT(find_cmd(card, OPTICS_UI_DRAW_SHADOW) == nullptr);

    optics_ui_release(ui);
}

static optics_gfx_display_list *make_list(void) {
    optics_gfx_encoder *enc = nullptr;
    if (optics_gfx_encoder_create(&(optics_gfx_encoder_desc){}, &enc) != OPTICS_GFX_OK)
        return nullptr;
    optics_gfx_geometry g = optics_gfx_geom_rect((optics_gfx_rect){0, 0, 32, 16});
    optics_gfx_brush b = optics_gfx_brush_solid(0xff3080f0u);
    optics_gfx_encoder_draw_geometry(
        enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &g, .brush = &b});
    optics_gfx_display_list *dl = nullptr;
    if (optics_gfx_encoder_finish(enc, &dl) != OPTICS_GFX_OK)
        dl = nullptr;
    optics_gfx_encoder_destroy(enc);
    return dl;
}

/* The Rust binding drops its DisplayList at the end of the build closure —
 * before optics_ui_end and before the snapshot compiles the frame. ui's own
 * reference must carry the list across that gap (an ASan build turns any
 * regression here into a heap-use-after-free report). */
static void test_viewport_list_outlives_caller_reference(void) {
    optics_ui *ui = nullptr;
    OT_REQUIRE(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_input in = {.display_size = {400, 300}, .dt_seconds = 0.016f};

    for (int frame = 0; frame < 3; frame++) {
        optics_ui_begin(ui, &in);
        OT_EXPECT(ui->frame_ref_count == 0u);
        optics_gfx_display_list *dl = make_list();
        OT_REQUIRE(dl != nullptr);
        (void)optics_ui_viewport(ui, &(optics_ui_viewport_opts){
                                         .box = {.id = "canvas", .width = 120.0f, .height = 80.0f},
                                         .list = dl,
                                         .revision = (uint64_t)frame + 1u});
        optics_gfx_display_list_release(dl); /* the caller is done with it */
        OT_EXPECT(ui->frame_ref_count == 1u);
        optics_ui_end(ui);

        optics_ui_scene_snapshot *snap = nullptr;
        OT_EXPECT(optics_ui_snapshot_create(ui, &snap) == OPTICS_GFX_OK);
        OT_REQUIRE(snap != nullptr);
        OT_EXPECT(optics_ui_snapshot_activate(ui, snap) == OPTICS_GFX_OK);
        optics_ui_snapshot_release(snap);
    }

    /* The viewport's paint extent is its own rect: the list is clipped to it. */
    optics_ui_node *vp = nth_child(optics_ui_root(ui), 0);
    const optics_ui_draw_cmd *c = find_cmd(vp, OPTICS_UI_DRAW_DISPLAY_LIST);
    OT_REQUIRE(c != nullptr);
    const optics_gfx_rect e = optics_ui__cmd_paint_extent(vp->final_rect, c);
    OT_EXPECT_NEAR(e.w, vp->final_rect.w, 0.01f);
    OT_EXPECT_NEAR(e.h, vp->final_rect.h, 0.01f);

    optics_ui_release(ui); /* drops the last frame's reference */
}

static void test_has_open_overlay(void) {
    optics_ui *ui = nullptr;
    OT_REQUIRE(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_input in = {.display_size = {400, 300}, .dt_seconds = 0.016f};
    OT_EXPECT(!optics_ui_has_open_overlay(nullptr));
    optics_ui_begin(ui, &in);
    OT_EXPECT(!optics_ui_has_open_overlay(ui));
    optics_ui_place_open(ui, "menu");
    OT_EXPECT(optics_ui_has_open_overlay(ui));
    optics_ui_place_close(ui, "menu");
    OT_EXPECT(!optics_ui_has_open_overlay(ui));
    optics_ui_place_open(ui, "a");
    optics_ui_place_open(ui, "b");
    optics_ui_place_close_all(ui);
    OT_EXPECT(!optics_ui_has_open_overlay(ui));
    optics_ui_test_end(ui);
    optics_ui_release(ui);
}

int main(void) {
    test_ellipsis_fits_solved_box_on_first_frame();
    test_ellipsis_trailing_alignment_follows_final_rect();
    test_ellipsis_fits_short_text_unchanged();
    test_selectable_ellipsis_reserves_icon_column();
    test_custom_skin_text_honours_overflow();
    test_shadow_and_edges_reach_the_command_stream();
    test_viewport_list_outlives_caller_reference();
    test_has_open_overlay();
    return OT_REPORT();
}
