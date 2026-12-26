/* Text mutation and undo work without a UI context or a text engine. */
#include "../../libs/ui/src/widgets/textedit/model.h"
#include "optics_test.h"
#include <string.h>

static void test_history_capacity(void) {
    char buf[OPTICS_UI_TEXTEDIT_UNDO_POOL_SIZE + 8] = {};
    char paste[OPTICS_UI_TEXTEDIT_UNDO_POOL_SIZE + 1];
    memset(paste, 'x', sizeof paste);
    optics_ui_edit_model model = {.sel_anchor = UINT32_MAX};
    optics_ui_edit_buffer edit = {.model = &model, .bytes = buf, .cap = sizeof buf};

    /* A replacement saves both sides. Exactly filling the pool is valid,
     * including after earlier records occupied some of the space. */
    OT_REQUIRE(optics_ui__edit_insert(&edit, "old", 3, false));
    model.sel_anchor = 0;
    const size_t fit = sizeof model.undo.pool - edit.len;
    OT_REQUIRE(optics_ui__edit_insert(&edit, paste, fit, false));
    OT_EXPECT(edit.len == fit && buf[fit] == '\0');
    OT_REQUIRE(optics_ui__edit_undo(&edit));
    OT_EXPECT_STR_EQ(buf, "old");
    OT_EXPECT(model.sel_anchor == 0 && model.cursor == 3);
    OT_REQUIRE(optics_ui__edit_redo(&edit));
    OT_EXPECT(edit.len == fit && !memcmp(buf, paste, fit));

    /* Neither side alone exceeds the bound, but together they do. */
    model.sel_anchor = 0;
    OT_REQUIRE(optics_ui__edit_insert(&edit, "next", 4, false));
    OT_EXPECT_STR_EQ(buf, "next");
    OT_EXPECT(!optics_ui__edit_undo(&edit));
    OT_EXPECT(!optics_ui__edit_redo(&edit));

    /* Oversized paste while an earlier change could be redone. */
    OT_REQUIRE(optics_ui__edit_insert(&edit, "!", 1, true));
    OT_REQUIRE(optics_ui__edit_undo(&edit));
    OT_REQUIRE(optics_ui__edit_insert(&edit, paste, sizeof paste, false));
    OT_EXPECT(edit.len == 4 + sizeof paste && buf[edit.len] == '\0');
    OT_EXPECT(!memcmp(buf + 4, paste, sizeof paste));
    OT_EXPECT(!optics_ui__edit_undo(&edit));
    OT_EXPECT(!optics_ui__edit_redo(&edit));
    OT_REQUIRE(optics_ui__edit_insert(&edit, "!", 1, true));
    OT_REQUIRE(optics_ui__edit_undo(&edit));
    OT_EXPECT(edit.len == 4 + sizeof paste && buf[edit.len] == '\0');

    OT_REQUIRE(optics_ui__edit_delete(&edit, 4, edit.len));
    OT_EXPECT_STR_EQ(buf, "next");
    OT_EXPECT(!optics_ui__edit_undo(&edit));
    OT_EXPECT(!optics_ui__edit_redo(&edit));
    OT_REQUIRE(optics_ui__edit_insert(&edit, "!", 1, true));
    OT_EXPECT(!optics_ui__edit_insert(&edit, "!", SIZE_MAX, true));
    OT_EXPECT_STR_EQ(buf, "next!");
    OT_REQUIRE(optics_ui__edit_undo(&edit));
    OT_EXPECT_STR_EQ(buf, "next");
}

static void test_coalescing(void) {
    char buf[8] = {};
    optics_ui_edit_model model = {.sel_anchor = UINT32_MAX};
    optics_ui_edit_buffer edit = {.model = &model, .bytes = buf, .cap = sizeof buf};
    OT_REQUIRE(optics_ui__edit_insert(&edit, "a", 1, true));
    edit.now_ms += 999;
    OT_REQUIRE(optics_ui__edit_insert(&edit, "b", 1, true));
    edit.now_ms += 1000;
    OT_REQUIRE(optics_ui__edit_insert(&edit, "c", 1, true));
    OT_REQUIRE(optics_ui__edit_undo(&edit));
    OT_EXPECT_STR_EQ(buf, "ab");
    OT_REQUIRE(optics_ui__edit_undo(&edit));
    OT_EXPECT_STR_EQ(buf, "");
    OT_REQUIRE(optics_ui__edit_redo(&edit));
    OT_EXPECT_STR_EQ(buf, "ab");
    OT_REQUIRE(optics_ui__edit_insert(&edit, "d", 1, true));
    OT_EXPECT_STR_EQ(buf, "abd");
    OT_EXPECT(!optics_ui__edit_redo(&edit));
}

int main(void) {
    test_history_capacity();
    test_coalescing();
    return OT_REPORT();
}
