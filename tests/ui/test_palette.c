/* test_palette.c — command palette: filtering, keyboard, dismissal (ADR-0188). */

#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui/patterns.h>

#include <string.h>

static const optics_ui_input IN0 = {.display_size = {800, 600}, .dt_seconds = 0.016f};

static optics_ui_palette_result frame(optics_ui *ui, const optics_ui_palette_command *cmds,
                                      uint32_t count, bool *open, char *query,
                                      const optics_ui_input *in) {
    optics_ui_begin(ui, in);
    const optics_ui_palette_result r = optics_ui_palette(ui, &(optics_ui_palette_opts){
                                                                 .id = "pal",
                                                                 .open = open,
                                                                 .query = query,
                                                                 .query_cap = 64,
                                                                 .commands = cmds,
                                                                 .command_count = count,
                                                             });
    optics_ui_test_end(ui);
    return r;
}

static optics_ui_palette_result key_frame(optics_ui *ui, const optics_ui_palette_command *cmds,
                                          uint32_t count, bool *open, char *query, int key) {
    optics_ui_input in = IN0;
    in.key_count = 1;
    in.keys[0] = (optics_ui_key_event){.key = key, .pressed = true};
    return frame(ui, cmds, count, open, query, &in);
}

int main(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(ui != nullptr);

    const optics_ui_palette_command cmds[] = {
        {.label = "Open File", .hint = "Ctrl+O"},
        {.label = "Open Folder", .hint = "Ctrl+Shift+O", .disabled = true},
        {.label = "Close Window", .hint = "Ctrl+W"},
    };
    const uint32_t count = (uint32_t)(sizeof cmds / sizeof cmds[0]);

    bool open = true;
    char query[64] = "";

    /* Closed palette is inert. */
    open = false;
    optics_ui_palette_result r = frame(ui, cmds, count, &open, query, &IN0);
    OT_EXPECT(!r.open && r.activated < 0 && r.visible_count == 0);
    open = true;

    /* First open: all commands visible, first selectable row highlighted. */
    r = frame(ui, cmds, count, &open, query, &IN0);
    OT_EXPECT(r.open);
    OT_EXPECT(r.visible_count == count);
    OT_EXPECT(r.activated < 0);

    /* Down skips the disabled row; Enter activates the third command. */
    (void)key_frame(ui, cmds, count, &open, query, OPTICS_UI_KEY_DOWN);
    r = key_frame(ui, cmds, count, &open, query, OPTICS_UI_KEY_RETURN);
    OT_EXPECT(r.activated == 2);
    OT_EXPECT(!r.open);
    OT_EXPECT(!open);

    /* Filtering is a case-insensitive substring on the label; a new query
     * starts at the first match. Typing happens through the query field, so it
     * lands on the next frame. */
    open = true;
    snprintf(query, sizeof query, "%s", "");
    (void)frame(ui, cmds, count, &open, query, &IN0);
    optics_ui_input typed = IN0;
    snprintf(typed.text_utf8, sizeof typed.text_utf8, "%s", "open");
    (void)frame(ui, cmds, count, &open, query, &typed);
    OT_EXPECT(strcmp(query, "open") == 0);
    r = frame(ui, cmds, count, &open, query, &IN0);
    OT_EXPECT(r.visible_count == 2); /* both "Open …" labels match; one is disabled */

    /* No match: nothing to activate, Enter is a no-op. */
    snprintf(query, sizeof query, "%s", "zzz");
    r = frame(ui, cmds, count, &open, query, &IN0);
    OT_EXPECT(r.visible_count == 0);
    r = key_frame(ui, cmds, count, &open, query, OPTICS_UI_KEY_RETURN);
    OT_EXPECT(r.activated < 0);
    OT_EXPECT(r.open);

    /* Escape closes without activating. */
    r = key_frame(ui, cmds, count, &open, query, OPTICS_UI_KEY_ESCAPE);
    OT_EXPECT(!r.open);
    OT_EXPECT(r.activated < 0);

    /* Query that matches only the disabled command: Down cannot highlight it
     * and Enter cannot activate it. */
    open = true;
    snprintf(query, sizeof query, "%s", "folder");
    (void)frame(ui, cmds, count, &open, query, &IN0);
    r = key_frame(ui, cmds, count, &open, query, OPTICS_UI_KEY_DOWN);
    OT_EXPECT(r.visible_count == 1);
    r = key_frame(ui, cmds, count, &open, query, OPTICS_UI_KEY_RETURN);
    OT_EXPECT(r.activated < 0);
    OT_EXPECT(r.open);

    /* The table shrinks under a highlighted row (same query): the highlight
     * falls back to the first ENABLED match, never a disabled one, and the
     * optional out pointer reports it. */
    {
        const optics_ui_palette_command shrink[] = {
            {.label = "Alpha", .disabled = true},
            {.label = "Beta"},
            {.label = "Gamma"},
        };
        bool sopen = true;
        char sq[64] = "";
        int32_t hl = -7;
        optics_ui_input in = IN0;
        for (int step = 0; step < 3; ++step) {
            /* open, then Down (Beta -> Gamma), then the table loses Gamma */
            in = IN0;
            if (step == 1) {
                in.key_count = 1;
                in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_DOWN, .pressed = true};
            }
            optics_ui_begin(ui, &in);
            (void)optics_ui_palette(ui, &(optics_ui_palette_opts){
                                            .id = "shrink",
                                            .open = &sopen,
                                            .query = sq,
                                            .query_cap = sizeof sq,
                                            .commands = shrink,
                                            .command_count = step == 2 ? 2u : 3u,
                                            .highlight = &hl,
                                        });
            optics_ui_test_end(ui);
            if (step == 0)
                OT_EXPECT(hl == 1);
            if (step == 1)
                OT_EXPECT(hl == 2);
        }
        OT_EXPECT(hl == 1);
    }

    /* Contract: null arguments and an empty table are inert. */
    OT_EXPECT(optics_ui_palette(nullptr, nullptr).activated < 0);
    OT_EXPECT(
        optics_ui_palette(ui, &(optics_ui_palette_opts){.open = &open, .query = query}).activated <
        0);

    optics_ui_release(ui);
    return OT_REPORT();
}
