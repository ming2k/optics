/* input.c — interaction resolved against last frame's geometry (ADR-0029). */

#include "../internal.h"

/* Append a focusable id to this frame's tab order (arena-backed).
 * tab_cap survives the per-frame reset (see optics_ui_begin), so the first
 * push of a frame sizes the allocation at last frame's high-water in one
 * step instead of re-walking the doubling chain. */
static void tab_push(optics_ui *ui, optics_ui_id id) {
    if (!ui->tab_order || ui->tab_count == ui->tab_cap) {
        uint32_t nc = ui->tab_cap ? ui->tab_cap : 16;
        if (ui->tab_order && ui->tab_count == nc)
            nc = nc * 2;
        optics_ui_id *na = optics_gfx_arena_alloc(&ui->arena, nc * sizeof *na);
        if (!na) {
            optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ARENA);
            return;
        }
        if (ui->tab_order)
            memcpy(na, ui->tab_order, ui->tab_count * sizeof *na);
        ui->tab_order = na;
        ui->tab_cap = nc;
    }
    ui->tab_order[ui->tab_count++] = id;
}

bool optics_ui__point_clipped_by_scroll(const optics_ui_node *n, optics_gfx_point p) {
    return optics_ui__snapshot_point_clipped(n, p);
}

/* Compute hover/press/click/focus for a widget using its prev_rect
 * (last frame's final_rect). New widgets (no prev_rect) report nothing
 * this frame — the documented one-frame latency. Also produces the
 * interaction-owned OPTICS_UI_STATE_* bits (ADR-0058); the widget ORs in the
 * bits only it knows (SELECTED/ACTIVE/DRAGGED) before publishing the
 * response. */
optics_ui_response optics_ui__interact(optics_ui *ui, optics_ui_node *n, bool focusable,
                                       bool tab_stop, bool disabled) {
    optics_ui_response r = {};
    r.id = n->id;
    r.rect = n->prev_rect;

    if (disabled) {
        n->prev_hovered = false;
        r.state = OPTICS_UI_STATE_DISABLED;
        if (ui->input.mouse_pressed[OPTICS_UI_MOUSE_LEFT] && n->has_prev &&
            optics_ui__point_in(ui->input.cursor, n->prev_rect) &&
            !optics_ui__point_clipped_by_scroll(n, ui->input.cursor) &&
            !optics_ui__widget_occluded(ui, n)) {
            optics_ui__feedback_push(ui, OPTICS_UI_FEEDBACK_REJECTED, n->id, OPTICS_UI_ROLE_NONE, 0,
                                     0.0f);
        }
        return r;
    }

    /* A roving item in a composite widget is focusable but is not a Tab stop:
     * the composite owns one stop and moves focus between its items itself. */
    if (focusable && tab_stop)
        tab_push(ui, n->id);

    /* Assistive-technology activation (ADR-0062): the host's AT bridge
     * asked for this node by id. Fires through the same response path as
     * pointer/keyboard activation, single-shot, regardless of pointer
     * position or occlusion (AT users navigate the semantic tree, not
     * pixels). Focus moves as with a pointer press; the modality is not
     * keyboard traversal, so no focus ring (same as optics_ui_set_focus). The
     * disabled early-return above already blocked disabled nodes. */
    if (ui->a11y_activate_id == n->id) {
        ui->a11y_activate_id = 0; /* consumed: one request fires once */
        if (focusable) {
            r.clicked = true;
            ui->focused_id = n->id;
            ui->click_hit_focusable = true;
            ui->focus_visible = false;
        }
    }

    if (focusable)
        optics_ui__node_set_cursor(n, OPTICS_UI_CURSOR_POINTER);

    bool inside = n->has_prev && optics_ui__point_in(ui->input.cursor, n->prev_rect) &&
                  !optics_ui__point_clipped_by_scroll(n, ui->input.cursor);
    /* Occlusion: a node in a strictly higher band (last-frame geometry)
     * swallows hover/press for any widget beneath it (ADR-0060). */
    if (inside && optics_ui__widget_occluded(ui, n))
        inside = false;
    if (inside) {
        r.hovered = true;
        r.state |= OPTICS_UI_STATE_HOVERED;
    }
    if (r.hovered && !n->prev_hovered) {
        optics_ui__feedback_push(ui, OPTICS_UI_FEEDBACK_HOVER_ENTER, n->id, OPTICS_UI_ROLE_NONE, 0,
                                 0.0f);
    }
    n->prev_hovered = r.hovered;

    const int L = OPTICS_UI_MOUSE_LEFT;
    if (ui->active_id == n->id) {
        r.pressed = ui->input.mouse_down[L];
        if (ui->input.mouse_released[L]) {
            if (inside)
                r.clicked = true;
            ui->active_id = 0;
        }
    } else if (inside && ui->input.mouse_pressed[L]) {
        ui->active_id = n->id;
        optics_ui__feedback_push(ui, OPTICS_UI_FEEDBACK_PRESS, n->id, OPTICS_UI_ROLE_NONE, 0, 0.0f);
        if (focusable) {
            ui->focused_id = n->id;
            ui->click_hit_focusable = true;
            /* Pointer focus is not keyboard navigation (ADR-0058). */
            ui->focus_visible = false;
        }
        r.pressed = true;
        /* A fast tap or frame-paced input batch can deliver both press and
         * release within the same frame; complete the click instead of
         * dropping it and leaving active_id latched. */
        if (ui->input.mouse_released[L]) {
            r.clicked = true;
            r.pressed = false;
            ui->active_id = 0;
        }
    }
    if (r.pressed)
        r.state |= OPTICS_UI_STATE_PRESSED;

    /* Right / middle button: simple click, no drag capture (v0.1).
     * The application reads these from optics_ui_get_response() for context
     * menus and auxiliary actions. */
    const int R = OPTICS_UI_MOUSE_RIGHT;
    if (inside && ui->input.mouse_released[R]) {
        r.right_clicked = true;
        optics_ui__feedback_push(ui, OPTICS_UI_FEEDBACK_SECONDARY_CLICK, n->id, OPTICS_UI_ROLE_NONE,
                                 0, 0.0f);
    }

    const int M = OPTICS_UI_MOUSE_MIDDLE;
    if (inside && ui->input.mouse_released[M])
        r.middle_clicked = true;

    r.focused = focusable && ui->focused_id == n->id;
    if (r.focused) {
        r.state |= OPTICS_UI_STATE_FOCUSED;
        /* The ring shows for keyboard-traversed focus only (ADR-0058). */
        if (ui->focus_visible)
            r.state |= OPTICS_UI_STATE_FOCUS_VISIBLE;

        /* Central keyboard activation (ADR-0029): focused + Return/Space
         * clicks. This is the ONLY site — per-widget key loops would
         * double-fire. The key is marked consumed so no later central
         * consumer re-reads it this frame. */
        if (!disabled) {
            for (uint32_t i = 0; i < ui->input.key_count; i++) {
                const optics_ui_key_event *k = &ui->input.keys[i];
                if (!k->pressed || ui->key_consumed[i])
                    continue;
                if (k->key == OPTICS_UI_KEY_RETURN || k->key == ' ') {
                    r.clicked = true;
                    ui->key_consumed[i] = 1;
                }
            }
        }
    }
    if (r.clicked) {
        optics_ui__feedback_push(ui, OPTICS_UI_FEEDBACK_CLICK, n->id, OPTICS_UI_ROLE_NONE, 0, 0.0f);
    }
    return r;
}

void optics_ui_consume_key(optics_ui *ui, int32_t key) {
    if (!ui)
        return;
    for (uint32_t i = 0; i < ui->input.key_count; i++) {
        if (ui->input.keys[i].key == key) {
            ui->key_consumed[i] = 1;
        }
    }
}

/* ================================================================== */
/*  Post-layout cursor resolution                                     */
/* ================================================================== */

typedef struct cursor_hit {
    bool valid;
    optics_ui_band band;
    uint32_t band_order;
    bool split_handle;
    optics_ui_cursor_hint cursor;
} cursor_hit;

static unsigned cursor_band_rank(optics_ui_band band) {
    return band == OPTICS_UI_BAND_BACKDROP ? 0 : band == OPTICS_UI_BAND_BASE ? 1 : (unsigned)band;
}

static bool cursor_hit_replaces(const cursor_hit *cand, const cursor_hit *best) {
    if (!best->valid)
        return true;
    const unsigned cr = cursor_band_rank(cand->band);
    const unsigned br = cursor_band_rank(best->band);
    if (cr != br)
        return cr > br;
    if (cand->band_order != best->band_order)
        return cand->band_order > best->band_order;
    if (cand->split_handle != best->split_handle)
        return cand->split_handle;
    return true;
}

static void cursor_walk(const optics_ui *ui, const optics_ui_node *n, optics_gfx_point p,
                        optics_gfx_rect clip, optics_ui_band band, uint32_t order,
                        bool hit_transparent, bool disabled, optics_ui_cursor_hint inherited_cursor,
                        cursor_hit *best) {
    if (!n)
        return;

    if (n->place == OPTICS_UI_PLACE_ABS) {
        clip = n->has_place_bounds ? n->place_bounds : (optics_gfx_rect){-1e6f, -1e6f, 2e6f, 2e6f};
        band = n->band;
        hit_transparent = band == OPTICS_UI_BAND_BACKDROP && !n->interactive;
        inherited_cursor = OPTICS_UI_CURSOR_DEFAULT;
        for (order = 0; order < ui->band_counts[band]; order++)
            if (ui->bands[band][order] == n)
                break;
    }

    if (n->has_frame_clip)
        clip = optics_ui__rect_intersect(clip, n->frame_clip);

    disabled = disabled || n->box_disabled;
    const bool split_handle = n->place == OPTICS_UI_PLACE_SPLIT;
    const bool node_transparent = hit_transparent || (split_handle && disabled);
    const bool node_has_cursor = !disabled && n->has_cursor_hint;
    const optics_ui_cursor_hint eff_cursor =
        disabled ? OPTICS_UI_CURSOR_DEFAULT
                 : (n->has_cursor_hint ? n->cursor_hint : inherited_cursor);

    if (!node_transparent && optics_ui__point_in(p, n->final_rect) &&
        optics_ui__point_in(p, clip)) {
        const bool is_occluder = (n->place == OPTICS_UI_PLACE_ABS) || split_handle;
        if (node_has_cursor || eff_cursor != OPTICS_UI_CURSOR_DEFAULT || is_occluder) {
            const cursor_hit cand = {
                .valid = true,
                .band = band,
                .band_order = order,
                .split_handle = split_handle,
                .cursor = eff_cursor,
            };
            if (cursor_hit_replaces(&cand, best))
                *best = cand;
        }
    }

    optics_gfx_rect child_clip = clip;
    if (n->is_scroll) {
        optics_gfx_rect viewport = optics_ui__scroll_clip_rect(n->final_rect, n->scroll_gutter);
        child_clip = optics_ui__rect_intersect(clip, viewport);
    }

    for (const optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        cursor_walk(ui, c, p, child_clip, band, order, hit_transparent, disabled, eff_cursor, best);
    }
}

void optics_ui__cursor_resolve(optics_ui *ui) {
    if (!ui)
        return;
    if (ui->has_cursor_hint_override) {
        ui->cursor_hint = ui->cursor_hint_override;
        return;
    }
    cursor_hit best = {};
    if (ui->root) {
        cursor_walk(ui, ui->root, ui->input.cursor, (optics_gfx_rect){-1e6f, -1e6f, 2e6f, 2e6f},
                    OPTICS_UI_BAND_BASE, 0, false, false, OPTICS_UI_CURSOR_DEFAULT, &best);
    }
    ui->cursor_hint = best.valid ? best.cursor : OPTICS_UI_CURSOR_DEFAULT;
}
