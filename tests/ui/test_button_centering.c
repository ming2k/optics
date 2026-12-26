/* test_button_centering.c — a stretched button must keep its label
 * vertically centred in the RESOLVED node box. CPU-only.
 */

#include "../../libs/ui/src/render/paint_bounds.h"
#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui.h>

static const optics_ui_input IN0 = {.display_size = {200, 100}, .dt_seconds = 0.016f};

static const optics_ui_draw_cmd *first_text_cmd(const optics_ui_node *n) {
    if (!n)
        return nullptr;
    for (uint32_t i = 0; i < n->cmd_count; i++)
        if (n->cmds[i].kind == OPTICS_UI_DRAW_TEXT)
            return &n->cmds[i];
    return nullptr;
}

int main(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    /* A 60px cross-stretching row arranges the button well above its
     * intrinsic padded height (13px text + 2×12 pad = 37px). */
    optics_ui_begin(ui, &IN0);
    optics_ui_row_begin(ui,
                        &(optics_ui_layout_opts){.box.height = 60.0f, .cross = OPTICS_UI_STRETCH});
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "stretched"});
    optics_ui_close(ui);
    optics_ui_test_end(ui);

    optics_ui_node *row = optics_ui_node_first_child(optics_ui_root(ui));
    optics_ui_node *button = optics_ui_node_first_child(row);
    OT_EXPECT(button != nullptr);
    optics_gfx_rect r = optics_ui_node_bounds(button);
    OT_EXPECT_NEAR(r.h, 60.0f, 0.01f); /* actually stretched taller than measured */

    const optics_ui_draw_cmd *cmd = first_text_cmd(button);
    OT_EXPECT(cmd != nullptr);
    if (cmd) {
        optics_gfx_rect run =
            optics_ui__text_bounds(optics_ui__cmd_rel_rect(r, cmd), cmd->text_advance,
                                   cmd->text_height, cmd->rel.w < 0.0f, cmd->rel.h < 0.0f);
        OT_EXPECT_NEAR((run.x - r.x) + (run.x + run.w - (r.x + r.w)), 0.0f, 0.5f);
        OT_EXPECT_NEAR((run.y - r.y) + (run.y + run.h - (r.y + r.h)), 0.0f, 0.5f);
    }
    for (uint32_t i = 0; i < button->cmd_count; i++) {
        if (button->cmds[i].kind == OPTICS_UI_DRAW_RECT) {
            optics_gfx_rect fill = optics_ui__cmd_rel_rect(r, &button->cmds[i]);
            OT_EXPECT_NEAR(fill.x, r.x, 0.01f);
            OT_EXPECT_NEAR(fill.y, r.y, 0.01f);
            OT_EXPECT_NEAR(fill.w, r.w, 0.01f);
            OT_EXPECT_NEAR(fill.h, r.h, 0.01f);
        }
    }

    /* Unstretched, the resolved box equals the measured one. */
    optics_ui_begin(ui, &IN0);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "loose"});
    optics_ui_test_end(ui);
    optics_ui_node *loose = optics_ui_node_first_child(optics_ui_root(ui));
    OT_EXPECT(loose != nullptr);
    const optics_ui_draw_cmd *loose_cmd = first_text_cmd(loose);
    OT_EXPECT(loose_cmd != nullptr);

    /* Icon-only and icon+label stretched buttons must keep their icons and
     * labels centred in the resolved box, not the build-time intrinsic size. */
    optics_ui_begin(ui, &IN0);
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.box = {.width = 160.0f, .height = 60.0f},
                                                     .cross = OPTICS_UI_STRETCH});
    optics_ui_flex(ui, 1.0f);
    optics_ui_button(ui,
                     &(optics_ui_button_opts){.box.id = "icon_only", .icon = OPTICS_UI_ICON_CHECK});
    optics_ui_flex(ui, 1.0f);
    optics_ui_button(ui, &(optics_ui_button_opts){
                             .box.id = "icon_label", .icon = OPTICS_UI_ICON_CHECK, .label = "OK"});
    optics_ui_close(ui);
    optics_ui_test_end(ui);

    optics_ui_node *icon_row = optics_ui_node_first_child(optics_ui_root(ui));
    optics_ui_node *icon_only = optics_ui_node_first_child(icon_row);
    optics_ui_node *icon_label = icon_only ? icon_only->next_sibling : nullptr;
    OT_EXPECT(icon_only != nullptr && icon_label != nullptr);
    if (icon_only) {
        optics_gfx_rect ir = optics_ui_node_bounds(icon_only);
        OT_EXPECT(ir.w > 40.0f && ir.h > 40.0f);
        bool saw_icon = false;
        for (uint32_t i = 0; i < icon_only->cmd_count; i++) {
            if (icon_only->cmds[i].kind == OPTICS_UI_DRAW_ICON) {
                optics_gfx_rect g = optics_ui__cmd_rel_rect(ir, &icon_only->cmds[i]);
                OT_EXPECT_NEAR((g.x - ir.x) + (g.x + g.w - (ir.x + ir.w)), 0.0f, 0.5f);
                OT_EXPECT_NEAR((g.y - ir.y) + (g.y + g.h - (ir.y + ir.h)), 0.0f, 0.5f);
                saw_icon = true;
            }
        }
        OT_EXPECT(saw_icon);
    }
    if (icon_label) {
        optics_gfx_rect lr = optics_ui_node_bounds(icon_label);
        OT_EXPECT(lr.h > 40.0f);
        bool saw_icon = false;
        bool saw_text = false;
        for (uint32_t i = 0; i < icon_label->cmd_count; i++) {
            const optics_ui_draw_cmd *c = &icon_label->cmds[i];
            if (c->kind == OPTICS_UI_DRAW_ICON) {
                optics_gfx_rect g = optics_ui__cmd_rel_rect(lr, c);
                OT_EXPECT_NEAR((g.y - lr.y) + (g.y + g.h - (lr.y + lr.h)), 0.0f, 0.5f);
                saw_icon = true;
            } else if (c->kind == OPTICS_UI_DRAW_TEXT) {
                optics_gfx_rect run =
                    optics_ui__text_bounds(optics_ui__cmd_rel_rect(lr, c), c->text_advance,
                                           c->text_height, c->rel.w < 0.0f, c->rel.h < 0.0f);
                OT_EXPECT_NEAR((run.y - lr.y) + (run.y + run.h - (lr.y + lr.h)), 0.0f, 0.5f);
                saw_text = true;
            }
        }
        OT_EXPECT(saw_icon && saw_text);
    }

    optics_ui_release(ui);
    return OT_REPORT();
}
