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
    /* Asymmetric row inset matching button and textedit: horizontal inset uses
     * `padding` (12px default) so stacked search inputs, buttons, and sidebar
     * rows lock onto one vertical text rail, while vertical inset uses `gap`
     * (8px default) so list rows stay compact (~30px at default 14px font)
     * rather than inflating into tall container slabs. */
    float pad_x = optics_ui__style_padding(&eff, t);
    float pad_v = (eff.fields & OPTICS_UI_STYLE_GAP) ? eff.gap : t->gap;
    float text_weight = opts->selected ? optics_ui__font_weight_medium(t) : t->font_weight;
    optics_ui_text_metrics tm = optics_ui__text_measure(ui, label, font_size, text_weight);

    optics_ui_response r = optics_ui__interact(ui, n, true, true, disabled);
    if (opts->selected)
        r.state |= OPTICS_UI_STATE_SELECTED;

    optics_ui_style_resolved rs = optics_ui__style_resolve(ui, &eff, t, r.state);
    float resolved_icon_size = opts->icon_size > 0.0f ? opts->icon_size : rs.icon_size;
    bool has_icon = optics_ui__icon_valid(ui, opts->icon);
    float icon_size = has_icon ? resolved_icon_size : 0.0f;
    float icon_gap = has_icon ? (rs.gap > 0.0f ? rs.gap : 8.0f) : 0.0f;
    float content_w = icon_size + icon_gap + tm.width;
    float w = (n->fixed_w > 0) ? n->fixed_w : content_w + 2.0f * pad_x;
    float h = (n->fixed_h > 0) ? n->fixed_h : font_size + 2.0f * pad_v;
    n->measured = (optics_gfx_point){w, h};

    uint32_t sem_flags = (r.focused ? OPTICS_UI_A11Y_FOCUSED : 0) |
                         (disabled ? OPTICS_UI_A11Y_DISABLED : 0) |
                         (opts->selected ? OPTICS_UI_A11Y_CHECKED : 0);
    optics_ui__node_semantics(ui, n, OPTICS_UI_ROLE_BUTTON, label, nullptr, sem_flags);

    if (!disabled) {
        float dt = ui->input.dt_seconds;
        if (optics_ui__tracks_hover(ui, OPTICS_UI_WIDGET_SELECTABLE, &rs) || n->motion_observed) {
            n->hover_t = optics_ui__approach(ui, n->hover_t, r.hovered ? 1.0f : 0.0f, dt, 14.0f);
        } else {
            n->hover_t = 0.0f;
        }
        n->active_t =
            optics_ui__approach(ui, n->active_t, (ui->active_id == id) ? 1.0f : 0.0f, dt, 18.0f);
        /* The interaction seam already asked for the hand on every focusable
         * widget under the pointer; AUTO leaves that request in place. Only an
         * explicit policy touches the frame's hint — a row must not steal the
         * cursor from the container it sits in. */
        if (r.hovered && opts->cursor == OPTICS_UI_CURSOR_POLICY_ARROW)
            ui->cursor_hint = OPTICS_UI_CURSOR_DEFAULT;
        else if (r.hovered && opts->cursor == OPTICS_UI_CURSOR_POLICY_POINTER)
            ui->cursor_hint = OPTICS_UI_CURSOR_POINTER;
    }
    r.hover_t = n->hover_t;
    r.active_t = n->active_t;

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
                                     .text_weight = text_weight,
                                     .overflow = opts->overflow,
                                     .icon = opts->icon,
                                     .glyph_size = icon_size,
                                 },
                         });

    ui->last_response = r;
    return r;
}
