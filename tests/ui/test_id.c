/* test_id.c — identity stability and scoping (ADR-0003). CPU-only. */

#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui.h>

int main(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(ui != nullptr);

    optics_ui_input in = {.display_size = {200, 100}, .dt_seconds = 0.016f};

    /* identity is stable across frames for the same label + scope */
    optics_ui_begin(ui, &in);
    optics_ui_id a1 = optics_ui_current_id(ui, "X");
    optics_ui_test_end(ui);

    optics_ui_begin(ui, &in);
    optics_ui_id a2 = optics_ui_current_id(ui, "X");
    optics_ui_test_end(ui);
    OT_EXPECT(a1 == a2);
    OT_EXPECT(a1 != 0);

    /* a pushed scope changes the id */
    optics_ui_begin(ui, &in);
    optics_ui_id base = optics_ui_current_id(ui, "X");
    optics_ui_push_id(ui, "panel");
    optics_ui_id scoped = optics_ui_current_id(ui, "X");
    optics_ui_pop_id(ui);
    optics_ui_id back = optics_ui_current_id(ui, "X");
    optics_ui_test_end(ui);
    OT_EXPECT(base != scoped);
    OT_EXPECT(base == back);

    /* loop indices disambiguate identical labels */
    optics_ui_begin(ui, &in);
    optics_ui_push_id_int(ui, 0);
    optics_ui_id row0 = optics_ui_current_id(ui, "row");
    optics_ui_pop_id(ui);
    optics_ui_push_id_int(ui, 1);
    optics_ui_id row1 = optics_ui_current_id(ui, "row");
    optics_ui_pop_id(ui);
    optics_ui_test_end(ui);
    OT_EXPECT(row0 != row1);

    /* Identity rule (ADR-0203). Content is positional: equal text, label-less
     * separators and icons are distinct nodes, never a collision. */
    optics_ui_begin(ui, &in);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "duplicate"});
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "duplicate"});
    optics_ui_separator(ui, nullptr);
    optics_ui_separator(ui, nullptr);
    optics_ui_icon(ui, &(optics_ui_icon_opts){.id = OPTICS_UI_ICON_CHECK, .size = 12.0f});
    optics_ui_icon(ui, &(optics_ui_icon_opts){.id = OPTICS_UI_ICON_CHECK, .size = 12.0f});
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_test_duplicates(ui) == 0);
    OT_EXPECT(optics_ui_node_child_count(optics_ui_root(ui)) == 6);

    /* Label-less interactive widgets (icon-only buttons, id-less fields) are
     * positional too: siblings never collide. */
    static char buf_a[8], buf_b[8];
    optics_ui_begin(ui, &in);
    optics_ui_button(ui, &(optics_ui_button_opts){.icon = OPTICS_UI_ICON_CHEVRON_LEFT});
    optics_ui_button(ui, &(optics_ui_button_opts){.icon = OPTICS_UI_ICON_CHEVRON_RIGHT});
    optics_ui_textedit(ui, &(optics_ui_textedit_opts){.buf = buf_a, .cap = sizeof buf_a});
    optics_ui_textedit(ui, &(optics_ui_textedit_opts){.buf = buf_b, .cap = sizeof buf_b});
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_test_duplicates(ui) == 0);
    OT_EXPECT(optics_ui_node_child_count(optics_ui_root(ui)) == 4);
    /* An empty key names nothing: it cannot be computed ahead of time. */
    OT_EXPECT(optics_ui_current_id(ui, "") == 0);

    /* A label that *names* an interactive widget is its key: state follows
     * the control when siblings move, and two equal names collide. The
     * diagnostic identifies the first collision and its parent. */
    optics_ui_begin(ui, &in);
    optics_ui_id save_id = optics_ui_current_id(ui, "Save");
    optics_ui_id root_id = optics_ui_node_id(optics_ui_root(ui));
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "Save"});
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "Save"});
    optics_ui_test_end(ui);
    optics_ui_stats stats = {};
    OT_EXPECT(optics_ui_get_stats(ui, &stats));
    OT_EXPECT(stats.duplicate_count == 1);
    OT_EXPECT(stats.duplicate_id == save_id);
    OT_EXPECT(stats.duplicate_parent_id == root_id);
    OT_EXPECT(optics_ui_find(ui, stats.duplicate_id) != nullptr);

    /* Keyed identity survives reordering: the button keeps its node. */
    optics_ui_begin(ui, &in);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "Open"});
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "Save"});
    optics_ui_test_end(ui);
    const optics_ui_node *save_before = optics_ui_find(ui, save_id);
    optics_ui_begin(ui, &in);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "Save"});
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "Open"});
    optics_ui_test_end(ui);
    OT_EXPECT(save_before != nullptr && optics_ui_find(ui, save_id) == save_before);

    /* An explicit box.id always wins, and the diagnostic is frame-local. */
    optics_ui_begin(ui, &in);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "a", .box = {.id = "k"}});
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_find(ui, optics_ui_current_id(ui, "k")) != nullptr);
    OT_EXPECT(optics_ui_test_duplicates(ui) == 0);

    /* "##" splits the visible label from the id seed */
    optics_ui_begin(ui, &in);
    optics_ui_id ok_save = optics_ui_current_id(ui, "OK##save");
    optics_ui_id ok_discard = optics_ui_current_id(ui, "OK##discard");
    optics_ui_test_end(ui);
    OT_EXPECT(ok_save != ok_discard);

    optics_ui_release(ui);
    return OT_REPORT();
}
