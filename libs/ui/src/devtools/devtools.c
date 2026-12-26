/* devtools.c — runtime in-process DevTools (ADR-0195).
 *
 * Dockable, resizable, theme-adaptive developer workstation built from
 * ordinary optics_ui primitives:
 *   - DOCK_RIGHT (default) and DOCK_BOTTOM reserve ui->root_inset so the
 *     application reflows without occlusion;
 *   - DOCK_OVERLAY floats over the right edge with an analytic drop shadow
 *     when exact application dimensions must be preserved;
 *   - Visual overlays (Selection box/paint, Layout bounds, Damage rects) are
 *     emitted outside the UI node tree (into the snapshot display list after
 *     optics_ui_end or via optics_ui_devtools_paint_overlay) for zero damage
 *     perturbation and ADR-0124 thread safety.
 *
 * Never binds or checks any toggle shortcut (host / app shell owns activation).
 */

#include "../internal.h"
#include "panels.h"
#include <optics/ui/patterns.h>
#include <stdio.h>

#include <string.h>

#define DT_DEFAULT_SIDE_WIDTH 420.0f
#define DT_DEFAULT_BOTTOM_HEIGHT 280.0f
#define DT_MIN_SIDE_WIDTH 280.0f
#define DT_MIN_BOTTOM_HEIGHT 180.0f
#define DT_RESIZE_HIT_PX 6.0f

static dt_palette dt_palette_for(const optics_ui_theme *th) {
    /* Infer dark vs light polarity from the host theme background luminance. */
    const uint32_t r = (th->color_bg >> 16) & 0xffu;
    const uint32_t g = (th->color_bg >> 8) & 0xffu;
    const uint32_t b = th->color_bg & 0xffu;
    const bool dark = (r * 299u + g * 587u + b * 114u) < 128000u;

    if (dark) {
        return (dt_palette){
            .surface = optics_gfx_color_rgba(0x13, 0x16, 0x1d, 0xff),
            .header = optics_gfx_color_rgba(0x19, 0x1d, 0x26, 0xff),
            .card = optics_gfx_color_rgba(0x1a, 0x1e, 0x28, 0xff),
            .well = optics_gfx_color_rgba(0x10, 0x13, 0x19, 0xff),
            .border = optics_gfx_color_rgba(0x2a, 0x30, 0x40, 0xff),
            .text = optics_gfx_color_rgba(0xe6, 0xea, 0xf2, 0xff),
            .text_dim = optics_gfx_color_rgba(0x9a, 0xa4, 0xb8, 0xff),
            .text_muted = optics_gfx_color_rgba(0x6c, 0x76, 0x8c, 0xff),
            .blue = optics_gfx_color_rgba(0x3b, 0x82, 0xf6, 0xff),
            .blue_soft = optics_gfx_color_rgba(0x3b, 0x82, 0xf6, 0x2a),
            .cyan = optics_gfx_color_rgba(0x38, 0xbd, 0xf8, 0xff),
            .amber = optics_gfx_color_rgba(0xf5, 0x9e, 0x0b, 0xff),
            .amber_soft = optics_gfx_color_rgba(0xf5, 0x9e, 0x0b, 0x22),
            .green = optics_gfx_color_rgba(0x10, 0xb9, 0x81, 0xff),
            .green_soft = optics_gfx_color_rgba(0x10, 0xb9, 0x81, 0x22),
            .red = optics_gfx_color_rgba(0xef, 0x44, 0x44, 0xff),
        };
    }
    return (dt_palette){
        .surface = optics_gfx_color_rgba(0xf6, 0xf7, 0xfa, 0xff),
        .header = optics_gfx_color_rgba(0xff, 0xff, 0xff, 0xff),
        .card = optics_gfx_color_rgba(0xff, 0xff, 0xff, 0xff),
        .well = optics_gfx_color_rgba(0xee, 0xf1, 0xf6, 0xff),
        .border = optics_gfx_color_rgba(0xd9, 0xdf, 0xea, 0xff),
        .text = optics_gfx_color_rgba(0x16, 0x1b, 0x26, 0xff),
        .text_dim = optics_gfx_color_rgba(0x4b, 0x55, 0x68, 0xff),
        .text_muted = optics_gfx_color_rgba(0x76, 0x81, 0x96, 0xff),
        .blue = optics_gfx_color_rgba(0x25, 0x63, 0xeb, 0xff),
        .blue_soft = optics_gfx_color_rgba(0x25, 0x63, 0xeb, 0x1c),
        .cyan = optics_gfx_color_rgba(0x02, 0x84, 0xc7, 0xff),
        .amber = optics_gfx_color_rgba(0xd9, 0x77, 0x06, 0xff),
        .amber_soft = optics_gfx_color_rgba(0xd9, 0x77, 0x06, 0x18),
        .green = optics_gfx_color_rgba(0x05, 0x96, 0x69, 0xff),
        .green_soft = optics_gfx_color_rgba(0x05, 0x96, 0x69, 0x1c),
        .red = optics_gfx_color_rgba(0xdc, 0x26, 0x26, 0xff),
    };
}

static const char *dock_label(optics_ui_devtools_dock dock) {
    switch (dock) {
    case OPTICS_UI_DEVTOOLS_DOCK_RIGHT:
        return "Right";
    case OPTICS_UI_DEVTOOLS_DOCK_BOTTOM:
        return "Bottom";
    case OPTICS_UI_DEVTOOLS_DOCK_OVERLAY:
        return "Float";
    case OPTICS_UI_DEVTOOLS_DOCK_COUNT:
        break;
    }
    return "Right";
}

/* ---- Micro UI building blocks ------------------------------------- */

void optics_ui__devtools_section_header(optics_ui *ui, const dt_palette *p, const char *title) {
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = title,
                            .size = 10.5f,
                            .weight = 700.0f,
                            .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text_muted}},
                        });
}

void optics_ui__devtools_card_begin(optics_ui *ui, const dt_palette *p, const char *id) {
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .box = {.id = id},
                                   .padding = optics_ui_insets_all(10.0f),
                                   .gap = 6.0f,
                                   .cross = OPTICS_UI_STRETCH,
                                   .bg = p->card,
                                   .border = p->border,
                                   .border_width = 1.0f,
                                   .corner_radii = dt_radii(6.0f),
                               });
}

void optics_ui__devtools_kv_row(optics_ui *ui, const dt_palette *p, const char *key,
                                const char *val) {
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 8.0f, .cross = OPTICS_UI_CENTER});
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = key,
                            .size = 11.5f,
                            .box = {.width = 76.0f,
                                    .style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text_muted}},
                        });
    optics_ui_label(
        ui, &(optics_ui_label_opts){
                .text = val,
                .size = 11.5f,
                .overflow = OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS,
                .box = {.flex = 1.0f, .style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text}},
            });
    optics_ui_close(ui);
}

static void record_frame_traces(optics_ui *ui, optics_ui_devtools_state *st,
                                const optics_ui_devtools_metrics *m) {
    if (m && m->cpu_frame_ms > 0.0f) {
        st->cpu_history[st->cpu_history_head] = m->cpu_frame_ms;
        st->cpu_history_head = (st->cpu_history_head + 1u) % OPTICS_UI_DEVTOOLS_HISTORY_LEN;
        if (st->cpu_history_count < OPTICS_UI_DEVTOOLS_HISTORY_LEN)
            st->cpu_history_count++;
    }
    for (uint32_t i = 0; i < ui->input.key_count; ++i) {
        const optics_ui_key_event *ev = &ui->input.keys[i];
        if (!ev->pressed)
            continue;
        st->key_trace[st->key_trace_head] = (optics_ui_devtools_key_trace){
            .key = ev->key,
            .mods = ui->input.mods,
            .generation = ui->generation,
            .repeat = ev->repeat,
        };
        st->key_trace_head = (st->key_trace_head + 1u) % OPTICS_UI_DEVTOOLS_KEY_TRACE_LEN;
        if (st->key_trace_count < OPTICS_UI_DEVTOOLS_KEY_TRACE_LEN)
            st->key_trace_count++;
    }
    if (m && m->damage) {
        uint32_t keep = m->damage_count < OPTICS_UI_DAMAGE_RECTS_CAPACITY
                            ? m->damage_count
                            : OPTICS_UI_DAMAGE_RECTS_CAPACITY;
        if (keep > 0)
            memcpy(st->last_damage, m->damage, (size_t)keep * sizeof(m->damage[0]));
        st->last_damage_count = keep;
    }
}

/* ---- Interactive edge resize & geometry --------------------------- */

static optics_gfx_rect compute_panel_rect(optics_ui *ui, optics_ui_devtools_state *st,
                                          float default_w) {
    const float vw = ui->input.display_size.x;
    const float vh = ui->input.display_size.y;
    const bool bottom = st->dock == OPTICS_UI_DEVTOOLS_DOCK_BOTTOM;

    float extent = st->dock_size;
    if (!(extent > 0.0f))
        extent = bottom ? DT_DEFAULT_BOTTOM_HEIGHT
                        : (default_w > 0.0f ? default_w : DT_DEFAULT_SIDE_WIDTH);

    const float min_ext = bottom ? DT_MIN_BOTTOM_HEIGHT : DT_MIN_SIDE_WIDTH;
    const float max_ext =
        bottom ? (vh > 0.0f ? vh * 0.70f : extent) : (vw > 0.0f ? vw * 0.70f : extent);
    if (extent < min_ext && min_ext <= max_ext)
        extent = min_ext;
    if (max_ext > 0.0f && extent > max_ext)
        extent = max_ext;

    /* Interactive drag on the inner border strip (left edge or top edge). */
    const float cx = ui->input.cursor.x;
    const float cy = ui->input.cursor.y;
    const bool on_edge =
        bottom ? (cy >= vh - extent - DT_RESIZE_HIT_PX && cy <= vh - extent + DT_RESIZE_HIT_PX)
               : (cx >= vw - extent - DT_RESIZE_HIT_PX && cx <= vw - extent + DT_RESIZE_HIT_PX);

    if (on_edge || st->resizing)
        optics_ui_set_cursor_hint(ui,
                                  bottom ? OPTICS_UI_CURSOR_RESIZE_NS : OPTICS_UI_CURSOR_RESIZE_EW);

    if (!st->picking && on_edge && ui->input.mouse_pressed[OPTICS_UI_MOUSE_LEFT]) {
        st->resizing = true;
        st->resize_start_cursor = bottom ? cy : cx;
        st->resize_start_size = extent;
    }
    if (st->resizing) {
        if (ui->input.mouse_down[OPTICS_UI_MOUSE_LEFT]) {
            const float delta = st->resize_start_cursor - (bottom ? cy : cx);
            extent = st->resize_start_size + delta;
            if (extent < min_ext)
                extent = min_ext;
            if (max_ext > 0.0f && extent > max_ext)
                extent = max_ext;
            st->dock_size = extent;
        } else {
            st->resizing = false;
        }
    }

    if (bottom) {
        const float y = vh > extent ? vh - extent : 0.0f;
        return (optics_gfx_rect){0.0f, y, vw, extent};
    }
    const float x = vw > extent ? vw - extent : 0.0f;
    return (optics_gfx_rect){x, 0.0f, extent, vh};
}

/* ---- Main DevTools widget entrypoint ------------------------------ */

OPTICS_UI_API bool optics_ui_devtools(optics_ui *ui, const optics_ui_devtools_opts *opts) {
    if (!ui || !opts || !opts->state)
        return false;

    optics_ui_devtools_state *st = opts->state;

    const optics_ui_devtools_metrics *metrics = opts->metrics;
    if (metrics && metrics->struct_size != 0 &&
        metrics->struct_size < (uint32_t)sizeof(optics_ui_devtools_metrics)) {
        metrics = nullptr;
    }

    if (!st->open) {
        ui->inspect_style = false;
        ui->devtools_overlay_state = nullptr;
        ui->root_inset = (optics_ui_insets){};
        st->resizing = false;
        return false;
    }

    record_frame_traces(ui, st, metrics);

    /* Internal inspector chrome must never leak feedback events into the
     * host application's audio/haptics sink (ADR-0213). */
    const bool prev_feedback_suppressed = ui->feedback_suppressed;
    ui->feedback_suppressed = true;

    optics_ui_push_id(ui, opts->id ? opts->id : "devtools");
    const optics_ui_id root_id = optics_ui__gen_widget_id(ui, "panel");
    st->root_id = root_id;

    /* optics_ui_begin took the press from the application (it never reached
     * the picked widget) and left its point here. */
    bool picked = false;
    if (st->picking && ui->devtools_pick_pending) {
        optics_ui_node *hit = optics_ui_node_at(ui, ui->devtools_pick_point);
        if (hit && !dt_is_inside(hit, root_id)) {
            st->selected = optics_ui_node_id(hit);
            st->picking = false;
            st->panel = OPTICS_UI_DEVTOOLS_ELEMENTS;
            picked = true;
        }
    }
    for (uint32_t i = 0; st->picking && i < ui->input.key_count; ++i) {
        if (ui->input.keys[i].pressed && ui->input.keys[i].key == OPTICS_UI_KEY_ESCAPE &&
            !ui->key_consumed[i]) {
            ui->key_consumed[i] = 1;
            st->picking = false; /* Esc cancels the picker */
        }
    }

    ui->inspect_style = st->selected != 0;
    ui->inspect_selected = st->selected;
    ui->devtools_overlay_state = st->overlays != OPTICS_UI_DEVTOOLS_OVERLAY_NONE ? st : nullptr;

    const optics_gfx_rect panel_rect = compute_panel_rect(ui, st, opts->width);

    /* Docked modes reserve application root viewport space (zero occlusion). */
    ui->root_inset = (optics_ui_insets){};
    if (st->dock == OPTICS_UI_DEVTOOLS_DOCK_RIGHT)
        ui->root_inset.right = panel_rect.w;
    else if (st->dock == OPTICS_UI_DEVTOOLS_DOCK_BOTTOM)
        ui->root_inset.bottom = panel_rect.h;

    const optics_ui_theme theme = optics_ui_get_theme(ui);
    const dt_palette p = dt_palette_for(&theme);

    const uint32_t border_edge =
        st->dock == OPTICS_UI_DEVTOOLS_DOCK_BOTTOM ? OPTICS_UI_EDGE_TOP : OPTICS_UI_EDGE_LEFT;
    const optics_ui_shadow shadow =
        st->dock == OPTICS_UI_DEVTOOLS_DOCK_OVERLAY
            ? (optics_ui_shadow){.offset_x = -4.0f, .blur = 18.0f, .color = 0x55000000u}
            : (optics_ui_shadow){};

    optics_ui_place_begin(
        ui, &(optics_ui_place_opts){
                .band = OPTICS_UI_BAND_NOTIFY,
                .mode = OPTICS_UI_PLACE_EXACT,
                .rect = panel_rect,
                .bounds = {0.0f, 0.0f, ui->input.display_size.x, ui->input.display_size.y},
                .interactive = true,
                .layout = {
                    .box = {.id = "panel", .width = panel_rect.w, .height = panel_rect.h},
                    .padding = optics_ui_insets_all(0.0f),
                    .gap = 0.0f,
                    .cross = OPTICS_UI_STRETCH,
                    .bg = p.surface,
                    .border = p.border,
                    .border_width = 1.0f,
                    .border_edges = border_edge,
                    .shadow = shadow,
                }});

    /* Top Workstation Header Bar. */
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .padding = optics_ui_insets_xy(10.0f, 8.0f),
                                   .gap = 6.0f,
                                   .cross = OPTICS_UI_STRETCH,
                                   .bg = p.header,
                                   .border = p.border,
                                   .border_width = 1.0f,
                                   .border_edges = OPTICS_UI_EDGE_BOTTOM,
                               });

    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 6.0f, .cross = OPTICS_UI_CENTER});
    if (optics_ui_button(
            ui,
            &(optics_ui_button_opts){
                .label = st->picking ? "Picking..." : "Pick",
                .variant = st->picking ? OPTICS_UI_BUTTON_PRIMARY : OPTICS_UI_BUTTON_SUBTLE,
            })
            .clicked) {
        st->picking = !st->picking;
    }

    optics_ui_label(
        ui, &(optics_ui_label_opts){
                .text = "DevTools",
                .size = 12.5f,
                .weight = 700.0f,
                .box = {.flex = 1.0f, .style = {.fields = OPTICS_UI_STYLE_FG, .fg = p.text}},
            });

    char dock_btn[32];
    snprintf(dock_btn, sizeof dock_btn, "Dock: %s##dt_dock", dock_label(st->dock));
    if (optics_ui_button(
            ui, &(optics_ui_button_opts){.label = dock_btn, .variant = OPTICS_UI_BUTTON_SUBTLE})
            .clicked) {
        st->dock = (optics_ui_devtools_dock)((st->dock + 1u) % OPTICS_UI_DEVTOOLS_DOCK_COUNT);
        st->dock_size = 0.0f; /* reset to dock's ergonomic default */
        st->split_size = 0.0f;
    }
    if (optics_ui_button(ui, &(optics_ui_button_opts){.label = "Close##dt_close",
                                                      .variant = OPTICS_UI_BUTTON_SUBTLE})
            .clicked) {
        st->open = false;
        st->picking = false;
    }
    optics_ui_close(ui);

    static const optics_ui_segmented_item TABS[OPTICS_UI_DEVTOOLS_PANEL_COUNT] = {
        {.label = "Elements"},
        {.label = "Render"},
        {.label = "Frame"},
        {.label = "Input"},
    };
    uint32_t tab_idx = (uint32_t)st->panel;
    if (optics_ui_segmented_control(ui, &(optics_ui_segmented_opts){
                                            .id = "dt_tabs",
                                            .items = TABS,
                                            .item_count = OPTICS_UI_DEVTOOLS_PANEL_COUNT,
                                            .selected_index = &tab_idx,
                                            .compact = true,
                                        })) {
        st->panel = (optics_ui_devtools_panel)tab_idx;
    }
    optics_ui_close(ui); /* header */

    /* Body area (padded, flex-fill). */
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .padding = optics_ui_insets_all(10.0f),
                                   .gap = 8.0f,
                                   .cross = OPTICS_UI_STRETCH,
                                   .box = {.flex = 1.0f},
                               });
    switch (st->panel) {
    case OPTICS_UI_DEVTOOLS_ELEMENTS:
        optics_ui__devtools_elements(ui, &p, st, panel_rect, picked);
        break;
    case OPTICS_UI_DEVTOOLS_RENDERING:
        optics_ui__devtools_rendering(ui, &p, st, metrics);
        break;
    case OPTICS_UI_DEVTOOLS_FRAME:
        optics_ui__devtools_frame(ui, &p, st, metrics);
        break;
    case OPTICS_UI_DEVTOOLS_INPUT_A11Y:
        optics_ui__devtools_input_a11y(ui, &p, st);
        break;
    case OPTICS_UI_DEVTOOLS_PANEL_COUNT:
        break;
    }
    optics_ui_close(ui); /* body */

    optics_ui_place_end(ui);
    optics_ui_pop_id(ui);
    ui->feedback_suppressed = prev_feedback_suppressed;

    /* Arm next frame's begin to take a picking press from the application. */
    ui->devtools_root_id = root_id;
    ui->devtools_pick_armed = st->picking;
    return true;
}
