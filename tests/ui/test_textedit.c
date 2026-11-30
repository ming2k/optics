/* test_textedit.c — unified single-line and multi-line text input: paste, preedit,
 * committed text, cursor navigation, backspace, delete, multiline newlines,
 * cursor hints, and vertical centering. */

#include "../../libs/ui/src/internal.h"
#include "optics_test.h"
#include "ui_test.h"
#include <math.h>
#include <optics/ui.h>
#include <stdio.h>
#include <string.h>

static const optics_ui_input IN0 = {.display_size = {400, 200}, .dt_seconds = 0.016f};

static void focus_field(optics_ui *ui, const char *label, char *buf, size_t cap) {
    optics_ui_begin(ui, &IN0);
    optics_ui_textedit(ui,
                       &(optics_ui_textedit_opts){.box = {.id = label}, .buf = buf, .cap = cap});
    optics_ui_test_end(ui);
    optics_ui_set_focus(ui, optics_ui_current_id(ui, label));
}

static void focus_area(optics_ui *ui, const char *label, char *buf, size_t cap) {
    optics_ui_begin(ui, &IN0);
    optics_ui_textedit(ui, &(optics_ui_textedit_opts){
                               .box = {.id = label}, .buf = buf, .cap = cap, .multiline = true});
    optics_ui_test_end(ui);
    optics_ui_set_focus(ui, optics_ui_current_id(ui, label));
}

static void test_insert_ascii(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[32] = {};

    focus_field(ui, "tf", buf, sizeof buf);
    optics_ui_textedit_set_caret(ui,
                                 &(optics_ui_textedit_set_caret_opts){.label = "tf", .caret = 6});

    optics_ui_input in = IN0;
    strncpy(in.text_utf8, "hello", sizeof in.text_utf8 - 1);
    optics_ui_begin(ui, &in);
    bool changed =
        optics_ui_textedit(
            ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf})
            .changed;
    optics_ui_test_end(ui);

    OT_EXPECT(changed);
    OT_EXPECT(strcmp(buf, "hello") == 0);

    optics_ui_release(ui);
}

static void test_backspace_and_delete(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[32] = "abc";

    focus_field(ui, "tf", buf, sizeof buf);
    optics_ui_textedit_set_caret(ui,
                                 &(optics_ui_textedit_set_caret_opts){.label = "tf", .caret = 6});
    optics_ui_textedit_set_caret(ui,
                                 &(optics_ui_textedit_set_caret_opts){.label = "tf", .caret = 3});

    /* Backspace removes 'c' */
    optics_ui_input in = IN0;
    in.key_count = 1;
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_BACKSPACE, .pressed = true};
    optics_ui_begin(ui, &in);
    bool changed =
        optics_ui_textedit(
            ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf})
            .changed;
    optics_ui_test_end(ui);

    OT_EXPECT(changed);
    OT_EXPECT(strcmp(buf, "ab") == 0);

    /* Move caret to 0 and Delete removes 'a' */
    optics_ui_textedit_set_caret(ui,
                                 &(optics_ui_textedit_set_caret_opts){.label = "tf", .caret = 0});
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_DELETE, .pressed = true};
    optics_ui_begin(ui, &in);
    changed =
        optics_ui_textedit(
            ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf})
            .changed;
    optics_ui_test_end(ui);

    OT_EXPECT(changed);
    OT_EXPECT(strcmp(buf, "b") == 0);

    optics_ui_release(ui);
}

static void test_cursor_navigation(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[32] = "world";

    focus_field(ui, "tf", buf, sizeof buf);
    optics_ui_textedit_set_caret(ui,
                                 &(optics_ui_textedit_set_caret_opts){.label = "tf", .caret = 6});
    optics_ui_textedit_set_caret(ui,
                                 &(optics_ui_textedit_set_caret_opts){.label = "tf", .caret = 5});

    /* Home moves to 0 */
    optics_ui_input in = IN0;
    in.key_count = 1;
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_HOME, .pressed = true};
    optics_ui_begin(ui, &in);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf});
    optics_ui_test_end(ui);

    /* Insert 'a' at 0 */
    in.keys[0] = (optics_ui_key_event){};
    in.key_count = 0;
    strncpy(in.text_utf8, "a", sizeof in.text_utf8 - 1);
    optics_ui_begin(ui, &in);
    bool changed =
        optics_ui_textedit(
            ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf})
            .changed;
    optics_ui_test_end(ui);

    OT_EXPECT(changed);
    OT_EXPECT(strcmp(buf, "aworld") == 0);

    optics_ui_release(ui);
}

static void test_multiline_enter_inserts_newline(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[64] = "line1";

    focus_area(ui, "ta", buf, sizeof buf);
    optics_ui_textedit_set_caret(ui,
                                 &(optics_ui_textedit_set_caret_opts){.label = "ta", .caret = 5});

    /* Press Enter in multiline */
    optics_ui_input in = IN0;
    in.key_count = 1;
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_RETURN, .pressed = true};
    optics_ui_begin(ui, &in);
    bool changed = optics_ui_textedit(ui, &(optics_ui_textedit_opts){.box = {.id = "ta"},
                                                                     .buf = buf,
                                                                     .cap = sizeof buf,
                                                                     .multiline = true})
                       .changed;
    optics_ui_test_end(ui);

    OT_EXPECT(changed);
    OT_EXPECT(strcmp(buf, "line1\n") == 0);

    /* Add "line2" */
    in.keys[0] = (optics_ui_key_event){};
    in.key_count = 0;
    strncpy(in.text_utf8, "line2", sizeof in.text_utf8 - 1);
    optics_ui_begin(ui, &in);
    changed = optics_ui_textedit(ui, &(optics_ui_textedit_opts){.box = {.id = "ta"},
                                                                .buf = buf,
                                                                .cap = sizeof buf,
                                                                .multiline = true})
                  .changed;
    optics_ui_test_end(ui);

    OT_EXPECT(changed);
    OT_EXPECT(strcmp(buf, "line1\nline2") == 0);

    optics_ui_release(ui);
}

static void test_multiline_selection_and_copy(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[64] = "hello\nworld";

    focus_area(ui, "ta", buf, sizeof buf);
    optics_ui_textedit_set_selection(
        ui, &(optics_ui_textedit_set_selection_opts){
                .label = "ta", .sel_start = 0, .sel_end = 5}); /* select "hello" */

    /* Backspace deletes selection */
    optics_ui_input in = IN0;
    in.key_count = 1;
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_BACKSPACE, .pressed = true};
    optics_ui_begin(ui, &in);
    bool changed = optics_ui_textedit(ui, &(optics_ui_textedit_opts){.box = {.id = "ta"},
                                                                     .buf = buf,
                                                                     .cap = sizeof buf,
                                                                     .multiline = true})
                       .changed;
    optics_ui_test_end(ui);

    OT_EXPECT(changed);
    OT_EXPECT(strcmp(buf, "\nworld") == 0);

    optics_ui_release(ui);
}

static void test_textedit_cursor_hint(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[32] = "search";

    /* Frame 1: render textedit at known position */
    optics_ui_begin(ui, &IN0);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf", .width = 200.0f, .height = 36.0f},
                                       .buf = buf,
                                       .cap = sizeof buf});
    optics_ui_test_end(ui);

    /* Frame 2: hover cursor over the textedit */
    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){50.0f, 18.0f};
    optics_ui_begin(ui, &in);
    optics_ui_response r = optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf", .width = 200.0f, .height = 36.0f},
                                       .buf = buf,
                                       .cap = sizeof buf});
    optics_ui_test_end(ui);

    OT_EXPECT(r.hovered);
    OT_EXPECT(optics_ui_get_cursor_hint(ui) == OPTICS_UI_CURSOR_TEXT);

    optics_ui_release(ui);
}

static void test_textedit_vertical_centering(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[32] = "centered";

    /* Render textedit with 40px height */
    optics_ui_begin(ui, &IN0);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf", .width = 200.0f, .height = 40.0f},
                                       .buf = buf,
                                       .cap = sizeof buf});
    optics_ui_test_end(ui);

    optics_ui_node *n = optics_ui_find(ui, optics_ui_current_id(ui, "tf"));
    OT_EXPECT(n != nullptr);

    /* Find text draw command and verify vertical centering */
    const optics_ui_draw_cmd *text_cmd = nullptr;
    for (uint32_t i = 0; i < n->cmd_count; i++) {
        if (n->cmds[i].kind == OPTICS_UI_DRAW_TEXT) {
            text_cmd = &n->cmds[i];
            break;
        }
    }
    OT_EXPECT(text_cmd != nullptr);
    /* In a 40px box, text should be centered: (40 - fm.height) * 0.5f */
    OT_EXPECT(text_cmd->rel.y > 0.0f);
    OT_EXPECT(text_cmd->rel.y < 20.0f);

    optics_ui_release(ui);
}

static void test_textedit_caret_coverage(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[32] = "/home/ming";

    focus_field(ui, "tf", buf, sizeof buf);
    optics_ui_textedit_set_caret(ui,
                                 &(optics_ui_textedit_set_caret_opts){.label = "tf", .caret = 6});

    /* Frame 2: render focused field to emit caret */
    optics_ui_begin(ui, &IN0);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf});
    optics_ui_test_end(ui);

    optics_ui_node *n = optics_ui_find(ui, optics_ui_current_id(ui, "tf"));
    OT_EXPECT(n != nullptr);

    /* Find caret draw command */
    const optics_ui_draw_cmd *caret_cmd = nullptr;
    for (uint32_t i = 0; i < n->cmd_count; i++) {
        /* Caret is drawn as OPTICS_UI_DRAW_RECT with width 1.5f */
        if (n->cmds[i].kind == OPTICS_UI_DRAW_RECT && n->cmds[i].rel.w == 1.5f) {
            caret_cmd = &n->cmds[i];
            break;
        }
    }
    OT_EXPECT(caret_cmd != nullptr);
    if (caret_cmd) {
        /* Caret height must span full ascent + descent (>= 14.0f for standard 13px font) */
        OT_EXPECT(caret_cmd->rel.h >= 14.0f);
    }

    optics_ui_release(ui);
}

static void test_textedit_ime_preedit_and_commit(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[64] = "hello ";

    focus_field(ui, "tf", buf, sizeof buf);
    optics_ui_textedit_set_caret(ui,
                                 &(optics_ui_textedit_set_caret_opts){.label = "tf", .caret = 6});

    /* Frame 1: IME sends preedit "nihao" */
    optics_ui_input in = IN0;
    strncpy(in.preedit_utf8, "nihao", sizeof in.preedit_utf8 - 1);
    in.preedit_cursor = 5;
    in.preedit_sel_lo = 0;
    in.preedit_sel_hi = 5;
    optics_ui_begin(ui, &in);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf});
    optics_ui_test_end(ui);

    optics_ui_node *n = optics_ui_find(ui, optics_ui_current_id(ui, "tf"));
    OT_EXPECT(n != nullptr);
    /* Node must have preedit underline draw command */
    bool found_preedit_underline = false;
    for (uint32_t i = 0; i < n->cmd_count; i++) {
        if (n->cmds[i].kind == OPTICS_UI_DRAW_RECT && n->cmds[i].rel.h == 1.5f &&
            n->cmds[i].rel.w > 0.0f) {
            found_preedit_underline = true;
            break;
        }
    }
    OT_EXPECT(found_preedit_underline);

    /* Frame 2: IME commits "你好" */
    in = IN0;
    strncpy(in.text_utf8, "你好", sizeof in.text_utf8 - 1);
    optics_ui_begin(ui, &in);
    bool changed =
        optics_ui_textedit(
            ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf})
            .changed;
    optics_ui_test_end(ui);

    OT_EXPECT(changed);
    OT_EXPECT(strcmp(buf, "hello 你好") == 0);

    optics_ui_release(ui);
}

static void test_double_click_selects_word(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[64] = "hello world /path/test";

    /* Frame 1: layout text field at known position */
    optics_ui_begin(ui, &IN0);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf", .width = 300.0f, .height = 36.0f},
                                       .buf = buf,
                                       .cap = sizeof buf});
    optics_ui_test_end(ui);

    /* Click 1: single click on "world" (around x = 55px, y = 18px) */
    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){55.0f, 18.0f};
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf", .width = 300.0f, .height = 36.0f},
                                       .buf = buf,
                                       .cap = sizeof buf});
    optics_ui_test_end(ui);

    /* Release mouse */
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
    optics_ui_begin(ui, &in);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf", .width = 300.0f, .height = 36.0f},
                                       .buf = buf,
                                       .cap = sizeof buf});
    optics_ui_test_end(ui);

    /* Click 2 (double-click): click again at the same spot within 400ms */
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf", .width = 300.0f, .height = 36.0f},
                                       .buf = buf,
                                       .cap = sizeof buf});
    optics_ui_test_end(ui);

    uint32_t sel_lo = 0, sel_hi = 0;
    OT_EXPECT(optics_ui_textedit_get_selection(
        ui, &(optics_ui_textedit_get_selection_opts){
                .label = "tf", .out_sel_start = &sel_lo, .out_sel_end = &sel_hi}));
    /* "world" is at index 6..11 */
    OT_EXPECT(sel_lo == 6);
    OT_EXPECT(sel_hi == 11);

    /* Click 3 (triple-click): click third time to select entire line */
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf", .width = 300.0f, .height = 36.0f},
                                       .buf = buf,
                                       .cap = sizeof buf});
    optics_ui_test_end(ui);

    OT_EXPECT(optics_ui_textedit_get_selection(
        ui, &(optics_ui_textedit_get_selection_opts){
                .label = "tf", .out_sel_start = &sel_lo, .out_sel_end = &sel_hi}));
    OT_EXPECT(sel_lo == 0);
    OT_EXPECT(sel_hi == (uint32_t)strlen(buf));

    optics_ui_release(ui);
}

static void test_ctrl_arrow_word_navigation(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[64] = "/home/ming/test";

    focus_field(ui, "tf", buf, sizeof buf);

    /* Start at end: cursor = 15 */
    optics_ui_textedit_set_caret(ui,
                                 &(optics_ui_textedit_set_caret_opts){.label = "tf", .caret = 15});
    uint32_t cur = 0;
    OT_EXPECT(optics_ui_textedit_get_caret(
        ui, &(optics_ui_textedit_get_caret_opts){.label = "tf", .out_caret = &cur}));
    OT_EXPECT(cur == 15);

    /* Ctrl+Left moves to start of "test" (11) */
    optics_ui_input in = IN0;
    in.mods = OPTICS_UI_MOD_CTRL;
    in.key_count = 1;
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_LEFT, .pressed = true};
    optics_ui_begin(ui, &in);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf});
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_textedit_get_caret(
        ui, &(optics_ui_textedit_get_caret_opts){.label = "tf", .out_caret = &cur}));
    OT_EXPECT(cur == 11);

    /* Ctrl+Left moves across '/' to start of "ming" (6) */
    optics_ui_begin(ui, &in);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf});
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_textedit_get_caret(
        ui, &(optics_ui_textedit_get_caret_opts){.label = "tf", .out_caret = &cur}));
    OT_EXPECT(cur == 6);

    /* Ctrl+Left moves across '/' to start of "home" (1) */
    optics_ui_begin(ui, &in);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf});
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_textedit_get_caret(
        ui, &(optics_ui_textedit_get_caret_opts){.label = "tf", .out_caret = &cur}));
    OT_EXPECT(cur == 1);

    /* Ctrl+Left moves to 0 */
    optics_ui_begin(ui, &in);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf});
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_textedit_get_caret(
        ui, &(optics_ui_textedit_get_caret_opts){.label = "tf", .out_caret = &cur}));
    OT_EXPECT(cur == 0);

    /* Ctrl+Shift+Right selects "home" (0 to 5) */
    in.mods = OPTICS_UI_MOD_CTRL | OPTICS_UI_MOD_SHIFT;
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_RIGHT, .pressed = true};
    optics_ui_begin(ui, &in);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf});
    optics_ui_test_end(ui);
    uint32_t sel_lo = 0, sel_hi = 0;
    OT_EXPECT(optics_ui_textedit_get_selection(
        ui, &(optics_ui_textedit_get_selection_opts){
                .label = "tf", .out_sel_start = &sel_lo, .out_sel_end = &sel_hi}));
    OT_EXPECT(sel_lo == 0);
    OT_EXPECT(sel_hi == 5);

    /* Shift+End selects to end */
    in.mods = OPTICS_UI_MOD_SHIFT;
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_END, .pressed = true};
    optics_ui_begin(ui, &in);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf});
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_textedit_get_selection(
        ui, &(optics_ui_textedit_get_selection_opts){
                .label = "tf", .out_sel_start = &sel_lo, .out_sel_end = &sel_hi}));
    OT_EXPECT(sel_lo == 0);
    OT_EXPECT(sel_hi == 15);

    /* Shift+Home selects back to 0 */
    in.mods = OPTICS_UI_MOD_SHIFT;
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_HOME, .pressed = true};
    optics_ui_begin(ui, &in);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf});
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_textedit_get_caret(
        ui, &(optics_ui_textedit_get_caret_opts){.label = "tf", .out_caret = &cur}));
    OT_EXPECT(cur == 0);

    optics_ui_release(ui);
}

static void test_textedit_undo_redo(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[64] = {};

    focus_field(ui, "tf", buf, sizeof buf);

    /* 1. Type "hello" */
    optics_ui_input in = IN0;
    strncpy(in.text_utf8, "hello", sizeof in.text_utf8 - 1);
    optics_ui_begin(ui, &in);
    bool changed =
        optics_ui_textedit(
            ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf})
            .changed;
    optics_ui_test_end(ui);
    OT_EXPECT(changed);
    OT_EXPECT(strcmp(buf, "hello") == 0);

    /* 2. Undo with Ctrl+Z */
    in = IN0;
    in.mods = OPTICS_UI_MOD_CTRL;
    in.key_count = 1;
    in.keys[0] = (optics_ui_key_event){.key = 'z', .pressed = true};
    optics_ui_begin(ui, &in);
    changed =
        optics_ui_textedit(
            ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf})
            .changed;
    optics_ui_test_end(ui);
    OT_EXPECT(changed);
    OT_EXPECT(strcmp(buf, "") == 0);

    /* 3. Redo with Ctrl+Y */
    in = IN0;
    in.mods = OPTICS_UI_MOD_CTRL;
    in.key_count = 1;
    in.keys[0] = (optics_ui_key_event){.key = 'y', .pressed = true};
    optics_ui_begin(ui, &in);
    changed =
        optics_ui_textedit(
            ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf})
            .changed;
    optics_ui_test_end(ui);
    OT_EXPECT(changed);
    OT_EXPECT(strcmp(buf, "hello") == 0);

    /* 4. Undo with Ctrl+Z again */
    in = IN0;
    in.mods = OPTICS_UI_MOD_CTRL;
    in.key_count = 1;
    in.keys[0] = (optics_ui_key_event){.key = 'z', .pressed = true};
    optics_ui_begin(ui, &in);
    changed =
        optics_ui_textedit(
            ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf})
            .changed;
    optics_ui_test_end(ui);
    OT_EXPECT(changed);
    OT_EXPECT(strcmp(buf, "") == 0);

    /* 5. Redo with Ctrl+Shift+Z */
    in = IN0;
    in.mods = OPTICS_UI_MOD_CTRL | OPTICS_UI_MOD_SHIFT;
    in.key_count = 1;
    in.keys[0] = (optics_ui_key_event){.key = 'z', .pressed = true};
    optics_ui_begin(ui, &in);
    changed =
        optics_ui_textedit(
            ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf})
            .changed;
    optics_ui_test_end(ui);
    OT_EXPECT(changed);
    OT_EXPECT(strcmp(buf, "hello") == 0);

    /* 6. Backspace removes 'o' */
    in = IN0;
    in.key_count = 1;
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_BACKSPACE, .pressed = true};
    optics_ui_begin(ui, &in);
    changed =
        optics_ui_textedit(
            ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf})
            .changed;
    optics_ui_test_end(ui);
    OT_EXPECT(changed);
    OT_EXPECT(strcmp(buf, "hell") == 0);

    /* Undo backspace restores 'hello' */
    in = IN0;
    in.mods = OPTICS_UI_MOD_CTRL;
    in.key_count = 1;
    in.keys[0] = (optics_ui_key_event){.key = 'z', .pressed = true};
    optics_ui_begin(ui, &in);
    changed =
        optics_ui_textedit(
            ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf})
            .changed;
    optics_ui_test_end(ui);
    OT_EXPECT(changed);
    OT_EXPECT(strcmp(buf, "hello") == 0);

    optics_ui_release(ui);
}

/* ---- viewport scroll and containment (ADR-0185) ------------------------- */

#define VW 120.0f
#define VH 32.0f
static const char LONG_TEXT[] = "abcdefghijklmnopqrstuvwxyz0123456789-abcdefghijklmnop";

static optics_ui_response vp_frame(optics_ui *ui, const optics_ui_input *in, char *buf, size_t cap,
                                   bool multiline) {
    optics_ui_begin(ui, in);
    optics_ui_response r = optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){
                .box = {.id = "vp", .width = VW, .height = multiline ? 3.0f * VH : VH},
                .buf = buf,
                .cap = cap,
                .multiline = multiline});
    optics_ui_test_end(ui);
    return r;
}

static optics_ui_node *vp_node(optics_ui *ui) {
    return optics_ui_find(ui, optics_ui_current_id(ui, "vp"));
}

/* The first command of `kind` on the node, or nullptr. */
static const optics_ui_draw_cmd *vp_cmd(const optics_ui_node *n, optics_ui_draw_kind kind) {
    for (uint32_t i = 0; n && i < n->cmd_count; i++)
        if (n->cmds[i].kind == kind)
            return &n->cmds[i];
    return nullptr;
}

static void vp_focus_at(optics_ui *ui, char *buf, size_t cap, bool multiline, uint32_t caret) {
    vp_frame(ui, &IN0, buf, cap, multiline);
    optics_ui_set_focus(ui, optics_ui_current_id(ui, "vp"));
    optics_ui_textedit_set_caret(
        ui, &(optics_ui_textedit_set_caret_opts){.label = "vp", .caret = caret});
    vp_frame(ui, &IN0, buf, cap, multiline);
}

/* A caret at the end of an over-long line scrolls the content so the caret
 * stays inside the viewport, and the skin clips everything it scrolls to that
 * viewport — the text no longer runs past the field. */
static void test_viewport_follows_caret_to_end(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[128];
    snprintf(buf, sizeof buf, "%s", LONG_TEXT);
    vp_focus_at(ui, buf, sizeof buf, false, (uint32_t)strlen(buf));

    optics_ui_node *n = vp_node(ui);
    OT_REQUIRE(n != nullptr);
    const optics_gfx_rect box = optics_ui_node_bounds(n);
    const optics_ui_draw_cmd *clip = vp_cmd(n, OPTICS_UI_DRAW_CLIP_PUSH);
    const optics_ui_draw_cmd *text = vp_cmd(n, OPTICS_UI_DRAW_TEXT);
    OT_REQUIRE(clip != nullptr && text != nullptr);
    const float inset = clip->rel.x;
    OT_EXPECT(inset > 0.0f);
    OT_EXPECT(text->rel.x < inset); /* scrolled: the run starts left of the viewport */

    const optics_gfx_rect caret = optics_ui_caret_rect(ui);
    OT_EXPECT(caret.x >= box.x + inset - 0.01f);
    OT_EXPECT(caret.x + 1.5f <= box.x + box.w - inset + 0.01f);

    /* Clamped at the content end: the caret sits on the viewport's right edge. */
    OT_EXPECT(fabsf((caret.x + 1.5f) - (box.x + box.w - inset)) < 0.5f);

    optics_ui_release(ui);
}

/* Moving back to the start scrolls the minimum distance back to the origin,
 * and an unfocused field always rests at the origin. */
static void test_viewport_returns_to_origin(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[128];
    snprintf(buf, sizeof buf, "%s", LONG_TEXT);
    vp_focus_at(ui, buf, sizeof buf, false, (uint32_t)strlen(buf));

    optics_ui_textedit_set_caret(ui,
                                 &(optics_ui_textedit_set_caret_opts){.label = "vp", .caret = 0});
    vp_frame(ui, &IN0, buf, sizeof buf, false);
    optics_ui_node *n = vp_node(ui);
    const optics_ui_draw_cmd *clip = vp_cmd(n, OPTICS_UI_DRAW_CLIP_PUSH);
    const optics_ui_draw_cmd *text = vp_cmd(n, OPTICS_UI_DRAW_TEXT);
    OT_REQUIRE(clip != nullptr && text != nullptr);
    OT_EXPECT(fabsf(text->rel.x - clip->rel.x) < 0.01f);

    /* Scroll back to the end, then drop focus: the field rests at its origin. */
    optics_ui_textedit_set_caret(
        ui, &(optics_ui_textedit_set_caret_opts){.label = "vp", .caret = (uint32_t)strlen(buf)});
    vp_frame(ui, &IN0, buf, sizeof buf, false);
    optics_ui_set_focus(ui, 0);
    vp_frame(ui, &IN0, buf, sizeof buf, false);
    n = vp_node(ui);
    clip = vp_cmd(n, OPTICS_UI_DRAW_CLIP_PUSH);
    text = vp_cmd(n, OPTICS_UI_DRAW_TEXT);
    OT_REQUIRE(clip != nullptr && text != nullptr);
    OT_EXPECT(fabsf(text->rel.x - clip->rel.x) < 0.01f);

    optics_ui_release(ui);
}

/* A click hit-tests against the scrolled content it was painted with: a click
 * on the viewport's right edge of a field scrolled to its end lands at the end. */
static void test_viewport_hit_test_is_scroll_aware(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[128];
    snprintf(buf, sizeof buf, "%s", LONG_TEXT);
    const uint32_t end = (uint32_t)strlen(buf);
    vp_focus_at(ui, buf, sizeof buf, false, end);

    const optics_gfx_rect box = optics_ui_node_bounds(vp_node(ui));
    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){box.x + box.w - 2.0f, box.y + box.h * 0.5f};
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    vp_frame(ui, &in, buf, sizeof buf, false);
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
    vp_frame(ui, &in, buf, sizeof buf, false);

    uint32_t caret = 0;
    OT_EXPECT(optics_ui_textedit_get_caret(
        ui, &(optics_ui_textedit_get_caret_opts){.label = "vp", .out_caret = &caret}));
    OT_EXPECT(caret == end);

    optics_ui_release(ui);
}

/* Multiline: every line is laid out however many there are (the line table
 * is sized from the text, not a fixed capacity), and a caret on the last line
 * scrolls the viewport down so the caret line is fully visible. */
static void test_viewport_multiline_follows_caret_down(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[256] = "";
    for (int i = 0; i < 20; i++) {
        char line[16];
        snprintf(line, sizeof line, i ? "\nline%02d" : "line%02d", i);
        strncat(buf, line, sizeof buf - strlen(buf) - 1);
    }
    vp_focus_at(ui, buf, sizeof buf, true, (uint32_t)strlen(buf));

    optics_ui_node *n = vp_node(ui);
    OT_REQUIRE(n != nullptr);
    uint32_t lines = 0;
    for (uint32_t i = 0; i < n->cmd_count; i++)
        lines += n->cmds[i].kind == OPTICS_UI_DRAW_TEXT;
    OT_EXPECT(lines == 20u);

    const optics_gfx_rect box = optics_ui_node_bounds(n);
    const optics_ui_draw_cmd *clip = vp_cmd(n, OPTICS_UI_DRAW_CLIP_PUSH);
    OT_REQUIRE(clip != nullptr);
    const optics_gfx_rect caret = optics_ui_caret_rect(ui);
    OT_EXPECT(caret.y >= box.y + clip->rel.y - 0.01f);
    OT_EXPECT(caret.y + caret.h <= box.y + box.h - clip->rel.y + 0.01f);

    optics_ui_release(ui);
}

/* The scroll is resolved against last frame's solved width. A focused field
 * whose solved width differs from that basis asks for one follow-up frame, so
 * the scroll converges even on a host that only renders on input. */
static optics_ui_response vp_flex_frame(optics_ui *ui, float display_w, char *buf, size_t cap) {
    optics_ui_input in = IN0;
    in.display_size = (optics_gfx_point){display_w, 200.0f};
    optics_ui_begin(ui, &in);
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.box = {.id = "row", .flex = 1.0f}});
    optics_ui_response r = optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "vp", .flex = 1.0f}, .buf = buf, .cap = cap});
    optics_ui_row_end(ui);
    optics_ui_test_end(ui);
    return r;
}

static void test_viewport_width_change_requests_convergence(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[128];
    snprintf(buf, sizeof buf, "%s", LONG_TEXT);

    const optics_ui_id id = vp_flex_frame(ui, 400.0f, buf, sizeof buf).id;
    optics_ui_set_focus(ui, id);
    vp_flex_frame(ui, 400.0f, buf, sizeof buf);
    vp_flex_frame(ui, 400.0f, buf, sizeof buf);
    OT_EXPECT(optics_ui_focused(ui, id));
    OT_EXPECT(!ui->anim_pending); /* steady width: the basis is the solved width */

    /* The flexed field narrows: its solved width differs from the basis the
     * scroll was resolved against, so one follow-up frame is requested ... */
    vp_flex_frame(ui, 300.0f, buf, sizeof buf);
    OT_EXPECT(ui->anim_pending);
    /* ... and that frame converges. */
    vp_flex_frame(ui, 300.0f, buf, sizeof buf);
    OT_EXPECT(!ui->anim_pending);

    optics_ui_release(ui);
}

/* rest_at_end: an unfocused single-line field whose value overflows rests
 * scrolled to its end, so the tail (a path's leaf) is what shows; a value
 * that fits stays at the origin. */
static float vp_rest_text_x(optics_ui *ui, const char *text, float *inset) {
    char buf[128];
    snprintf(buf, sizeof buf, "%s", text);
    for (int i = 0; i < 2; i++) { /* frame 2 resolves against the solved width */
        optics_ui_begin(ui, &IN0);
        optics_ui_textedit(
            ui, &(optics_ui_textedit_opts){.box = {.id = "vp", .width = VW, .height = VH},
                                           .buf = buf,
                                           .cap = sizeof buf,
                                           .rest_at_end = true});
        optics_ui_test_end(ui);
    }
    const optics_ui_node *n = vp_node(ui);
    const optics_ui_draw_cmd *clip = vp_cmd(n, OPTICS_UI_DRAW_CLIP_PUSH);
    const optics_ui_draw_cmd *run = vp_cmd(n, OPTICS_UI_DRAW_TEXT);
    *inset = clip ? clip->rel.x : -1.0f;
    return run ? run->rel.x : -1.0f;
}

static void test_viewport_rest_at_end(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    /* Reference: a focused field with the caret at the end scrolls the
     * content end (plus the caret width) onto the viewport's right edge. */
    char buf[128];
    snprintf(buf, sizeof buf, "%s", LONG_TEXT);
    vp_focus_at(ui, buf, sizeof buf, false, (uint32_t)strlen(buf));
    const float focused_x = vp_cmd(vp_node(ui), OPTICS_UI_DRAW_TEXT)->rel.x;
    optics_ui_set_focus(ui, 0);

    float inset = 0.0f;
    const float rest_x = vp_rest_text_x(ui, LONG_TEXT, &inset);
    OT_EXPECT(inset > 0.0f);
    OT_EXPECT(rest_x < inset);                            /* scrolled */
    OT_EXPECT(fabsf(rest_x - (focused_x + 1.5f)) < 0.5f); /* end on the right edge */

    const float short_x = vp_rest_text_x(ui, "abc", &inset);
    OT_EXPECT(fabsf(short_x - inset) < 0.01f);

    optics_ui_release(ui);
}

/* Losing focus drops the selection, so a select-all-on-focus field does not
 * keep painting its highlight after the user clicks elsewhere. Only the blur
 * transition clears: a selection set on a field before it is focused (a
 * rename seeding its stem) survives until that field is focused. */
static optics_ui_response blur_frame(optics_ui *ui, char *buf, size_t cap) {
    optics_ui_begin(ui, &IN0);
    optics_ui_response r = optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "blur", .width = 160.0f, .height = 32.0f},
                                       .buf = buf,
                                       .cap = cap,
                                       .select_all_on_focus = true});
    optics_ui_test_end(ui);
    return r;
}

static bool blur_selection(optics_ui *ui, uint32_t *lo, uint32_t *hi) {
    return optics_ui_textedit_get_selection(
        ui, &(optics_ui_textedit_get_selection_opts){
                .label = "blur", .out_sel_start = lo, .out_sel_end = hi});
}

static void test_blur_clears_selection(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[64] = "/home/ming/videos";
    uint32_t lo = 0, hi = 0;

    /* Programmatic selection on a never-focused field is kept. */
    blur_frame(ui, buf, sizeof buf);
    optics_ui_textedit_set_selection(ui, &(optics_ui_textedit_set_selection_opts){
                                             .label = "blur", .sel_start = 0, .sel_end = 5});
    blur_frame(ui, buf, sizeof buf);
    OT_EXPECT(blur_selection(ui, &lo, &hi) && lo == 0 && hi == 5);

    /* Focus selects all; blur clears it. */
    optics_ui_set_focus(ui, optics_ui_current_id(ui, "blur"));
    blur_frame(ui, buf, sizeof buf);
    OT_EXPECT(blur_selection(ui, &lo, &hi) && lo == 0 && hi == (uint32_t)strlen(buf));
    optics_ui_set_focus(ui, 0);
    blur_frame(ui, buf, sizeof buf);
    OT_EXPECT(!blur_selection(ui, &lo, &hi));

    /* Refocusing selects all again. */
    optics_ui_set_focus(ui, optics_ui_current_id(ui, "blur"));
    blur_frame(ui, buf, sizeof buf);
    OT_EXPECT(blur_selection(ui, &lo, &hi) && hi - lo == (uint32_t)strlen(buf));

    optics_ui_release(ui);
}

/* ---- soft wrapping (ADR-0186 stage 2b) ---------------------------------- */

static int text_ys(const optics_ui_node *n, float *ys, int max) {
    int count = 0;
    for (uint32_t i = 0; n && i < n->cmd_count && count < max; i++)
        if (n->cmds[i].kind == OPTICS_UI_DRAW_TEXT)
            ys[count++] = n->cmds[i].rel.y;
    return count;
}

static uint32_t key_caret(optics_ui *ui, char *buf, size_t cap, int key) {
    optics_ui_input in = IN0;
    in.key_count = 1;
    in.keys[0] = (optics_ui_key_event){.key = key, .pressed = true};
    vp_frame(ui, &in, buf, cap, true);
    uint32_t caret = UINT32_MAX;
    OT_EXPECT(optics_ui_textedit_get_caret(
        ui, &(optics_ui_textedit_get_caret_opts){.label = "vp", .out_caret = &caret}));
    return caret;
}

/* A field narrower than the text wraps it into visual lines; Up/Down, Home/End
 * and a click address those visual lines, not the hard '
' runs. */
static void test_multiline_soft_wrap(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[128];
    snprintf(buf, sizeof buf, "%s", LONG_TEXT);
    const uint32_t len = (uint32_t)strlen(buf);
    vp_focus_at(ui, buf, sizeof buf, true, 0);
    vp_frame(ui, &IN0, buf, sizeof buf, true);

    optics_ui_node *n = vp_node(ui);
    OT_REQUIRE(n != nullptr);
    float ys[16];
    const int lines = text_ys(n, ys, 16);
    OT_EXPECT(lines >= 2);    /* wrapped: one hard line became several */
    OT_EXPECT(ys[1] > ys[0]); /* distinct visual lines */

    /* Down from the first line lands on the second visual line's start. */
    optics_ui_textedit_set_caret(ui,
                                 &(optics_ui_textedit_set_caret_opts){.label = "vp", .caret = 0});
    const uint32_t down = key_caret(ui, buf, sizeof buf, OPTICS_UI_KEY_DOWN);
    OT_EXPECT(down > 0 && down < len);

    /* End from the buffer end stays there; Home goes to the LAST visual line's
     * start, which is past the second line's start. */
    optics_ui_textedit_set_caret(ui,
                                 &(optics_ui_textedit_set_caret_opts){.label = "vp", .caret = len});
    OT_EXPECT(key_caret(ui, buf, sizeof buf, OPTICS_UI_KEY_END) == len);
    const uint32_t home = key_caret(ui, buf, sizeof buf, OPTICS_UI_KEY_HOME);
    OT_EXPECT(home > down && home < len);

    /* Clicking the second visual line at its left edge selects its first byte,
     * exactly where Down put the caret. Reset the caret first so the field is
     * scrolled to the top and the captured line ys are current. */
    optics_ui_textedit_set_caret(ui,
                                 &(optics_ui_textedit_set_caret_opts){.label = "vp", .caret = 0});
    vp_frame(ui, &IN0, buf, sizeof buf, true);
    n = vp_node(ui);
    OT_REQUIRE(n != nullptr);
    OT_REQUIRE(text_ys(n, ys, 16) >= 2);
    const optics_gfx_rect box = optics_ui_node_bounds(n);
    const optics_ui_draw_cmd *clip = vp_cmd(n, OPTICS_UI_DRAW_CLIP_PUSH);
    OT_REQUIRE(clip != nullptr);
    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){box.x + clip->rel.x, box.y + ys[1] + (ys[1] - ys[0]) * 0.5f};
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    vp_frame(ui, &in, buf, sizeof buf, true);
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
    vp_frame(ui, &in, buf, sizeof buf, true);
    uint32_t clicked = UINT32_MAX;
    OT_EXPECT(optics_ui_textedit_get_caret(
        ui, &(optics_ui_textedit_get_caret_opts){.label = "vp", .out_caret = &clicked}));
    OT_EXPECT(clicked == down);

    optics_ui_release(ui);
}

/* A trailing '\n' shows the empty last line an editor must have: two text
 * commands for "a\n", not one. */
static void test_multiline_trailing_newline_line(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[8] = "a\n";
    vp_frame(ui, &IN0, buf, sizeof buf, true);
    optics_ui_node *n = vp_node(ui);
    OT_REQUIRE(n != nullptr);
    float ys[4];
    OT_EXPECT(text_ys(n, ys, 4) == 2);
    optics_ui_release(ui);
}

int main(void) {
    test_multiline_soft_wrap();
    test_multiline_trailing_newline_line();
    test_insert_ascii();
    test_backspace_and_delete();
    test_cursor_navigation();
    test_multiline_enter_inserts_newline();
    test_multiline_selection_and_copy();
    test_textedit_cursor_hint();
    test_textedit_vertical_centering();
    test_textedit_caret_coverage();
    test_textedit_ime_preedit_and_commit();
    test_double_click_selects_word();
    test_ctrl_arrow_word_navigation();
    test_textedit_undo_redo();
    test_viewport_follows_caret_to_end();
    test_viewport_returns_to_origin();
    test_viewport_hit_test_is_scroll_aware();
    test_viewport_multiline_follows_caret_down();
    test_viewport_width_change_requests_convergence();
    test_viewport_rest_at_end();
    test_blur_clears_selection();
    return OT_REPORT();
}
