/* checkbox.c — boolean toggle widget (checkbox, switch, radio) */

#include "../input/input.h"
#include "../internal.h"
#include "../skin/skin.h"
#include "../style/style.h"
#include "../text/seam.h"
#include <math.h>

optics_ui_response optics_ui_checkbox(optics_ui *ui, const optics_ui_checkbox_opts *opts) {
    optics_ui_checkbox_opts default_opts = {};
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
    optics_ui_id id = optics_ui__gen_id(ui, opts->box.id, label, "checkbox");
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
    float padding = optics_ui__style_padding(&eff, t);
    optics_ui_text_metrics tm = {};
    if (label[0])
        tm = optics_ui__text_measure(ui, label, font_size, 0.0f);

    float box_w = roundf(font_size + 2.0f);
    float box_h = roundf(font_size + 2.0f);
    if (opts->appearance == OPTICS_UI_CHECKBOX_SWITCH) {
        box_w = 38.0f;
        box_h = 22.0f;
    }

    /* Unboxed inline controls (checkbox, radio, switch) align flush with the
     * container's leading edge by default so forms share one vertical rail
     * with labels, inputs, buttons, sliders, and progress bars. An explicit
     * OPTICS_UI_STYLE_PADDING override is honoured verbatim. */
    float pad_x = (eff.fields & OPTICS_UI_STYLE_PADDING) != 0 ? padding : 0.0f;
    float line_h = tm.height > box_h ? tm.height : box_h;
    float pad_v = roundf(padding * 0.5f);
    float h = (n->fixed_h > 0) ? n->fixed_h : (line_h + 2.0f * pad_v);
    float w = (n->fixed_w > 0) ? n->fixed_w
                               : (2.0f * pad_x + box_w + (tm.width > 0 ? 8.0f + tm.width : 0.0f));
    n->measured = (optics_gfx_point){w, h};

    optics_ui_response r = optics_ui__interact(ui, n, true, true, disabled);
    bool *value = opts->value;
    if (r.clicked && value) {
        if (opts->appearance == OPTICS_UI_CHECKBOX_RADIO) {
            if (!*value) {
                *value = true;
                r.changed = true;
            }
        } else {
            *value = !*value;
            r.changed = true;
        }
        if (r.changed) {
            optics_ui__feedback_replace(ui, n->id, OPTICS_UI_FEEDBACK_CLICK,
                                        *value ? OPTICS_UI_FEEDBACK_TOGGLE_ON
                                               : OPTICS_UI_FEEDBACK_TOGGLE_OFF);
        }
    }

    bool on = value && *value;
    if (on) {
        r.state |= OPTICS_UI_STATE_ACTIVE;
        if (opts->appearance == OPTICS_UI_CHECKBOX_RADIO)
            r.state |= OPTICS_UI_STATE_SELECTED;
    }

    uint32_t sem_flags = (on ? OPTICS_UI_A11Y_CHECKED : 0) |
                         (r.focused ? OPTICS_UI_A11Y_FOCUSED : 0) |
                         (disabled ? OPTICS_UI_A11Y_DISABLED : 0);
    optics_ui_role role = (opts->appearance == OPTICS_UI_CHECKBOX_RADIO) ? OPTICS_UI_ROLE_RADIO
                                                                         : OPTICS_UI_ROLE_CHECKBOX;
    optics_ui__node_semantics(ui, n, role, label, nullptr, sem_flags);

    optics_ui_style_resolved rs = optics_ui__style_resolve(ui, &eff, t, r.state);

    float dt = ui->input.dt_seconds;
    if (n->phase == OPTICS_UI_NODE_ENTERING) {
        /* First frame: snap toggle/checkbox active_t to its initial checked
         * state so opening a settings panel never slides already-on switches. */
        n->active_t = on ? 1.0f : 0.0f;
    } else if (!disabled) {
        if (optics_ui__tracks_hover(ui, OPTICS_UI_WIDGET_CHECKBOX, &rs) || n->motion_observed) {
            n->hover_t = optics_ui__approach(ui, n->hover_t, r.hovered ? 1.0f : 0.0f, dt, 12.0f);
        } else {
            n->hover_t = 0.0f;
        }
        n->active_t = optics_ui__approach(ui, n->active_t,
                                          (ui->active_id == id || on) ? 1.0f : 0.0f, dt, 18.0f);
    }
    r.hover_t = n->hover_t;
    r.active_t = n->active_t;

    optics_ui__skin_emit(ui, n,
                         &(optics_ui_widget_record){
                             .kind = OPTICS_UI_WIDGET_CHECKBOX,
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
                                     .appearance = opts->appearance,
                                 },
                         });

    ui->last_response = r;
    return r;
}
