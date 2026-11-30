/*
 * examples/showcase/common/design.h — shared visual design tokens and layout
 * helpers for Optics flagship showcase applications (ADR-0171).
 *
 * Strictly uses public <optics/ui.h> APIs. Enforces a consistent 8px spacing
 * scale, typographic hierarchy, card surfaces, and property rows across
 * the showcase applications (currently widget_gallery).
 */

#ifndef OPTICS_SHOWCASE_DESIGN_H
#define OPTICS_SHOWCASE_DESIGN_H

#include <optics/gfx/math.h>
#include <optics/ui.h>

#include <stdbool.h>
#include <stdint.h>

/* 8px spacing scale */
enum : int32_t {
    DS_SPACE_XS = 4,
    DS_SPACE_SM = 8,
    DS_SPACE_MD = 12,
    DS_SPACE_LG = 16,
    DS_SPACE_XL = 24,
    DS_SPACE_2XL = 32,
};

/* Type scale (logical px): one ramp for every showcase page. Ad-hoc sizes
 * (13.5, 12.5, 11.5) are how a layout ends up feeling assembled instead of
 * designed — the eye reads the inconsistency as "unpolished" without being
 * able to name it. */
enum : int32_t {
    DS_TYPE_TITLE = 24,      /* page title */
    DS_TYPE_VALUE = 18,      /* metric value, wordmark */
    DS_TYPE_CARD_TITLE = 15, /* card heading */
    DS_TYPE_BODY = 13,       /* running text, subtitles, captions */
    DS_TYPE_CAPTION = 12,    /* secondary meta line */
    DS_TYPE_EYEBROW = 11,    /* section headings, metric keys */
};

typedef struct ds_palette {
    optics_gfx_color canvas_bg;      /* page / window background */
    optics_gfx_color sidebar_bg;     /* navigation rail, one plane above the canvas */
    optics_gfx_color card_bg;        /* resting container surface */
    optics_gfx_color card_border;
    optics_gfx_color subtle_bg;      /* faintest tint: badges, zebra rows */
    optics_gfx_color hover_bg;       /* pointer-over control surface */
    optics_gfx_color active_bg;      /* pressed / selected control surface */
    optics_gfx_color sunken_bg;      /* wells: inputs, tracks, unchecked boxes */
    optics_gfx_color control_bg;     /* resting surface of a control on a card */
    optics_gfx_color elevated_bg;    /* popups, menus, tooltips */
    optics_gfx_color text_primary;
    optics_gfx_color text_secondary;
    optics_gfx_color text_muted;
    optics_gfx_color text_disabled;
    optics_gfx_color accent;
    optics_gfx_color accent_soft;
    optics_gfx_color accent_border;
} ds_palette;

/* One palette, one hierarchy: canvas (darkest) < rail < card < elevated,
 * with `sunken_bg` strictly below the rail and the card so borderless
 * controls (checkbox boxes, input wells, slider tracks, segmented tracks)
 * keep a visible boundary without a single stroke. The dark and light sets
 * are the same ramp mirrored, which is what lets every page look like it
 * belongs to the same application. */
static inline ds_palette ds_palette_for(bool dark) {
    if (dark) {
        return (ds_palette){
            .canvas_bg = optics_gfx_color_rgba(12, 14, 19, 255),
            .sidebar_bg = optics_gfx_color_rgba(22, 26, 34, 255),
            .card_bg = optics_gfx_color_rgba(30, 35, 45, 255),
            .card_border = optics_gfx_color_rgba_premul(255, 255, 255, 26),
            .subtle_bg = optics_gfx_color_rgba_premul(255, 255, 255, 14),
            .hover_bg = optics_gfx_color_rgba(44, 51, 65, 255),
            .active_bg = optics_gfx_color_rgba_premul(96, 165, 250, 40),
            .sunken_bg = optics_gfx_color_rgba(10, 12, 16, 255),
            .control_bg = optics_gfx_color_rgba(40, 46, 60, 255),
            .elevated_bg = optics_gfx_color_rgba(52, 60, 78, 255),
            .text_primary = optics_gfx_color_rgba(241, 245, 249, 255),
            .text_secondary = optics_gfx_color_rgba(148, 163, 184, 255),
            .text_muted = optics_gfx_color_rgba(107, 122, 143, 255),
            .text_disabled = optics_gfx_color_rgba(96, 108, 126, 255),
            .accent = optics_gfx_color_rgba(96, 165, 250, 255),
            .accent_soft = optics_gfx_color_rgba_premul(59, 130, 246, 38),
            .accent_border = optics_gfx_color_rgba_premul(96, 165, 250, 96),
        };
    }
    return (ds_palette){
        .canvas_bg = optics_gfx_color_rgba(240, 243, 248, 255),
        .sidebar_bg = optics_gfx_color_rgba(255, 255, 255, 255),
        .card_bg = optics_gfx_color_rgba(255, 255, 255, 255),
        .card_border = optics_gfx_color_rgba_premul(15, 23, 42, 26),
        .subtle_bg = optics_gfx_color_rgba_premul(15, 23, 42, 12),
        .hover_bg = optics_gfx_color_rgba(233, 238, 245, 255),
        .active_bg = optics_gfx_color_rgba_premul(37, 99, 235, 30),
        .sunken_bg = optics_gfx_color_rgba(219, 225, 235, 255),
        .control_bg = optics_gfx_color_rgba(244, 246, 250, 255),
        .elevated_bg = optics_gfx_color_rgba(255, 255, 255, 255),
        .text_primary = optics_gfx_color_rgba(15, 23, 42, 255),
        .text_secondary = optics_gfx_color_rgba(71, 85, 105, 255),
        .text_muted = optics_gfx_color_rgba(100, 116, 139, 255),
        .text_disabled = optics_gfx_color_rgba(148, 163, 184, 255),
        .accent = optics_gfx_color_rgba(37, 99, 235, 255),
        .accent_soft = optics_gfx_color_rgba_premul(37, 99, 235, 24),
        .accent_border = optics_gfx_color_rgba_premul(37, 99, 235, 72),
    };
}

/* Map the palette onto the FULL theme token set. Overriding only a subset
 * (bg/accent) leaves the stock hover / active / surface / scrollbar tokens
 * in place, and the page then speaks two design languages at once: pressed
 * states in stock grey on a custom canvas, buttons and wells in the wrong
 * plane. Every token the default skins read is derived from `p` here. */
static inline void ds_apply_showcase_theme(optics_ui *ui, bool dark) {
    optics_ui_theme th = dark ? optics_ui_theme_dark() : optics_ui_theme_default();
    const ds_palette p = ds_palette_for(dark);
    th.color_bg = p.canvas_bg;
    th.color_fg = p.text_primary;
    th.color_border = p.card_border;
    th.color_hover = p.hover_bg;
    th.color_active = p.active_bg;
    th.color_disabled = p.text_disabled;
    th.color_accent = p.accent;
    th.color_surface = p.card_bg;
    th.color_surface_sunken = p.sunken_bg;
    th.color_surface_elevated = p.elevated_bg;

    /* A bare thumb on the surface, no track bed: the track rectangle reads
     * as a second gutter next to the content and doubles the visual weight
     * of every scroll area. */
    th.color_scrollbar_track = 0;
    th.color_scrollbar_thumb = dark ? optics_gfx_color_rgba_premul(148, 163, 184, 70)
                                    : optics_gfx_color_rgba_premul(15, 23, 42, 60);
    th.color_scrollbar_thumb_hover = dark ? optics_gfx_color_rgba_premul(148, 163, 184, 110)
                                          : optics_gfx_color_rgba_premul(15, 23, 42, 100);
    th.color_scrollbar_thumb_active = dark ? optics_gfx_color_rgba_premul(148, 163, 184, 150)
                                           : optics_gfx_color_rgba_premul(15, 23, 42, 140);

    th.color_slider_track = p.sunken_bg;
    th.color_slider_fill = p.accent;
    th.color_slider_knob = p.text_primary;

    th.corner_radius = 8.0f;
    optics_ui_set_theme(ui, th);
}

static inline void ds_page_header(optics_ui *ui, const ds_palette *p, const char *title,
                                  const char *subtitle) {
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.gap = DS_SPACE_XS});
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = title,
                            .size = (float)DS_TYPE_TITLE,
                            .weight = 650.0f,
                            .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text_primary}},
                        });
    if (subtitle && subtitle[0]) {
        optics_ui_label(
            ui, &(optics_ui_label_opts){
                    .text = subtitle,
                    .size = (float)DS_TYPE_BODY,
                    .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text_secondary}},
                });
    }
    optics_ui_close(ui);
}

/* Optical hang. A filled selection surface that ends exactly on a glyph edge
 * reads as INSET by that glyph's side bearing, so it is allowed to protrude
 * this far past the heading it belongs to — the list gutter is one optical
 * step tighter than the text gutter, and the selection hangs into it. This is
 * the classic optical-alignment compensation, not a nudge to hide a layout
 * mistake: text and surface are aligned by eye, which is what "aligned" means
 * for a background behind glyphs. */
enum : int32_t { DS_OPTICAL_HANG = 4 };

/* A section heading rendered at the group's own left edge. It is deliberately
 * NOT pushed to the row text's gutter: the selected surface spans the list
 * gutter and hangs past the heading, so a heading pushed inward would invert
 * the compensation. */
static inline void ds_section_label(optics_ui *ui, const ds_palette *p, const char *text) {
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){
                                .padding = (optics_ui_insets){.left = (float)DS_OPTICAL_HANG},
                            });
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = text,
                            .size = (float)DS_TYPE_EYEBROW,
                            .weight = 650.0f,
                            .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text_muted}},
                        });
    optics_ui_close(ui);
}

/* Explicit vertical space inside a column. A uniform `gap` cannot express
 * grouping ("the heading belongs to the list under it, the wordmark stands
 * alone"), and the layout has no margins. */
static inline void ds_space(optics_ui *ui, float height) {
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.height = height}});
    optics_ui_close(ui);
}

/* The control surface a card hands to every widget it builds: one plane
 * above the card itself. Without it a borderless default button rests on
 * `color_bg` — the PAGE colour — and reads as a hole punched in the card.
 * One scope per card is the whole per-widget styling budget of this file. */
static inline optics_ui_style ds_control_surface(const ds_palette *p) {
    optics_ui_style st = OPTICS_UI_STYLE_INIT;
    st.fields = OPTICS_UI_STYLE_BG | OPTICS_UI_STYLE_BG_HOVER;
    st.bg = p->control_bg;
    st.bg_hover = p->hover_bg;
    return st;
}

static inline void ds_card_begin(optics_ui *ui, const ds_palette *p, const char *title,
                                 const char *caption) {
    optics_ui_style st = OPTICS_UI_STYLE_INIT;
    st.fields = OPTICS_UI_STYLE_BG | OPTICS_UI_STYLE_BORDER | OPTICS_UI_STYLE_BORDER_WIDTH |
                OPTICS_UI_STYLE_CORNER_RADIUS;
    st.bg = p->card_bg;
    st.border = p->card_border;
    st.border_width = 1.0f;
    st.corner_radius = 12.0f;

    /* cross = STRETCH: a card's content fills the card. Letting it sit at
     * START collapses grids, tables and trees to their intrinsic width and
     * leaves half the card empty. */
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .padding = optics_ui_insets_all(DS_SPACE_LG),
                                   .gap = DS_SPACE_MD,
                                   .cross = OPTICS_UI_STRETCH,
                                   .box = {.style = st},
                               });
    optics_ui_push_style(ui, ds_control_surface(p));
    if (title && title[0]) {
        optics_ui_column_begin(ui, &(optics_ui_layout_opts){.gap = DS_SPACE_XS});
        optics_ui_label(
            ui, &(optics_ui_label_opts){
                    .text = title,
                    .size = (float)DS_TYPE_CARD_TITLE,
                    .weight = 600.0f,
                    .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text_primary}},
                });
        if (caption && caption[0]) {
            optics_ui_label(
                ui, &(optics_ui_label_opts){
                        .text = caption,
                        .size = (float)DS_TYPE_BODY,
                        .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text_secondary}},
                    });
        }
        optics_ui_close(ui);
    }
}

static inline void ds_card_end(optics_ui *ui) {
    optics_ui_pop_style(ui);
    optics_ui_close(ui);
}

static inline void ds_badge(optics_ui *ui, const ds_palette *p, const char *text) {
    optics_ui_style st = OPTICS_UI_STYLE_INIT;
    st.fields = OPTICS_UI_STYLE_BG | OPTICS_UI_STYLE_BORDER | OPTICS_UI_STYLE_BORDER_WIDTH |
                OPTICS_UI_STYLE_CORNER_RADIUS;
    st.bg = p->accent_soft;
    st.border = p->accent_border;
    st.border_width = 1.0f;
    st.corner_radius = 10.0f;

    optics_ui_row_begin(ui, &(optics_ui_layout_opts){
                                .padding = optics_ui_insets_all(6),
                                .box = {.style = st},
                            });
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = text,
                            .size = (float)DS_TYPE_EYEBROW,
                            .weight = 600.0f,
                            .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->accent}},
                        });
    optics_ui_close(ui);
}

#endif /* OPTICS_SHOWCASE_DESIGN_H */
