/* skin/textedit.c — default text-edit skin (ADR-0059).
 * Unifies single-line and multi-line text input rendering. */

#include "../internal.h"

void optics_ui__skin_textedit(optics_ui *ui, optics_ui_node *n,
                              const optics_ui_widget_record *rec) {
    const optics_ui_style_resolved *rs = &rec->style;
    const optics_ui_widget_content *c = &rec->content;
    bool disabled = (rec->state & OPTICS_UI_STATE_DISABLED) != 0;
    bool focused = (rec->state & OPTICS_UI_STATE_FOCUSED) != 0;
    bool hovered = (rec->state & OPTICS_UI_STATE_HOVERED) != 0;
    optics_gfx_corner_radii radii = optics_gfx_corner_radii_uniform(rs->corner_radius);

    /* The resting surface. An explicit BG atom is the caller's decision and is
     * honoured verbatim — including alpha 0, which says "this field paints no
     * surface because the app owns the chrome around it" (ADR-0196). Without
     * the atom, an unfocused field rests on `color_surface_sunken`; in
     * borderless mode (`border_width == 0 && focus_ring_width == 0`), focus
     * lifts the field cleanly to `color_surface_elevated` (Luminance-as-Elevation)
     * so the active input reads clearly without a focus ring. */
    const bool borderless_focus_lift = focused && !disabled && rs->border_width == 0.0f &&
                                       ui->theme.focus_ring_width == 0.0f &&
                                       (ui->theme.color_surface_elevated & 0xFF000000u) != 0;
    optics_gfx_color resting_bg = (rec->style_fields & OPTICS_UI_STYLE_BG) != 0
                                      ? rs->bg
                                      : (borderless_focus_lift ? ui->theme.color_surface_elevated
                                                               : ui->theme.color_surface_sunken);
    if ((resting_bg & 0xFF000000u) != 0) {
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                                                      .rel = {0, 0, 0, 0},
                                                      .color = resting_bg,
                                                      .corner_radii = radii});
    }

    /* Hover lifts the sunken well slightly without replacing it with an opaque
     * control surface; focus owns the chrome once the ring is up. */
    if (hovered && !focused && !disabled && (resting_bg & 0xFF000000u) != 0 &&
        (rs->bg_hover & 0xFF000000u) != 0) {
        optics_gfx_color hover_well = optics_ui__lerp_color(resting_bg, rs->bg_hover, 0.35f);
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                                                      .rel = {0, 0, 0, 0},
                                                      .color = hover_well,
                                                      .corner_radii = radii});
    }

    /* Leading adornment: quiet ink, the same token the placeholder uses. It is
     * drawn before the clip so a scrolled text run can never cover it. */
    if (c->icon != OPTICS_UI_ICON_NONE && c->glyph_size > 0.0f) {
        optics_ui_skin_icon(
            ui, &(optics_ui_skin_icon_opts){
                    .node = n,
                    .rel = {c->icon_origin.x, c->icon_origin.y, c->glyph_size, c->glyph_size},
                    .color = rs->disabled,
                    .icon = c->icon,
                });
    }

    /* Everything the field scrolls is clipped to its viewport (ADR-0185).
     * The clip is the recorded four-sided inset, spelled out as a rect: the
     * left edge is past the adornment, the right edge is the text padding, so
     * the visible viewport is exactly the region the widget's caret-following,
     * scrolling and hit-testing already assume (ADR-0196). A degenerate box
     * still gets a non-empty rect — the renderer intersects it with the frame
     * anyway, and `rel.w == 0` would mean "symmetric", which is the one reading
     * a four-sided inset must never collapse into. */
    const float clip_w = fmaxf(rec->bounds.w - c->edit_inset.left - c->edit_inset.right, 1.0f);
    const float clip_h = fmaxf(rec->bounds.h - c->edit_inset.top - c->edit_inset.bottom, 1.0f);
    optics_ui_skin_clip_push(ui, &(optics_ui_skin_clip_push_opts){
                                     .node = n,
                                     .rel = {c->edit_inset.left, c->edit_inset.top, clip_w, clip_h},
                                 });

    /* Selection highlight (behind text) */
    for (int i = 0; i < c->sel_rect_count; i++) {
        optics_ui__drawlist_push(
            ui, n,
            (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                                 .rel = c->sel_rects[i],
                                 .color = optics_ui__color_alpha(rs->accent, 0x55),
                                 .corner_radii = optics_gfx_corner_radii_uniform(1.0f)});
    }

    /* Text rendering */
    optics_gfx_color text_color = c->show_placeholder ? rs->disabled : rs->fg;
    if (c->multiline) {
        for (int i = 0; i < c->line_count; i++) {
            optics_ui__drawlist_push(
                ui, n,
                (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_TEXT,
                                     .rel = {c->lines[i].x, c->lines[i].y, 0, 0},
                                     .color = text_color,
                                     .text = c->lines[i].text,
                                     .text_size = rs->font_size});
        }
    } else if (c->edit_text) {
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_TEXT,
                                                      .rel = {c->edit_text_x, c->edit_text_y, 0, 0},
                                                      .color = text_color,
                                                      .text = c->edit_text,
                                                      .text_size = rs->font_size});
    }

    /* Underline beneath the IME preedit region */
    if (c->has_preedit) {
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                                                      .rel = c->preedit_underline,
                                                      .color = rs->accent});
    }

    /* Active clause of the composition, emphasised over the underline */
    if (c->preedit_clause.w > 0) {
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                                                      .rel = c->preedit_clause,
                                                      .color = rs->accent});
    }

    /* Caret. `show_caret` says a caret exists and is focused; the blink is a
     * *phase* the context owns (ADR-0151), so the skin paints only while the
     * phase is on. The widget cannot decide this itself: ui advances the
     * clock once per frame in `optics_ui_begin`, and a widget that re-derived a
     * phase from its own timer would disagree with the damage walk. */
    if (c->show_caret && ui->caret_visible) {
        optics_ui__drawlist_push(
            ui, n,
            (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                                 .rel = c->caret,
                                 .color = rs->fg,
                                 .corner_radii = optics_gfx_corner_radii_uniform(0.0f)});
    }

    optics_ui_skin_clip_pop(ui, n);

    /* Border: disabled / error / focused chain.
     * In minimalist mode (border_width == 0, focus_ring_width == 0), focused
     * fields rely on the blinking caret without drawing a focus ring; callers
     * opt into focus rings via `theme.focus_ring_width > 0`. */
    optics_gfx_color border_color = rs->border;
    if (disabled)
        border_color = rs->disabled;
    else if (c->error)
        border_color = ui->theme.color_error;
    else if (focused && (rs->border_width > 0.0f || ui->theme.focus_ring_width > 0.0f))
        border_color = rs->accent;

    if (rs->border_width > 0.0f && (border_color & 0xFF000000u) != 0) {
        float w = (focused && ui->theme.focus_ring_width > rs->border_width)
                      ? ui->theme.focus_ring_width
                      : rs->border_width;
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_BORDER,
                                                      .rel = {0, 0, 0, 0},
                                                      .color = border_color,
                                                      .width = w,
                                                      .corner_radii = radii});
    } else if (c->error) {
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_BORDER,
                                                      .rel = {0, 0, 0, 0},
                                                      .color = ui->theme.color_error,
                                                      .width = 1.0f,
                                                      .corner_radii = radii});
    } else if (focused && ui->theme.focus_ring_width > 0.0f) {
        optics_gfx_color ring_col = optics_ui__color_alpha(rs->accent, 0xB8);
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_BORDER,
                                                      .rel = {0, 0, 0, 0},
                                                      .color = ring_col,
                                                      .width = ui->theme.focus_ring_width,
                                                      .corner_radii = radii});
    }
}
