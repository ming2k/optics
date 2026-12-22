/* slider.c — scalar value dragging widget (horizontal or vertical) */

#include "../internal.h"
#include <math.h>
#include <stdio.h>

#define OPTICS_UI_SLIDER_DEFAULT_W 160.0f
#define OPTICS_UI_SLIDER_DEFAULT_H 160.0f

static float slider_span(float min, float max) {
    return max > min ? max - min : 1.0f;
}

static float slider_step(float min, float max, float step) {
    return step > 0.0f ? step : slider_span(min, max) / 20.0f;
}

static float slider_clamp(float value, float min, float max) {
    return value < min ? min : (value > max ? max : value);
}

static bool set_slider_value(float *value, float next, float min, float max) {
    if (!value)
        return false;
    next = slider_clamp(next, min, max);
    if (fabsf(next - *value) <= 0.000001f)
        return false;
    *value = next;
    return true;
}

static bool adjust_from_keys(optics_ui *ui, const optics_ui_response *r, float *value, float min,
                             float max, float step) {
    if (!r->focused || !value)
        return false;
    float next = *value;
    bool handled = false;
    for (uint32_t i = 0; i < ui->input.key_count; i++) {
        optics_ui_key_event key = ui->input.keys[i];
        if (!key.pressed)
            continue;
        if (key.key == OPTICS_UI_KEY_UP || key.key == OPTICS_UI_KEY_RIGHT) {
            next += step;
            handled = true;
        } else if (key.key == OPTICS_UI_KEY_DOWN || key.key == OPTICS_UI_KEY_LEFT) {
            next -= step;
            handled = true;
        } else if (key.key == OPTICS_UI_KEY_HOME) {
            next = min;
            handled = true;
        } else if (key.key == OPTICS_UI_KEY_END) {
            next = max;
            handled = true;
        }
    }
    return handled && set_slider_value(value, next, min, max);
}

static bool adjust_from_scroll(optics_ui *ui, bool hovered, float *value, float min, float max,
                               float step) {
    float delta = ui->input.scroll_y + ui->input.scroll_pixels_y / 40.0f;
    if (!hovered || !value || fabsf(delta) <= 0.0001f)
        return false;
    ui->input.scroll_y = 0.0f;
    ui->input.scroll_pixels_y = 0.0f;
    return set_slider_value(value, *value + delta * slider_step(min, max, step), min, max);
}

optics_ui_response optics_ui_slider(optics_ui *ui, const optics_ui_slider_opts *opts) {
    optics_ui_slider_opts default_opts = {};
    if (!opts)
        opts = &default_opts;

    optics_ui__apply_box(ui, opts->box);
    const optics_ui_theme *t = &ui->theme;
    bool disabled = ui->next_disabled;
    for (optics_ui_node *parent = optics_ui__open_container(ui); parent; parent = parent->parent)
        disabled = disabled || parent->box_disabled;
    bool error = ui->next_error;
    ui->next_disabled = false;
    ui->next_error = false;

    optics_ui_style eff = optics_ui__style_effective(ui);
    float padding = optics_ui__style_padding(&eff, t);
    const char *label = opts->label ? opts->label : "";
    optics_ui_id id = optics_ui__gen_id(ui, opts->box.id, label, "slider");
    /* The whole label keyed the id; only its visible prefix is drawn,
     * measured and announced (ADR-0026 "##key" suffix). */
    label = optics_ui__key_label(ui, label);
    optics_ui_node *n = optics_ui__store_touch(ui, id);
    if (!n)
        return (optics_ui_response){};

    optics_ui__link_child(ui, n);
    optics_ui__node_box(ui, n, &opts->box);
    n->is_container = false;

    bool is_vert = (opts->axis == OPTICS_UI_COLUMN);
    float font_size = optics_ui__style_font_size(ui, &eff, t);
    float w, h;
    if (is_vert) {
        w = (n->fixed_w > 0) ? n->fixed_w : (font_size + 2.0f * padding);
        h = (n->fixed_h > 0) ? n->fixed_h : OPTICS_UI_SLIDER_DEFAULT_H;
    } else {
        h = (n->fixed_h > 0) ? n->fixed_h : (font_size + 2.0f * padding);
        w = (n->fixed_w > 0) ? n->fixed_w : OPTICS_UI_SLIDER_DEFAULT_W;
    }
    n->measured = (optics_gfx_point){w, h};

    optics_ui_response r = optics_ui__interact(ui, n, true, true, disabled);

    float dt = ui->input.dt_seconds;
    optics_ui_style_resolved rs = optics_ui__style_resolve(ui, &eff, t, r.state);
    bool reveal_knob = !disabled && (r.hovered || r.focused || r.pressed);
    if (optics_ui__tracks_hover(ui, OPTICS_UI_WIDGET_SLIDER, &rs) || n->motion_observed) {
        n->hover_t = optics_ui__approach(ui, n->hover_t, reveal_knob ? 1.0f : 0.0f, dt, 12.0f);
    } else {
        n->hover_t = 0.0f;
    }
    if (!disabled) {
        n->active_t = optics_ui__approach(
            ui, n->active_t, (r.pressed || ui->active_id == id) ? 1.0f : 0.0f, dt, 18.0f);
    } else {
        n->active_t = 0.0f;
    }
    r.hover_t = n->hover_t;
    r.active_t = n->active_t;

    float min = opts->min;
    float max = opts->max > min ? opts->max : min + 1.0f;
    float step = slider_step(min, max, opts->step);
    float *value = opts->value;
    float cur = value ? slider_clamp(*value, min, max) : min;
    if (value)
        *value = cur;

    if (!disabled && value) {
        if (n->has_prev && (r.pressed || ui->active_id == id) &&
            ui->input.mouse_down[OPTICS_UI_MOUSE_LEFT]) {
            r.state |= OPTICS_UI_STATE_DRAGGED;
            optics_ui_set_cursor_hint(ui, OPTICS_UI_CURSOR_POINTER);
            float axis_pad = (eff.fields & OPTICS_UI_STYLE_PADDING) != 0 ? padding : 0.0f;
            float knob_extent = t->slider_knob_size;
            float knob_r = knob_extent * 0.5f;
            float ratio;
            if (is_vert) {
                float travel = fmaxf(n->prev_rect.h - 2.0f * axis_pad - knob_extent, 1.0f);
                float py = ui->input.cursor.y - (n->prev_rect.y + axis_pad + knob_r);
                ratio = 1.0f - (py / travel);
            } else {
                float travel = fmaxf(n->prev_rect.w - 2.0f * axis_pad - knob_extent, 1.0f);
                float px = ui->input.cursor.x - (n->prev_rect.x + axis_pad + knob_r);
                ratio = px / travel;
            }
            ratio = ratio < 0.0f ? 0.0f : (ratio > 1.0f ? 1.0f : ratio);
            float target = min + ratio * slider_span(min, max);
            if (opts->step > 0.0f)
                target = min + roundf((target - min) / opts->step) * opts->step;
            r.changed = set_slider_value(value, target, min, max) || r.changed;
        }

        r.changed = adjust_from_keys(ui, &r, value, min, max, step) || r.changed;
        if (opts->scroll_wheel)
            r.changed = adjust_from_scroll(ui, r.hovered, value, min, max, step) || r.changed;
    }

    cur = value ? *value : min;
    float span = slider_span(min, max);
    float ratio = span > 0.0f ? (cur - min) / span : 0.0f;

    char val_str[32];
    snprintf(val_str, sizeof(val_str), opts->format ? opts->format : "%.2f", (double)cur);
    uint32_t sem_flags =
        (r.focused ? OPTICS_UI_A11Y_FOCUSED : 0) | (disabled ? OPTICS_UI_A11Y_DISABLED : 0);
    optics_ui__node_semantics(ui, n, OPTICS_UI_ROLE_SLIDER, label, val_str, sem_flags);

    optics_ui__skin_emit(ui, n,
                         &(optics_ui_widget_record){
                             .kind = OPTICS_UI_WIDGET_SLIDER,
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
                                     .ratio = ratio,
                                     .vertical = is_vert,
                                     .error = error,
                                 },
                         });

    ui->last_response = r;
    return r;
}
