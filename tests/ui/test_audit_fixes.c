/* test_audit_fixes.c — regression coverage for the audit round. */

#include "../../libs/ui/src/render/drawlist.h" /* node->cmds: draw-command claims */
#include "../../libs/ui/src/store/node.h"
#include "optics_test.h"
#include "ui_test.h"
#include <math.h>
#include <optics/ui.h>
#include <string.h>

static const optics_ui_input IN0 = {.display_size = {400, 300}, .dt_seconds = 0.016f};

/* ---- R4: central keyboard activation -------------------------------- */

static void test_return_activates_focused_button(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_begin(ui, &IN0);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "OK"});
    optics_ui_set_focus(ui, optics_ui_current_id(ui, "OK"));
    optics_ui_test_end(ui);

    optics_ui_input in = IN0;
    in.key_count = 1;
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_RETURN, .pressed = true};
    optics_ui_begin(ui, &in);
    bool clicked = optics_ui_button(ui, &(optics_ui_button_opts){.label = "OK"}).clicked;
    optics_ui_test_end(ui);
    OT_EXPECT(clicked);

    optics_ui_release(ui);
}

static void test_space_toggles_focused_checkbox(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    bool on = false;

    optics_ui_begin(ui, &IN0);
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.label = "Flag", .value = &on});
    optics_ui_set_focus(ui, optics_ui_current_id(ui, "Flag"));
    optics_ui_test_end(ui);

    optics_ui_input in = IN0;
    in.key_count = 1;
    in.keys[0] = (optics_ui_key_event){.key = ' ', .pressed = true};
    optics_ui_begin(ui, &in);
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.label = "Flag", .value = &on});
    optics_ui_test_end(ui);
    OT_EXPECT(on == true);

    optics_ui_release(ui);
}

/* ---- C5: a11y roles -------------------------------------------------- */

typedef struct role_seen {
    bool progress, button, label, link;
} role_seen;

static void collect_roles(const optics_ui_semantics *sem, optics_gfx_rect bounds, optics_ui_id id,
                          optics_ui_id parent, void *user) {
    (void)bounds;
    (void)id;
    (void)parent;
    role_seen *seen = user;
    if (sem->role == OPTICS_UI_ROLE_SLIDER)
        seen->progress = true;
    if (sem->role == OPTICS_UI_ROLE_BUTTON)
        seen->button = true;
    if (sem->role == OPTICS_UI_ROLE_LABEL)
        seen->label = true;
    if (sem->role == OPTICS_UI_ROLE_LINK)
        seen->link = true;
}

static void test_roles_are_wired(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    role_seen seen;

    float val = 0.5f;
    optics_ui_begin(ui, &IN0);
    optics_ui_slider(
        ui, &(optics_ui_slider_opts){.label = "Volume", .value = &val, .min = 0.0f, .max = 1.0f});
    optics_ui_button(ui,
                     &(optics_ui_button_opts){.label = "More", .variant = OPTICS_UI_BUTTON_LINK});
    optics_ui_test_end(ui);
    seen = (role_seen){};
    optics_ui_accessibility_walk(ui, collect_roles, &seen);
    OT_EXPECT(seen.progress);
    OT_EXPECT(seen.link);

    optics_ui_release(ui);
}

/* ---- R3: prev-band truncation flags overflow ------------------------- */

static void test_band_overflow_is_flagged(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    /* Owned metadata must preserve more than 16 overlays without truncation. */
    optics_ui_begin(ui, &IN0);
    for (int i = 0; i < 17; i++) {
        optics_ui_push_id_int(ui, i);
        if (optics_ui_place_begin(ui, &(optics_ui_place_opts){.band = OPTICS_UI_BAND_CHROME,
                                                              .mode = OPTICS_UI_PLACE_EXACT,
                                                              .rect = {(float)(i * 20), 0, 10, 10},
                                                              .layout = {.box = {.id = "panel"}}}))
            optics_ui_place_end(ui);
        optics_ui_pop_id(ui);
    }
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_test_overflow(ui) == 0); /* first frame: buckets are fine */

    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "idle"});
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_test_overflow(ui) == 0); /* owned snapshots preserve all 17 overlays */

    optics_ui_release(ui);
}

/* ---- R6: key_count is clamped to the keys[] capacity ----------------- */

static void test_key_count_clamped(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_begin(ui, &IN0);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "OK"});
    optics_ui_set_focus(ui, optics_ui_current_id(ui, "OK"));
    optics_ui_test_end(ui);

    /* A hostile count with the activating key past the array end must not
     * be read (and must not crash). */
    optics_ui_input in = IN0;
    in.key_count = 64;
    in.keys[3] = (optics_ui_key_event){.key = OPTICS_UI_KEY_RETURN, .pressed = true};
    optics_ui_begin(ui, &in);
    bool clicked = optics_ui_button(ui, &(optics_ui_button_opts){.label = "OK"}).clicked;
    optics_ui_test_end(ui);
    OT_EXPECT(clicked); /* index 3 is inside the clamped range */
    OT_EXPECT(optics_ui_test_overflow(ui) == 0);

    optics_ui_release(ui);
}

/* ---- R5: paste is target-bound and frame-stamped --------------------- */

static void click_at(optics_ui *ui, float x, float y) {
    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){x, y};
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
}

static void build_field(optics_ui *ui, char *buf, size_t cap) {
    optics_ui_textedit(ui,
                       &(optics_ui_textedit_opts){.box = {.id = "fld"}, .buf = buf, .cap = cap});
}

static void test_paste_bound_to_requester(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    char buf[64] = "";

    /* focus the field (press at its top-left area) */
    optics_ui_begin(ui, &IN0);
    build_field(ui, buf, sizeof buf);
    optics_ui_test_end(ui);
    click_at(ui, 20, 14);
    build_field(ui, buf, sizeof buf);
    optics_ui_test_end(ui);

    /* request + fulfil, then the focused field drains next frame */
    optics_ui_begin(ui, &IN0);
    build_field(ui, buf, sizeof buf);
    optics_ui_request_paste(ui);
    optics_ui_test_end(ui);
    optics_ui_paste(ui, &(optics_ui_paste_opts){.utf8 = "zz", .len = 2});
    optics_ui_begin(ui, &IN0);
    build_field(ui, buf, sizeof buf);
    optics_ui_test_end(ui);
    OT_EXPECT(strcmp(buf, "zz") == 0);

    /* focus moves away, THEN a bound paste arrives: dropped, not delivered */
    strcpy(buf, "abc");
    optics_ui_begin(ui, &IN0);
    build_field(ui, buf, sizeof buf);
    optics_ui_request_paste(ui); /* bound to the field */
    optics_ui_test_end(ui);
    /* click outside: focus clears */
    click_at(ui, 350, 280);
    build_field(ui, buf, sizeof buf);
    optics_ui_test_end(ui);
    optics_ui_paste(ui, &(optics_ui_paste_opts){.utf8 = "QQ", .len = 2});
    optics_ui_begin(ui, &IN0);
    build_field(ui, buf, sizeof buf);
    optics_ui_test_end(ui);
    OT_EXPECT(strcmp(buf, "abc") == 0); /* focus drifted: not delivered */

    optics_ui_release(ui);
}

/* ---- O5: reaped nodes release interaction-owned ids ------------------- */

static void test_reap_reconciles_focus_and_capture(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    /* capture: press the button (active_id set) */
    optics_ui_begin(ui, &IN0);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "Hold"});
    optics_ui_test_end(ui);
    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){20, 16};
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "Hold"});
    optics_ui_id btn = optics_ui_current_id(ui, "Hold");
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_active(ui) == btn);
    optics_ui_set_focus(ui, btn);

    /* stop declaring the button; after the grace window the node reaps and
     * both capture and focus must release */
    for (int f = 0; f < 12; f++) {
        optics_ui_begin(ui, &in); /* mouse still held down */
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "other"});
        optics_ui_test_end(ui);
    }
    OT_EXPECT(optics_ui_active(ui) == 0);
    OT_EXPECT(!optics_ui_focused(ui, btn));

    optics_ui_release(ui);
}

/* ---- O7: a node re-entering from the grace window is not clickable ---- */

static void test_grace_reentry_not_interactive(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    /* two frames to settle prev geometry */
    for (int f = 0; f < 2; f++) {
        optics_ui_begin(ui, &IN0);
        optics_ui_button(ui, &(optics_ui_button_opts){.label = "Blink"});
        optics_ui_test_end(ui);
    }
    /* one frame absent (inside the grace window) */
    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "gap"});
    optics_ui_test_end(ui);

    /* re-appears the same frame a press lands on its old rect: the stale
     * prev_rect must not make it pressable (first-frame rule). */
    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){20, 16};
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    bool pressed = false;
    if (optics_ui_button(ui, &(optics_ui_button_opts){.label = "Blink"}).clicked)
        pressed = true;
    optics_ui_test_end(ui);
    OT_EXPECT(!pressed);

    /* control: a frame later it is interactive again */
    optics_ui_begin(ui, &IN0);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "Blink"});
    optics_ui_test_end(ui);
    in = IN0;
    in.cursor = (optics_gfx_point){20, 16};
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "Blink"});
    optics_ui_test_end(ui);
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    bool clicked = optics_ui_button(ui, &(optics_ui_button_opts){.label = "Blink"}).clicked;
    optics_ui_test_end(ui);
    OT_EXPECT(clicked);

    optics_ui_release(ui);
}

/* ---- C6: empty labels are positional (ADR-0203) ----------------------- */

static void test_empty_label_current_id_matches(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_begin(ui, &IN0);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = ""});
    optics_ui_button(ui, &(optics_ui_button_opts){.label = ""});
    optics_ui_test_end(ui);
    /* Two empty-label buttons are two nodes; neither steals the container
     * (the root keeps its own node) and an empty key names nothing. */
    OT_EXPECT(optics_ui_node_child_count(optics_ui_root(ui)) == 2);
    OT_EXPECT(optics_ui_test_duplicates(ui) == 0);
    OT_EXPECT(optics_ui_current_id(ui, "") == 0);

    optics_ui_release(ui);
}

/* ---- skin chrome: disabled labels and container surfaces ------------- */

/* Relative luminance of an unpacked (non-premultiplied) colour, WCAG form. */
static float test_luminance(optics_gfx_color c) {
    uint8_t r, g, b, a;
    optics_gfx_color_unpack(c, &r, &g, &b, &a);
    float ch[3] = {(float)r / 255.0f, (float)g / 255.0f, (float)b / 255.0f};
    for (int i = 0; i < 3; i++)
        ch[i] = ch[i] <= 0.04045f ? ch[i] / 12.92f : powf((ch[i] + 0.055f) / 1.055f, 2.4f);
    return 0.2126f * ch[0] + 0.7152f * ch[1] + 0.0722f * ch[2];
}

static optics_gfx_color first_cmd_color(const optics_ui_node *n, optics_ui_draw_kind kind) {
    for (uint32_t i = 0; n && i < n->cmd_count; i++)
        if (n->cmds[i].kind == kind)
            return n->cmds[i].color;
    return 0;
}

/* A disabled button keeps its label readable: filling the control AND the text
 * with color_disabled paints an invisible label (fill == label colour), which
 * is what a disabled action used to look like. */
static void test_disabled_button_label_keeps_contrast(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_set_theme(ui, optics_ui_theme_dark());

    optics_ui_begin(ui, &IN0);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "Locked", .box = {.disabled = true}});
    optics_ui_test_end(ui);

    optics_ui_node *n = optics_ui_find(ui, optics_ui_current_id(ui, "Locked"));
    OT_EXPECT(n != nullptr);
    optics_gfx_color fill = first_cmd_color(n, OPTICS_UI_DRAW_RECT);
    optics_gfx_color label = first_cmd_color(n, OPTICS_UI_DRAW_TEXT);
    OT_EXPECT(fill != 0);
    OT_EXPECT(label != 0);
    OT_EXPECT(fill != label);

    float lf = test_luminance(fill);
    float ll = test_luminance(label);
    float ratio = (fmaxf(lf, ll) + 0.05f) / (fminf(lf, ll) + 0.05f);
    OT_EXPECT(ratio >= 2.0f);

    optics_ui_release(ui);
}

/* `optics_ui_layout_opts.box` is documented as the "sole source of geometry,
 * constraints, identity, style": a container built with only `box.style`
 * surface atoms has to paint that surface, not silently render nothing. */
static void test_container_box_style_paints_surface(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_gfx_color card = optics_gfx_color_rgba(0x20, 0x30, 0x40, 0xff);

    optics_ui_style st = optics_ui_style_init();
    st.fields = OPTICS_UI_STYLE_BG | OPTICS_UI_STYLE_CORNER_RADIUS;
    st.bg = card;
    st.corner_radius = 10.0f;

    optics_ui_begin(ui, &IN0);
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .box = {.id = "styled_card", .style = st},
                               });
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "Inside"});
    optics_ui_close(ui);
    optics_ui_test_end(ui);

    optics_ui_node *n = optics_ui_find(ui, optics_ui_current_id(ui, "styled_card"));
    OT_EXPECT(n != nullptr);
    OT_EXPECT(first_cmd_color(n, OPTICS_UI_DRAW_RECT) == card);

    optics_ui_release(ui);
}

/* A scroll area reserves its bar's gutter when it measures too, so
 * intrinsically sized rows are not clipped by the width arrange takes away. */
static void test_scroll_gutter_counts_in_measure(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_theme theme = optics_ui_theme_dark();
    optics_ui_set_theme(ui, theme);

    optics_ui_begin(ui, &IN0);
    optics_ui_scroll_begin(ui,
                           &(optics_ui_scroll_opts){.box = {.id = "measured", .height = 40.0f}});
    for (int i = 0; i < 4; i++) {
        optics_ui_size(ui, 120.0f, 24.0f);
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "Row"});
    }
    optics_ui_scroll_end(ui);
    optics_ui_test_end(ui);

    optics_ui_node *scroll = optics_ui_find(ui, optics_ui_current_id(ui, "measured"));
    OT_EXPECT(scroll != nullptr);
    /* Content is 120 wide and overflows vertically: the solved width has to
     * cover the content PLUS the chrome it reserves. */
    OT_EXPECT(optics_ui_node_bounds(scroll).w >= 120.0f + theme.scrollbar_width);

    optics_ui_release(ui);
}

/* A measured checkbox draws a stroked check glyph, not a filled square: the
 * mark is a built-in icon so it scales with the box instead of being a
 * placeholder rectangle. */
static void test_checked_box_draws_check_glyph(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    bool on = true;
    bool off = false;

    optics_ui_begin(ui, &IN0);
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.box = {.id = "on"}, .value = &on});
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.box = {.id = "off"}, .value = &off});
    optics_ui_test_end(ui);

    optics_ui_node *checked = optics_ui_find(ui, optics_ui_current_id(ui, "on"));
    optics_ui_node *unchecked = optics_ui_find(ui, optics_ui_current_id(ui, "off"));
    OT_EXPECT(checked != nullptr && unchecked != nullptr);

    bool checked_glyph = false;
    for (uint32_t i = 0; i < checked->cmd_count; i++)
        if (checked->cmds[i].kind == OPTICS_UI_DRAW_ICON &&
            checked->cmds[i].icon_id == OPTICS_UI_ICON_CHECK)
            checked_glyph = true;
    OT_EXPECT(checked_glyph);

    bool unchecked_glyph = false;
    for (uint32_t i = 0; i < unchecked->cmd_count; i++)
        if (unchecked->cmds[i].kind == OPTICS_UI_DRAW_ICON)
            unchecked_glyph = true;
    OT_EXPECT(!unchecked_glyph);

    optics_ui_release(ui);
}

int main(void) {
    test_return_activates_focused_button();
    test_space_toggles_focused_checkbox();
    test_roles_are_wired();
    test_band_overflow_is_flagged();
    test_key_count_clamped();
    test_paste_bound_to_requester();
    test_reap_reconciles_focus_and_capture();
    test_grace_reentry_not_interactive();
    test_empty_label_current_id_matches();
    test_disabled_button_label_keeps_contrast();
    test_container_box_style_paints_surface();
    test_scroll_gutter_counts_in_measure();
    test_checked_box_draws_check_glyph();
    return OT_REPORT();
}
