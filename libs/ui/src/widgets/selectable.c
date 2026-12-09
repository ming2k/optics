/* selectable.c — selectable list/tree row item */

#include "../internal.h"

optics_ui_response optics_ui_selectable(optics_ui *ui, const optics_ui_selectable_opts *opts) {
    optics_ui_selectable_opts default_opts = {};
    if (!opts)
        opts = &default_opts;

    optics_ui__apply_box(ui, opts->box);
    const optics_ui_theme *t = &ui->theme;
    bool disabled = ui->next_disabled;
    for (optics_ui_node *parent = optics_ui__open_container(ui); parent; parent = parent->parent)
        disabled = disabled || parent->box_disabled;
    ui->next_disabled = false;
    ui->next_error = false;

    optics_ui_style eff = optics_ui__style_effective(ui);
    const char *label = opts->label ? opts->label : "";
    optics_ui_id id = optics_ui__gen_id(ui, opts->box.id, label, "selectable");
    /* The whole label keyed the id; only its visible prefix is drawn,
     * measured and announced (ADR-0026 "##key" suffix). */
    label = optics_ui__key_label(ui, label);
    optics_ui_node *n = optics_ui__store_touch(ui, id);
    if (!n)
        return (optics_ui_response){};

    optics_ui__link_child(ui, n);
    optics_ui__node_box(ui, n, &opts->box);
    n->is_container = false;

    float font_size = optics_ui__style_font_size(ui, &eff, t);
    /* A selectable is a LIST ROW, not a container: it insets by the theme's
     * gap on every side. Using the container padding token (12 by default)
     * made a row `font + 24` tall — 38px at the default font — so five items
     * of navigation became a column of slabs and the selected surface wrapped
     * the text in a cushion twice the size the text needed. The gap token is
     * the design system's "space between a surface and what it holds"; a row
     * is exactly that.
     * `optics_ui_style.padding` still tunes a CONTAINER's inset; a caller that
     * wants a denser or airier row sets the GAP atom on the row style. */
    float row_inset = (eff.fields & OPTICS_UI_STYLE_GAP) ? eff.gap : t->gap;
    optics_ui_text_metrics tm = optics_ui__text_measure(ui, label, font_size, 0.0f);

    optics_ui_response r = optics_ui__interact(ui, n, true, true, disabled);
    if (opts->selected)
        r.state |= OPTICS_UI_STATE_SELECTED;

    optics_ui_style_resolved rs = optics_ui__style_resolve(ui, &eff, t, r.state);
    float resolved_icon_size = opts->icon_size > 0.0f ? opts->icon_size : rs.icon_size;
    bool has_icon = optics_ui__icon_valid(ui, opts->icon);
    float icon_size = has_icon ? resolved_icon_size : 0.0f;
    float icon_gap = has_icon ? (rs.gap > 0.0f ? rs.gap : 8.0f) : 0.0f;
    float content_w = icon_size + icon_gap + tm.width;
    float w = (n->fixed_w > 0) ? n->fixed_w : content_w + 2.0f * row_inset;
    float h = (n->fixed_h > 0) ? n->fixed_h : font_size + 2.0f * row_inset;
    n->measured = (optics_gfx_point){w, h};

    uint32_t sem_flags = (r.focused ? OPTICS_UI_A11Y_FOCUSED : 0) |
                         (disabled ? OPTICS_UI_A11Y_DISABLED : 0) |
                         (opts->selected ? OPTICS_UI_A11Y_CHECKED : 0);
    optics_ui__node_semantics(ui, n, OPTICS_UI_ROLE_BUTTON, label, nullptr, sem_flags);

    if (!disabled) {
        n->hover_t = (optics_ui__tracks_hover(ui, OPTICS_UI_WIDGET_SELECTABLE, &rs) && r.hovered)
                         ? 1.0f
                         : 0.0f;
        /* The interaction seam already asked for the hand on every focusable
         * widget under the pointer; AUTO leaves that request in place. Only an
         * explicit policy touches the frame's hint — a row must not steal the
         * cursor from the container it sits in. */
        if (r.hovered && opts->cursor == OPTICS_UI_CURSOR_POLICY_ARROW)
            ui->cursor_hint = OPTICS_UI_CURSOR_DEFAULT;
        else if (r.hovered && opts->cursor == OPTICS_UI_CURSOR_POLICY_POINTER)
            ui->cursor_hint = OPTICS_UI_CURSOR_POINTER;
    }

    optics_ui__skin_emit(ui, n,
                         &(optics_ui_widget_record){
                             .kind = OPTICS_UI_WIDGET_SELECTABLE,
                             .state = r.state,
                             .bounds = {0, 0, w, h},
                             .last_bounds = n->prev_rect,
                             .style = rs,
                             .style_fields = eff.fields,
                             .hover_t = n->hover_t,
                             .active_t = n->active_t,
                             .content =
                                 {
                                     .label = label,
                                     .text = tm,
                                     .overflow = opts->overflow,
                                     .icon = opts->icon,
                                     .glyph_size = icon_size,
                                 },
                         });

    ui->last_response = r;
    return r;
}
