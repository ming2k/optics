#include "../internal.h"
#include "panels.h"

/* ---- Zero-damage visual overlay emitter --------------------------- */

typedef struct overlay_sink {
    optics_gfx_encoder *enc;
    optics_gfx_canvas *canvas;
} overlay_sink;

static void sink_draw_rect(overlay_sink sink, optics_gfx_rect r, optics_gfx_color fill,
                           optics_gfx_color stroke, float stroke_w) {
    if (r.w <= 0.0f || r.h <= 0.0f)
        return;
    if ((fill & 0xff000000u) != 0) {
        optics_gfx_geometry g = optics_gfx_geom_rect(r);
        optics_gfx_brush b = optics_gfx_brush_solid(fill);
        if (sink.enc)
            optics_gfx_encoder_draw_geometry(
                sink.enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &g, .brush = &b});
        else if (sink.canvas)
            optics_gfx_canvas_draw_geometry(
                sink.canvas, &(optics_gfx_canvas_draw_geometry_opts){.geom = &g, .brush = &b});
    }
    if (stroke_w > 0.0f && (stroke & 0xff000000u) != 0) {
        optics_gfx_geometry g = optics_gfx_geom_rect(r);
        g.stroke.width = stroke_w;
        optics_gfx_brush b = optics_gfx_brush_solid(stroke);
        if (sink.enc)
            optics_gfx_encoder_draw_geometry(
                sink.enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &g, .brush = &b});
        else if (sink.canvas)
            optics_gfx_canvas_draw_geometry(
                sink.canvas, &(optics_gfx_canvas_draw_geometry_opts){.geom = &g, .brush = &b});
    }
}

static void emit_overlays_to_sink(const optics_ui *ui, const optics_ui_devtools_state *st,
                                  overlay_sink sink) {
    if (!ui || !st || !st->open || st->overlays == OPTICS_UI_DEVTOOLS_OVERLAY_NONE)
        return;

    if ((st->overlays & OPTICS_UI_DEVTOOLS_OVERLAY_LAYOUT_BOUNDS) != 0 && ui->root) {
        optics_ui_node *stack[OPTICS_UI_DEVTOOLS_MAX_ROWS * 2];
        uint32_t top = 0;
        stack[top++] = ui->root;
        uint32_t visited = 0;
        const optics_gfx_color wire = optics_gfx_color_rgba(0x38, 0xbd, 0xf8, 0x70);
        while (top > 0 && visited < 256u) {
            optics_ui_node *n = stack[--top];
            if (dt_is_inside(n, st->root_id))
                continue;
            visited++;
            sink_draw_rect(sink, optics_ui_node_bounds(n), 0, wire, 1.0f);
            for (optics_ui_node *c = optics_ui_node_first_child(n); c;
                 c = optics_ui_node_next_sibling(c)) {
                if (top < (uint32_t)(sizeof(stack) / sizeof(stack[0])))
                    stack[top++] = c;
            }
        }
    }

    if ((st->overlays & OPTICS_UI_DEVTOOLS_OVERLAY_DAMAGE) != 0) {
        const optics_gfx_color fill = optics_gfx_color_rgba(0xef, 0x44, 0x44, 0x24);
        const optics_gfx_color stroke = optics_gfx_color_rgba(0xef, 0x44, 0x44, 0xcc);
        for (uint32_t i = 0; i < st->last_damage_count; ++i)
            sink_draw_rect(sink, st->last_damage[i], fill, stroke, 1.5f);
    }

    if ((st->overlays & OPTICS_UI_DEVTOOLS_OVERLAY_SELECTION) != 0 && st->selected) {
        optics_ui_node *sel = optics_ui_find((optics_ui *)ui, st->selected);
        if (sel && !dt_is_inside(sel, st->root_id)) {
            const optics_gfx_rect box = optics_ui_node_bounds(sel);
            const optics_gfx_rect paint = optics_ui_node_paint_rect(sel);
            sink_draw_rect(sink, box, optics_gfx_color_rgba(0x3b, 0x82, 0xf6, 0x28),
                           optics_gfx_color_rgba(0x3b, 0x82, 0xf6, 0xf0), 1.5f);
            if (paint.w > 0.0f && paint.h > 0.0f) {
                sink_draw_rect(sink, paint, 0, optics_gfx_color_rgba(0xf5, 0x9e, 0x0b, 0xe0), 1.0f);
            }
        }
    }
}

void optics_ui__devtools_encode_overlay(const optics_ui *ui, const optics_ui_devtools_state *st,
                                        optics_gfx_encoder *enc) {
    emit_overlays_to_sink(ui, st, (overlay_sink){.enc = enc});
}

OPTICS_UI_API void optics_ui_devtools_paint_overlay(const optics_ui *ui,
                                                    const optics_ui_devtools_state *state,
                                                    optics_gfx_canvas *canvas) {
    if (!ui || !state || !canvas)
        return;
    emit_overlays_to_sink(ui, state, (overlay_sink){.canvas = canvas});
}
