/* skin/slider.c — default slider skin, horizontal and vertical
 * (ADR-0059). Neutral default per ADR-0061: quiet track, fill to the exact
 * value, knob always visible at full size — the knob is the slider's
 * interaction affordance and is never hidden in service of a "visually
 * quiet" look (the pre-0061 fade+scale reveal was flavor). Hover/drag
 * feedback is colour-only, matching every other widget. The slider tokens
 * (track/knob geometry and colours, error colour) have no optics_ui_style slot
 * yet, so the skin reads them from the theme; the common tokens come from
 * the resolved style. Track geometry uses last frame's arranged rect (the
 * documented one-frame latency, ADR-0029). */

#include "../internal.h"
#include "../render/drawlist.h"
#include "../store/node.h"
#include "../style/style.h"
#include "skin.h"

void optics_ui__skin_slider(optics_ui *ui, optics_ui_node *n, const optics_ui_widget_record *rec) {
    const optics_ui_style_resolved *rs = &rec->style;
    const optics_ui_theme *t = &ui->theme; /* slider tokens (no style slots yet) */
    bool disabled = (rec->state & OPTICS_UI_STATE_DISABLED) != 0;
    bool error = rec->content.error;
    float frac = rec->content.ratio;
    float w = rec->bounds.w;
    float h = rec->bounds.h;

    /* track geometry from last frame's extent (one-frame latency, ADR-0029) */
    optics_gfx_rect rect = n->has_prev ? n->prev_rect : (optics_gfx_rect){0, 0, w, h};
    float track_thickness = t->slider_track_thickness;
    float knob_extent = t->slider_knob_size;
    float track_radius = track_thickness * 0.5f;

    /* Disabled sliders dim each layer proportionally rather than collapsing
     * track, fill, and knob to the same flat colour so the value stays readable. */
    optics_gfx_color track_color =
        disabled ? optics_ui__lerp_color(t->color_slider_track, t->color_bg, 0.45f)
                 : (error ? t->color_error : t->color_slider_track);
    optics_gfx_color fill_color = disabled ? optics_ui__lerp_color(rs->disabled, t->color_bg, 0.25f)
                                           : (error ? t->color_error : t->color_slider_fill);
    optics_gfx_color knob_target =
        disabled ? rs->disabled : (error ? t->color_error : t->color_slider_knob);

    /* Knob affordance is always present (ADR-0061); hover and drag only
     * shift its colour toward the accent — no scale, no alpha reveal.
     * optics_ui__approach on hover_t/active_t marks animation pending, so
     * input-driven hosts keep rendering until the colour settles. */
    float hover_emph = (rs->bg_hover & 0xFF000000u) != 0 ? rec->hover_t * 0.35f : 0.0f;
    float emphasis = fmaxf(hover_emph, rec->active_t * 0.6f);
    optics_gfx_color knob_color =
        disabled || error ? knob_target : optics_ui__lerp_color(knob_target, rs->accent, emphasis);

    /* Unboxed track control: spans full box extent (flush at x = 0 / y = 0) so
     * its leading and trailing edges align with labels, inputs, buttons, and
     * progress bars. An explicit OPTICS_UI_STYLE_PADDING override is honoured. */
    float pad = (rec->style_fields & OPTICS_UI_STYLE_PADDING) != 0 ? rs->padding : 0.0f;
    float knob_r = knob_extent * 0.5f;

    if (!rec->content.vertical) {
        float track_w = fmaxf(rect.w - 2.0f * pad, 1.0f);
        float travel = fmaxf(track_w - knob_extent, 0.0f);
        float knob_x = pad + frac * travel;

        /* Track: full arranged width (zero-latency via rel.w == 0) and
         * vertically centred inside the solved box. */
        optics_ui__drawlist_push(
            ui, n,
            (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                                 .rel = {pad, 0.0f, 0.0f, track_thickness},
                                 .center_y = true,
                                 .color = track_color,
                                 .corner_radii = optics_gfx_corner_radii_uniform(track_radius)});

        /* Fill: flush with the track's leading edge, ending at the knob centre
         * (or the trailing edge at 100%). Omitted at 0% so no sliver peeks out
         * beneath the knob. */
        float fill_w = frac <= 0.0001f
                           ? 0.0f
                           : (frac >= 0.9999f ? track_w : fminf(knob_r + frac * travel, track_w));
        if (fill_w > 0.001f)
            optics_ui__drawlist_push(
                ui, n,
                (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                                     .rel = {pad, 0.0f, fill_w, track_thickness},
                                     .center_y = true,
                                     .color = fill_color,
                                     .corner_radii =
                                         optics_gfx_corner_radii_uniform(track_radius)});

        if (knob_extent > 0.001f)
            optics_ui__drawlist_push(
                ui, n,
                (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                                     .rel = {knob_x, 0.0f, knob_extent, knob_extent},
                                     .center_y = true,
                                     .color = knob_color,
                                     .corner_radii = optics_gfx_corner_radii_uniform(knob_r)});
        return;
    }

    float track_h = fmaxf(rect.h - 2.0f * pad, 1.0f);
    float travel = fmaxf(track_h - knob_extent, 0.0f);
    float knob_y = pad + (1.0f - frac) * travel;

    optics_ui__drawlist_push(
        ui, n,
        (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                             .rel = {0.0f, pad, track_thickness, 0.0f},
                             .center_x = true,
                             .color = track_color,
                             .corner_radii = optics_gfx_corner_radii_uniform(track_radius)});

    float fill_h = frac <= 0.0001f
                       ? 0.0f
                       : (frac >= 0.9999f ? track_h : fminf(knob_r + frac * travel, track_h));
    if (fill_h > 0.001f)
        optics_ui__drawlist_push(
            ui, n,
            (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                                 .rel = {0.0f, pad + track_h - fill_h, track_thickness, fill_h},
                                 .center_x = true,
                                 .color = fill_color,
                                 .corner_radii = optics_gfx_corner_radii_uniform(track_radius)});

    if (knob_extent > 0.001f)
        optics_ui__drawlist_push(
            ui, n,
            (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                                 .rel = {0.0f, knob_y, knob_extent, knob_extent},
                                 .center_x = true,
                                 .color = knob_color,
                                 .corner_radii = optics_gfx_corner_radii_uniform(knob_r)});
}
