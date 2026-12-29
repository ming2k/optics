/* test_drawlist_hash.c — hash_cmd must cover every pixel-affecting field.
 *
 * subtree_changed is driven by cmd_hash (ADR-0030 damage tracking).
 * hash_cmd once skipped text_weight and the image pointer, so a frame
 * that changed only one of those produced an identical hash and the
 * subtree was wrongly reported unchanged.
 *
 * drawlist.c is compiled into the test binary directly (its symbols
 * are hidden in liboptics_ui) so the test can drive optics_ui__drawlist_push
 * onto a live retained node and read subtree_changed after optics_ui_end.
 */

#include "../../src/internal.h"
#include "../../src/render/drawlist.h"
#include "../../src/store/node.h"
#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui.h>

static const optics_ui_input IN0 = {.display_size = {200, 100}, .dt_seconds = 0.016f};

/* hash_cmd covers the image field for every kind. A RECT command carries the
 * sentinel pointer so it is hashed but never dereferenced: only IMAGE commands
 * enter the frame reference ledger (which retains the image for real). */
static optics_ui_draw_cmd base_cmd(void) {
    return (optics_ui_draw_cmd){
        .kind = OPTICS_UI_DRAW_RECT,
        .rel = {4.0f, 4.0f, 16.0f, 16.0f},
        .color = 0xff112233u,
        .image = (optics_gfx_image *)(uintptr_t)0x1000u, /* hashed, never dereferenced */
    };
}

static optics_gfx_display_list *make_list(float w) {
    optics_gfx_encoder *enc = nullptr;
    if (optics_gfx_encoder_create(&(optics_gfx_encoder_desc){}, &enc) != OPTICS_GFX_OK)
        return nullptr;
    optics_gfx_geometry g = optics_gfx_geom_rect((optics_gfx_rect){0, 0, w, 8});
    optics_gfx_brush b = optics_gfx_brush_solid(0xff00ff00u);
    optics_gfx_encoder_draw_geometry(
        enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &g, .brush = &b});
    optics_gfx_display_list *dl = nullptr;
    if (optics_gfx_encoder_finish(enc, &dl) != OPTICS_GFX_OK)
        dl = nullptr;
    optics_gfx_encoder_destroy(enc);
    return dl;
}

/* Run one frame pushing `cmd` onto the root, return its damage flag. */
static bool frame_with_cmd(optics_ui *ui, optics_ui_draw_cmd cmd) {
    optics_ui_begin(ui, &IN0);
    optics_ui__drawlist_push(ui, optics_ui_root(ui), cmd);
    optics_ui_end(ui);
    optics_ui_node *root = optics_ui_root(ui);
    bool changed = root->subtree_changed;
    /* This unit isolates command hashing and deliberately does not invoke
     * snapshot publication (the fake image pointer must never be dereferenced).
     * Acknowledge the presented baseline exactly as a successful activation
     * would so geometry/command history does not mask the hash assertions. */
    root->render_rect = root->final_rect;
    root->has_render_rect = true;
    root->presented_incarnation = root->incarnation;
    root->presented_cmd_hash = root->cmd_hash;
    root->presented_child_hash = root->child_hash;
    root->presented_opacity = root->opacity;
    return changed;
}

int main(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    /* frame 1: first geometry — always changed */
    OT_EXPECT(frame_with_cmd(ui, base_cmd()) == true);
    /* frame 2: identical command — hash stable, subtree unchanged */
    OT_EXPECT(frame_with_cmd(ui, base_cmd()) == false);

    /* image-pointer-only and image-fit-only changes must mark the subtree
     * changed, and settle back once the change is one frame old */
    optics_ui_draw_cmd cmd = base_cmd();
    cmd.image = (optics_gfx_image *)(uintptr_t)0x2000u;
    OT_EXPECT(frame_with_cmd(ui, cmd) == true);
    OT_EXPECT(frame_with_cmd(ui, cmd) == false);
    cmd.image_fit = OPTICS_UI_IMAGE_CONTAIN;
    OT_EXPECT(frame_with_cmd(ui, cmd) == true);
    OT_EXPECT(frame_with_cmd(ui, cmd) == false);
    cmd.image_fit = OPTICS_UI_IMAGE_COVER;
    OT_EXPECT(frame_with_cmd(ui, cmd) == true);
    OT_EXPECT(frame_with_cmd(ui, cmd) == false);

    /* text_weight-only change on a text command */
    optics_ui_draw_cmd text = {
        .kind = OPTICS_UI_DRAW_TEXT,
        .rel = {0.0f, 0.0f, 40.0f, 12.0f},
        .color = 0xffffffffu,
        .text = "label",
        .text_size = 14.0f,
        .text_weight = 400.0f,
    };
    OT_EXPECT(frame_with_cmd(ui, text) == true);  /* kind/image change too */
    OT_EXPECT(frame_with_cmd(ui, text) == false); /* identical → unchanged */
    text.text_weight = 700.0f;
    OT_EXPECT(frame_with_cmd(ui, text) == true); /* weight-only → changed */
    OT_EXPECT(frame_with_cmd(ui, text) == false);

    /* Foreground-contour changes must invalidate recorded pixels too. */
    text.outline_color = 0x80000000u;
    OT_EXPECT(frame_with_cmd(ui, text) == true);
    OT_EXPECT(frame_with_cmd(ui, text) == false);
    text.outline_width = 0.75f;
    OT_EXPECT(frame_with_cmd(ui, text) == true);
    OT_EXPECT(frame_with_cmd(ui, text) == false);

    /* Per-corner radii, curvature, and huge pill sentinels (FLT_MAX) must hash
     * cleanly without float->uint32 cast UB and trigger damage on any change. */
    optics_ui_draw_cmd rect = {
        .kind = OPTICS_UI_DRAW_RECT,
        .rel = {0.0f, 0.0f, 40.0f, 20.0f},
        .color = 0xffffffffu,
        .corner_radii = optics_gfx_corner_radii_all(4.0f, 0.0f, 8.0f, 0.0f),
        .corner_curvature = 0.0f,
    };
    OT_EXPECT(frame_with_cmd(ui, rect) == true);
    OT_EXPECT(frame_with_cmd(ui, rect) == false);
    rect.corner_radii.tr = 6.0f;
    OT_EXPECT(frame_with_cmd(ui, rect) == true);
    OT_EXPECT(frame_with_cmd(ui, rect) == false);
    rect.corner_curvature = 0.6f;
    OT_EXPECT(frame_with_cmd(ui, rect) == true);
    OT_EXPECT(frame_with_cmd(ui, rect) == false);
    rect.corner_radii = optics_gfx_corner_radii_uniform(1e20f);
    OT_EXPECT(frame_with_cmd(ui, rect) == true);
    OT_EXPECT(frame_with_cmd(ui, rect) == false);

    /* Display lists (ADR-0181): revision 0 keys on list identity, a non-zero
     * revision keys on the revision alone. The caller drops its reference
     * immediately after each push — the frame ledger keeps the list alive. */
    optics_gfx_display_list *a = make_list(10.0f);
    optics_gfx_display_list *b = make_list(20.0f);
    OT_REQUIRE(a && b);
    optics_ui_draw_cmd dl = {.kind = OPTICS_UI_DRAW_DISPLAY_LIST, .display_list = a};
    OT_EXPECT(frame_with_cmd(ui, dl) == true);
    OT_EXPECT(frame_with_cmd(ui, dl) == false);
    dl.display_list = b; /* identity change, revision 0 → changed */
    OT_EXPECT(frame_with_cmd(ui, dl) == true);
    OT_EXPECT(frame_with_cmd(ui, dl) == false);
    dl.display_list_revision = 7;
    OT_EXPECT(frame_with_cmd(ui, dl) == true);
    dl.display_list = a; /* same non-zero revision → caller promises same pixels */
    OT_EXPECT(frame_with_cmd(ui, dl) == false);
    dl.display_list_revision = 8;
    OT_EXPECT(frame_with_cmd(ui, dl) == true);

    /* The ledger holds exactly one reference per command of the live frame
     * and drops it at the next begin. */
    optics_ui_begin(ui, &IN0);
    optics_ui__drawlist_push(ui, optics_ui_root(ui), dl);
    optics_ui__drawlist_push(ui, optics_ui_root(ui), dl);
    OT_EXPECT(ui->frame_ref_count == 2u);
    optics_ui_end(ui);
    OT_EXPECT(ui->frame_ref_count == 2u); /* survives end: snapshots compile after it */
    optics_ui_begin(ui, &IN0);
    OT_EXPECT(ui->frame_ref_count == 0u);
    optics_ui_end(ui);

    optics_gfx_display_list_release(a);
    optics_gfx_display_list_release(b);
    optics_ui_release(ui);
    return OT_REPORT();
}
