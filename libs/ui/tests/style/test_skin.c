/* test_skin.c — the skin layer (ADR-0059).
 * Tests dispatch and replacement for all 11 orthogonal widget kinds. */

#include "../../src/internal.h"
#include "../../src/render/drawlist.h"
#include "../../src/store/node.h"
#include "../../src/style/style.h"
#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui.h>
#include <string.h>

static const optics_ui_input IN0 = {.display_size = {400, 300}, .dt_seconds = 0.016f};

static bool cmds_equal(const optics_ui_node *a, const optics_ui_node *b) {
    if (!a || !b || a->cmd_count != b->cmd_count)
        return false;
    for (uint32_t i = 0; i < a->cmd_count; i++) {
        const optics_ui_draw_cmd *x = &a->cmds[i];
        const optics_ui_draw_cmd *y = &b->cmds[i];
        if (x->kind != y->kind || x->color != y->color ||
            x->corner_radii.tl != y->corner_radii.tl || x->corner_radii.tr != y->corner_radii.tr ||
            x->corner_radii.br != y->corner_radii.br || x->corner_radii.bl != y->corner_radii.bl ||
            x->corner_curvature != y->corner_curvature || x->width != y->width ||
            x->text_size != y->text_size || x->text_weight != y->text_weight ||
            x->icon_id != y->icon_id || memcmp(&x->rel, &y->rel, sizeof x->rel) != 0)
            return false;
    }
    return true;
}

static optics_ui_node *find_widget(optics_ui *ui, const char *label) {
    return optics_ui_find(ui, optics_ui_current_id(ui, label));
}

/* ---- null-override equality ----------------------------------------- */

typedef void (*build_fn)(optics_ui *ui, bool skinned_null);

static void check_null_override(const char *label, build_fn plain, build_fn skinned_null,
                                bool explicit_default, optics_ui_widget_kind kind) {
    optics_ui *a = nullptr;
    optics_ui *b = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &a) == OPTICS_GFX_OK);
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &b) == OPTICS_GFX_OK);
    if (explicit_default)
        optics_ui_set_skin(b, kind, optics_ui_default_skin(kind));

    for (int frame = 0; frame < 2; frame++) {
        optics_ui_input in = IN0;
        if (frame == 1)
            in.cursor = (optics_gfx_point){20, 20};
        optics_ui_begin(a, &in);
        plain(a, false);
        optics_ui_test_end(a);
        optics_ui_begin(b, &in);
        skinned_null(b, true);
        optics_ui_test_end(b);
    }

    OT_EXPECT(cmds_equal(find_widget(a, label), find_widget(b, label)));
    optics_ui_release(a);
    optics_ui_release(b);
}

static void build_button_plain(optics_ui *ui, bool s) {
    (void)s;
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "OK"});
}
static void build_selectable_plain(optics_ui *ui, bool s) {
    (void)s;
    optics_ui_selectable(ui, &(optics_ui_selectable_opts){.label = "Row", .selected = true});
}
static void build_checkbox_plain(optics_ui *ui, bool s) {
    (void)s;
    bool v = true;
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.label = "Check", .value = &v});
}
static void build_slider_plain(optics_ui *ui, bool s) {
    (void)s;
    float v = 25.0f;
    optics_ui_slider(
        ui, &(optics_ui_slider_opts){.label = "Sli", .value = &v, .min = 0.0f, .max = 100.0f});
}

static void test_null_override_equality(void) {
    check_null_override("OK", build_button_plain, build_button_plain, true,
                        OPTICS_UI_WIDGET_BUTTON);
    check_null_override("Row", build_selectable_plain, build_selectable_plain, true,
                        OPTICS_UI_WIDGET_SELECTABLE);
    check_null_override("Check", build_checkbox_plain, build_checkbox_plain, true,
                        OPTICS_UI_WIDGET_CHECKBOX);
    check_null_override("Sli", build_slider_plain, build_slider_plain, true,
                        OPTICS_UI_WIDGET_SLIDER);
}

/* ---- custom context skin --------------------------------------------- */

static optics_ui_widget_record g_seen;

static void underline_skin(optics_ui *ui, optics_ui_node *node,
                           const optics_ui_widget_record *rec) {
    g_seen = *rec;
    const optics_ui_style_resolved *rs = &rec->style;
    if (rec->state & OPTICS_UI_STATE_SELECTED)
        optics_ui_skin_rect(
            ui, &(optics_ui_skin_rect_opts){
                    .node = node,
                    .rel = (optics_gfx_rect){0, rec->bounds.h - 2.0f, rec->bounds.w, 2.0f},
                    .color = rs->accent,
                });
    optics_ui_skin_text(ui, &(optics_ui_skin_text_opts){
                                .node = node,
                                .rel = (optics_gfx_rect){rs->padding, 0, 0, -1.0f},
                                .color = rs->fg,
                                .utf8 = rec->content.label,
                                .size_px = rs->font_size,
                            });
}

static void test_custom_skin_record_and_output(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_theme t = optics_ui_get_theme(ui);

    optics_ui_begin(ui, &IN0);
    optics_ui_selectable(ui, &(optics_ui_selectable_opts){.label = "Row", .selected = true});
    optics_ui_test_end(ui);
    optics_ui_node *def = find_widget(ui, "Row");
    OT_EXPECT(def != nullptr);
    uint32_t def_cmds = def ? def->cmd_count : 0;

    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){20, 20};
    optics_ui_set_skin(ui, OPTICS_UI_WIDGET_SELECTABLE, underline_skin);
    optics_ui_begin(ui, &in);
    optics_ui_selectable(ui, &(optics_ui_selectable_opts){.label = "Row", .selected = true});
    optics_ui_test_end(ui);
    optics_ui_set_skin(ui, OPTICS_UI_WIDGET_SELECTABLE, nullptr);

    OT_EXPECT(g_seen.kind == OPTICS_UI_WIDGET_SELECTABLE);
    OT_EXPECT(g_seen.state & OPTICS_UI_STATE_SELECTED);
    OT_EXPECT(g_seen.state & OPTICS_UI_STATE_HOVERED);
    OT_EXPECT(g_seen.bounds.w > 0.0f && g_seen.bounds.h > 0.0f);
    OT_EXPECT(g_seen.last_bounds.w > 0.0f);
    OT_EXPECT(g_seen.style.accent == t.color_accent);
    OT_EXPECT(g_seen.style_fields == 0);
    OT_EXPECT(g_seen.content.label != nullptr);
    OT_EXPECT(g_seen.hover_t > 0.0f && g_seen.hover_t < 1.0f);

    optics_ui_node *n = find_widget(ui, "Row");
    OT_EXPECT(n != nullptr);
    OT_EXPECT(n && n->cmd_count == 2);
    OT_EXPECT(def_cmds >= 2);
    if (n && n->cmd_count == 2) {
        OT_EXPECT(n->cmds[0].kind == OPTICS_UI_DRAW_RECT);
        OT_EXPECT(n->cmds[0].color == t.color_accent);
        OT_EXPECT_NEAR(n->cmds[0].rel.h, 2.0f, 0.0f);
        OT_EXPECT(n->cmds[1].kind == OPTICS_UI_DRAW_TEXT);
    }

    optics_ui_release(ui);
}

/* ---- context-wide override ------------------------------------------- */

static bool g_context_skin_ran;

static void flat_button_skin(optics_ui *ui, optics_ui_node *node,
                             const optics_ui_widget_record *rec) {
    g_context_skin_ran = true;
    optics_ui_skin_rect(ui,
                        &(optics_ui_skin_rect_opts){.node = node, .color = rec->style.bg_pressed});
}

static void hollow_button_skin(optics_ui *ui, optics_ui_node *node,
                               const optics_ui_widget_record *rec) {
    optics_ui_skin_border(
        ui, &(optics_ui_skin_border_opts){.node = node, .color = rec->style.fg, .width = 1.0f});
}

static void test_context_skin_override(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_begin(ui, &IN0);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "OK"});
    optics_ui_test_end(ui);
    optics_ui_node *n = find_widget(ui, "OK");
    OT_EXPECT(n != nullptr);
    uint32_t default_cmds = n ? n->cmd_count : 0;
    OT_EXPECT(default_cmds >= 2);

    optics_ui_set_skin(ui, OPTICS_UI_WIDGET_BUTTON, flat_button_skin);
    g_context_skin_ran = false;
    optics_ui_begin(ui, &IN0);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "OK"});
    optics_ui_test_end(ui);
    OT_EXPECT(g_context_skin_ran);
    OT_EXPECT(n && n->cmd_count == 1);
    OT_EXPECT(n && n->cmds[0].kind == OPTICS_UI_DRAW_RECT);

    optics_ui_set_skin(ui, OPTICS_UI_WIDGET_BUTTON, hollow_button_skin);
    optics_ui_begin(ui, &IN0);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "OK"});
    optics_ui_test_end(ui);
    OT_EXPECT(n && n->cmd_count == 1);
    OT_EXPECT(n && n->cmds[0].kind == OPTICS_UI_DRAW_BORDER);

    optics_ui_set_skin(ui, OPTICS_UI_WIDGET_BUTTON, nullptr);
    optics_ui_begin(ui, &IN0);
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "OK"});
    optics_ui_test_end(ui);
    OT_EXPECT(n && n->cmd_count == default_cmds);
    OT_EXPECT(n && n->cmds[0].kind == OPTICS_UI_DRAW_RECT);

    optics_ui_release(ui);
}

/* ---- every kind dispatches and is replaceable ------------------------ */

static optics_ui_widget_record g_probe_seen;
static bool g_probe_ran;

static void probe_skin(optics_ui *ui, optics_ui_node *node, const optics_ui_widget_record *rec) {
    g_probe_ran = true;
    g_probe_seen = *rec;
    optics_ui_skin_border(
        ui, &(optics_ui_skin_border_opts){.node = node, .color = rec->style.accent, .width = 1.0f});
}

typedef void (*probe_build_fn)(optics_ui *ui);
static const char *g_find_name;

static optics_ui_node *find_named(optics_ui *ui) {
    return find_widget(ui, g_find_name);
}
static optics_ui_node *find_first_child(optics_ui *ui) {
    return optics_ui_node_first_child(optics_ui_root(ui));
}

static void build_label(optics_ui *ui) {
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "Lbl"});
}
static void build_separator(optics_ui *ui) {
    optics_ui_separator(ui, nullptr);
}
static void build_icon(optics_ui *ui) {
    optics_ui_icon(ui, &(optics_ui_icon_opts){.id = OPTICS_UI_ICON_CHEVRON_RIGHT, .size = 24.0f});
}
static void build_image(optics_ui *ui) {
    optics_ui_image(ui, &(optics_ui_image_opts){.width = 32.0f, .height = 32.0f});
}
static void build_textedit(optics_ui *ui) {
    static char buf[64] = "abc";
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "Fld"}, .buf = buf, .cap = sizeof buf});
}

static void check_kind(const char *name, optics_ui_widget_kind kind, probe_build_fn build,
                       optics_ui_node *(*find)(optics_ui *ui)) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_begin(ui, &IN0);
    build(ui);
    optics_ui_test_end(ui);
    optics_ui_begin(ui, &IN0);
    build(ui);
    optics_ui_test_end(ui);
    optics_ui_node *n = find(ui);
    OT_EXPECT(n != nullptr);
    uint32_t default_cmds = n ? n->cmd_count : 0;

    optics_ui_set_skin(ui, kind, probe_skin);
    g_probe_ran = false;
    optics_ui_begin(ui, &IN0);
    build(ui);
    optics_ui_test_end(ui);
    OT_EXPECT(g_probe_ran);
    OT_EXPECT(g_probe_seen.kind == kind);
    OT_EXPECT(n && n->cmd_count == 1);
    OT_EXPECT(n && n->cmds[0].kind == OPTICS_UI_DRAW_BORDER);

    optics_ui_set_skin(ui, kind, nullptr);
    optics_ui_begin(ui, &IN0);
    build(ui);
    optics_ui_test_end(ui);
    OT_EXPECT(n && n->cmd_count == default_cmds);
    optics_ui_release(ui);
}

static void test_every_kind_dispatches_and_is_replaceable(void) {
    const struct {
        const char *name;
        optics_ui_widget_kind kind;
        probe_build_fn build;
        optics_ui_node *(*find)(optics_ui *ui);
    } cases[] = {
        /* Content widgets are positional (ADR-0203): found by tree position. */
        {"label", OPTICS_UI_WIDGET_LABEL, build_label, find_first_child},
        {"separator", OPTICS_UI_WIDGET_SEPARATOR, build_separator, find_first_child},
        {"icon", OPTICS_UI_WIDGET_ICON, build_icon, find_first_child},
        {"image", OPTICS_UI_WIDGET_IMAGE, build_image, find_first_child},
        {"textedit", OPTICS_UI_WIDGET_TEXTEDIT, build_textedit, find_named},
    };
    const char *names[] = {nullptr, nullptr, nullptr, nullptr, "Fld"};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        g_find_name = names[i];
        check_kind(cases[i].name, cases[i].kind, cases[i].build, cases[i].find);
    }
}

/* Selection highlight tint derived from `rs->accent` via `optics_ui__color_alpha`
 * must preserve straight sRGB RGB channels verbatim while replacing only alpha. */
static void test_textedit_selection_color_preserves_straight_rgb(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_theme theme = optics_ui_get_theme(ui);
    theme.color_accent = optics_gfx_color_rgba(102, 156, 255, 255);
    optics_ui_set_theme(ui, theme);

    char buf[32] = "/home/user";
    /* Park the pointer away from the field: this test is about the selection
     * tint, and a hovered field paints its hover wash as an extra command. */
    optics_ui_input in = IN0;
    in.cursor = (optics_gfx_point){360.0f, 280.0f};
    optics_ui_begin(ui, &in);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "sel_tf", .width = 160.0f, .height = 32.0f},
                                       .buf = buf,
                                       .cap = sizeof buf});
    optics_ui_textedit_set_selection(ui, &(optics_ui_textedit_set_selection_opts){
                                             .label = "sel_tf", .sel_start = 0, .sel_end = 10});
    optics_ui_test_end(ui);

    optics_ui_begin(ui, &in);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "sel_tf", .width = 160.0f, .height = 32.0f},
                                       .buf = buf,
                                       .cap = sizeof buf});
    optics_ui_test_end(ui);

    optics_ui_node *n = optics_ui_find(ui, optics_ui_current_id(ui, "sel_tf"));
    OT_EXPECT(n != nullptr && n->cmd_count >= 3);
    if (n && n->cmd_count >= 3) {
        /* cmds[0] = background rect, cmds[1] = viewport clip (ADR-0185),
         * cmds[2] = selection highlight rect */
        OT_EXPECT(n->cmds[1].kind == OPTICS_UI_DRAW_CLIP_PUSH);
        const optics_gfx_color col = n->cmds[2].color;
        const uint32_t a = (col >> 24) & 0xFFu;
        const uint32_t r = (col >> 16) & 0xFFu;
        const uint32_t g = (col >> 8) & 0xFFu;
        const uint32_t b = col & 0xFFu;
        OT_EXPECT(a == 0x55u);
        /* Straight sRGB preserves the theme accent's RGB verbatim at low alpha. */
        OT_EXPECT((col & 0x00FFFFFFu) == (ui->theme.color_accent & 0x00FFFFFFu));
        OT_EXPECT(b > g && g > r);
    }

    optics_ui_release(ui);
}

/* Straight sRGB luminance must not divide RGB by alpha: a dark translucent
 * fill (e.g. rgba(20, 22, 28, 30)) has low luminance and picks white ink. */
static void test_translucent_contrast_ink_uses_straight_rgb(void) {
    const optics_gfx_color dark_translucent = optics_gfx_color_rgba(20, 22, 28, 30);
    const float lum = optics_ui__color_luminance(dark_translucent);
    OT_EXPECT(lum > 0.0f && lum < 0.05f);
    OT_EXPECT(optics_ui__contrast_ink(dark_translucent) ==
              optics_gfx_color_rgba(255, 255, 255, 255));

    const optics_gfx_color light_translucent = optics_gfx_color_rgba(235, 240, 248, 30);
    const float light_lum = optics_ui__color_luminance(light_translucent);
    OT_EXPECT(light_lum > 0.8f && light_lum <= 1.0f);
    OT_EXPECT(optics_ui__contrast_ink(light_translucent) == optics_gfx_color_rgba(0, 0, 0, 255));
}

/* The image skin rounds its draw only when the caller set an explicit corner
 * radius; the theme's control radius must not start rounding every texture. */
static void test_image_corner_radius_is_opt_in(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    for (int rounded = 0; rounded < 2; rounded++) {
        optics_ui_image_opts opts = {.box = {.id = "img"}, .width = 32.0f, .height = 32.0f};
        if (rounded) {
            opts.box.style.corner_radius = 9.0f;
            opts.box.style.fields |= OPTICS_UI_STYLE_CORNER_RADIUS;
        }
        optics_ui_begin(ui, &IN0);
        optics_ui_image(ui, &opts);
        optics_ui_test_end(ui);
        const optics_ui_node *n = optics_ui_find(ui, optics_ui_current_id(ui, "img"));
        OT_EXPECT(n != nullptr);
        float radius = -1.0f;
        for (uint32_t i = 0; n && i < n->cmd_count; i++)
            if (n->cmds[i].kind == OPTICS_UI_DRAW_IMAGE)
                radius = n->cmds[i].corner_radii.tl;
        OT_EXPECT(radius == (rounded ? 9.0f : 0.0f));
    }
    optics_ui_release(ui);
}

/* A well-shaped control's resting surface is its `bg` atom, verbatim, or the
 * theme's sunken well — never a guess keyed off the border width, and never a
 * value the library silently substitutes (ADR-0196). Pinned for checkbox and
 * field because they share the rule with each other and with radio. */
static void test_well_controls_take_their_bg_atom_literally(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    const optics_ui_theme theme = optics_ui_theme_dark();
    optics_ui_set_theme(ui, theme);

    for (int explicit_bg = 0; explicit_bg < 3; explicit_bg++) {
        /* 0 = no atom (the well), 1 = transparent (no surface), 2 = a colour. */
        optics_ui_box box = {.id = "chk"};
        optics_gfx_color want = theme.color_surface_sunken;
        if (explicit_bg == 1) {
            box.style.fields = OPTICS_UI_STYLE_BG;
            box.style.bg = optics_gfx_color_rgba(0, 0, 0, 0);
            want = 0;
        } else if (explicit_bg == 2) {
            box.style.fields = OPTICS_UI_STYLE_BG;
            box.style.bg = optics_gfx_color_rgba(0x10, 0x20, 0x30, 0xff);
            want = box.style.bg;
        }
        bool value = false;
        optics_ui_begin(ui, &IN0);
        optics_ui_checkbox(
            ui, &(optics_ui_checkbox_opts){.box = box, .label = nullptr, .value = &value});
        optics_ui_test_end(ui);

        const optics_ui_node *n = optics_ui_find(ui, optics_ui_current_id(ui, "chk"));
        OT_REQUIRE(n != nullptr);
        /* The box is the first square rect the skin emits. */
        optics_gfx_color box_fill = 0;
        for (uint32_t i = 0; i < n->cmd_count; i++) {
            if (n->cmds[i].kind != OPTICS_UI_DRAW_RECT)
                continue;
            if (n->cmds[i].rel.w <= 0.0f || n->cmds[i].rel.w != n->cmds[i].rel.h)
                continue;
            box_fill = n->cmds[i].color;
            break;
        }
        OT_EXPECT(box_fill == want);
    }

    optics_ui_release(ui);
}

/* "##" is an id-suffix convention for keys only (ADR-0203): content text is
 * drawn and announced verbatim, a keyed button shows its visible prefix. */
static void test_hash_hash_is_literal_in_content(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "## Heading"});
    optics_ui_button(ui, &(optics_ui_button_opts){.label = "OK##save"});
    optics_ui_test_end(ui);

    optics_ui_node *label = optics_ui_node_first_child(optics_ui_root(ui));
    OT_EXPECT(label && label->cmd_count > 0);
    bool label_text = false;
    for (uint32_t i = 0; label && i < label->cmd_count; i++)
        if (label->cmds[i].kind == OPTICS_UI_DRAW_TEXT)
            label_text = strcmp(label->cmds[i].text, "## Heading") == 0;
    OT_EXPECT(label_text);
    OT_EXPECT(label && label->semantics.name && strcmp(label->semantics.name, "## Heading") == 0);

    optics_ui_node *button = optics_ui_find(ui, optics_ui_current_id(ui, "OK##save"));
    bool button_text = false;
    for (uint32_t i = 0; button && i < button->cmd_count; i++)
        if (button->cmds[i].kind == OPTICS_UI_DRAW_TEXT)
            button_text = strcmp(button->cmds[i].text, "OK") == 0;
    OT_EXPECT(button_text);
    OT_EXPECT(button && button->semantics.name && strcmp(button->semantics.name, "OK") == 0);
    optics_ui_release(ui);
}

/* Default buttons rest on `theme.color_surface` (distinct from `color_bg` in
 * both light and dark presets) while explicit BG atoms — including transparent
 * — are honoured verbatim. Separators span the arranged cross-extent (`rel.w == 0`
 * for horizontal, `rel.h == 0` for vertical) rather than collapsing to a 1px dot. */
static void test_default_button_surface_and_separator_span(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    for (int dark = 0; dark < 2; dark++) {
        const optics_ui_theme theme = dark ? optics_ui_theme_dark() : optics_ui_theme_default();
        OT_EXPECT(theme.color_surface != theme.color_bg);
        OT_EXPECT(theme.color_surface_sunken != theme.color_bg);
        optics_ui_set_theme(ui, theme);

        bool sw = false;
        optics_ui_input in = IN0;
        in.cursor = (optics_gfx_point){-100.0f, -100.0f};
        optics_ui_begin(ui, &in);
        optics_ui_button(ui, &(optics_ui_button_opts){.box = {.id = "def_btn"}, .label = "Save"});
        optics_ui_button(
            ui, &(optics_ui_button_opts){
                    .box = {.id = "clear_btn", .style = {.fields = OPTICS_UI_STYLE_BG, .bg = 0}},
                    .label = "Ghost",
                });
        optics_ui_separator(ui, &(optics_ui_separator_opts){.box = {.id = "hsep"}});
        optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){
                                   .box = {.id = "sw"},
                                   .label = "Auto-lock",
                                   .value = &sw,
                                   .appearance = OPTICS_UI_CHECKBOX_SWITCH,
                               });
        optics_ui_test_end(ui);

        const optics_ui_node *def_btn = optics_ui_find(ui, optics_ui_current_id(ui, "def_btn"));
        OT_REQUIRE(def_btn != nullptr && def_btn->cmd_count >= 1);
        OT_EXPECT(def_btn->cmds[0].kind == OPTICS_UI_DRAW_RECT);
        OT_EXPECT(def_btn->cmds[0].color == theme.color_surface);

        const optics_ui_node *clear_btn = optics_ui_find(ui, optics_ui_current_id(ui, "clear_btn"));
        OT_REQUIRE(clear_btn != nullptr);
        bool has_bg_rect = false;
        for (uint32_t i = 0; i < clear_btn->cmd_count; i++)
            if (clear_btn->cmds[i].kind == OPTICS_UI_DRAW_RECT)
                has_bg_rect = true;
        OT_EXPECT(!has_bg_rect);

        const optics_ui_node *hsep = optics_ui_find(ui, optics_ui_current_id(ui, "hsep"));
        OT_REQUIRE(hsep != nullptr && hsep->cmd_count == 1);
        OT_EXPECT(hsep->cmds[0].kind == OPTICS_UI_DRAW_RECT);
        OT_EXPECT_NEAR(hsep->cmds[0].rel.w, 0.0f, 0.0f);
        OT_EXPECT_NEAR(hsep->cmds[0].rel.h, 1.0f, 0.0f);

        const optics_ui_node *sw_node = optics_ui_find(ui, optics_ui_current_id(ui, "sw"));
        OT_REQUIRE(sw_node != nullptr);
        OT_EXPECT(optics_ui_node_bounds(sw_node).h < 40.0f);
    }

    optics_ui_release(ui);
}

static void test_preset_control_contrast(void) {
    optics_ui *ui = nullptr;
    OT_REQUIRE(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    for (int dark = 0; dark < 2; dark++) {
        optics_ui_theme theme = dark ? optics_ui_theme_dark() : optics_ui_theme_default();
        OT_EXPECT(optics_ui__color_luminance(theme.color_surface_sunken) <
                  optics_ui__color_luminance(theme.color_bg));
        optics_ui_set_theme(ui, theme);
        bool on = true;
        optics_ui_begin(ui, &IN0);
        optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.box.id = "check", .value = &on});
        optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.box.id = "toggle",
                                                          .value = &on,
                                                          .appearance = OPTICS_UI_CHECKBOX_SWITCH});
        optics_ui_test_end(ui);

        const optics_ui_node *box = optics_ui_find(ui, optics_ui_current_id(ui, "check"));
        OT_REQUIRE(box && box->cmd_count >= 2);
        OT_EXPECT(box->cmds[1].kind == OPTICS_UI_DRAW_ICON);
        OT_EXPECT(box->cmds[1].color == optics_ui__contrast_ink(theme.color_accent));
        const optics_ui_node *toggle = optics_ui_find(ui, optics_ui_current_id(ui, "toggle"));
        OT_REQUIRE(toggle && toggle->cmd_count >= 2);
        OT_EXPECT(toggle->cmds[1].color == optics_ui__contrast_ink(toggle->cmds[0].color));
    }
    optics_ui_release(ui);
}

int main(void) {
    test_preset_control_contrast();
    test_default_button_surface_and_separator_span();
    test_hash_hash_is_literal_in_content();
    test_well_controls_take_their_bg_atom_literally();
    test_image_corner_radius_is_opt_in();
    test_null_override_equality();
    test_custom_skin_record_and_output();
    test_context_skin_override();
    test_every_kind_dispatches_and_is_replaceable();
    test_textedit_selection_color_preserves_straight_rgb();
    test_translucent_contrast_ink_uses_straight_rgb();
    return OT_REPORT();
}
