/* Frame lifecycle and scoped state (ADR-0024, ADR-0032). */
#include "../input/input.h"
#include "../internal.h"
#include "../layout/geometry.h"
#include "../layout/solve.h"
#include "../render/damage.h"
#include "../render/ghost.h"
#include "../skin/skin.h"
#include "../store/store.h"
#include <optics/gfx/observe.h>
#include <optics/gfx/profile.h>

void optics_ui_set_opacity(optics_ui *ui, float opacity) {
    if (!ui)
        return;
    if (!isfinite(opacity) || opacity < 0.0f)
        opacity = 0.0f;
    else if (opacity > 1.0f)
        opacity = 1.0f;
    ui->opacity = opacity;
}

float optics_ui_opacity(const optics_ui *ui) {
    return ui ? ui->opacity : 1.0f;
}

/* Scoped frame clip — see ui.h. The stack restores the enclosing clip; a
 * push beyond the fixed depth is counted so its matching end stays balanced
 * instead of popping an outer scope. */
void optics_ui_clip_begin(optics_ui *ui, const optics_ui_clip_opts *opts) {
    if (!ui || !opts)
        return;
    if (ui->clip_depth >= OPTICS_UI_CLIP_STACK_MAX) {
        ui->clip_overflow++;
        optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_CLIP_STACK);
        return;
    }
    ui->clip_stack[ui->clip_depth++] = ui->clip;
    ui->clip = optics_ui__rect_intersect(ui->clip, opts->rect);
}

void optics_ui_clip_end(optics_ui *ui) {
    if (!ui)
        return;
    if (ui->clip_overflow > 0) {
        ui->clip_overflow--;
        return;
    }
    if (ui->clip_depth > 0)
        ui->clip = ui->clip_stack[--ui->clip_depth];
}

float optics_ui_dt(const optics_ui *ui) {
    return ui ? ui->input.dt_seconds : 0.0f;
}

bool optics_ui_anim_pending(const optics_ui *ui) {
    /* Dwell needs a later build, but waiting alone changes no pixels. */
    return ui && (ui->anim_pending ||
                  (ui->tooltip_dwell.owner && ui->tooltip_dwell.elapsed < OPTICS_UI_TOOLTIP_DELAY));
}

/* ------------------------------------------------------------------ */
/*  Caret blink clock (ADR-0151)                                       */
/* ------------------------------------------------------------------ */

/* Advance the blink phase by this frame's delta. Called once per build,
 * before any widget runs, so every consumer in the frame — the skin's
 * caret draw, the repaint query, and the damage walk — reads the same
 * phase.
 *
 * The clock advances unconditionally, not only while a caret exists: the
 * phase is what makes a repaint differ from the last one, and a host that
 * skips frames must be able to resume on the phase it would have reached.
 * `dt_seconds` is the host's frame delta, which is the compositor's pulse
 * interval on a paced frame and the idle tick on a skipped one; that is
 * exactly the cadence a blink should be sampled at. */
static void optics_ui__caret_advance_blink(optics_ui *ui) {
    if (!ui->caret_blink_enabled || !(ui->caret_blink_period_s > 0.0f))
        return;
    float dt = ui->input.dt_seconds;
    if (!(dt > 0.0f) || !isfinite(dt))
        dt = 0.0f;
    const float period = ui->caret_blink_period_s;
    /* Two periods is the longest delta that can still be integrated as a
     * blink; a host that reports a nonsense delta must not be able to
     * fast-forward the caret through whole cycles in one step. */
    if (dt > 2.0f * period)
        dt = 2.0f * period;
    ui->caret_phase_s = fmodf(ui->caret_phase_s + dt, period);
    ui->caret_visible = ui->caret_phase_s < period * 0.5f;
}

/* True when the caret's current phase differs from the phase actually on
 * screen. This is the *only* caret term `optics_ui_frame_needs_repaint` may
 * consult: a caret that exists but has not flipped is not damage.
 *
 * A host-owned caret is excluded outright (ADR-0151): the app paints it with
 * its own clock, so ui has no authority to declare its phase changed. */
bool optics_ui_caret_flip_pending(const optics_ui *ui) {
    if (!ui || !ui->caret_ui_owned)
        return false;
    if (ui->caret_rect.w <= 0.0f || ui->caret_rect.h <= 0.0f)
        return false;
    return ui->caret_visible != ui->caret_presented_visible;
}

bool optics_ui_caret_clock_live(const optics_ui *ui) {
    if (!ui)
        return false;
    /* Only a widget-owned caret has a ui clock to advance (ADR-0151). */
    if (!ui->caret_ui_owned)
        return false;
    /* An IME composition holds the caret solid, so no clock is needed. */
    if (ui->input.preedit_utf8[0] != '\0')
        return false;
    if (!ui->caret_blink_enabled)
        return false;
    return ui->caret_rect.w > 0.0f && ui->caret_rect.h > 0.0f;
}

/* ---- style scope stack (ADR-0061 item 4) --------------------------- */

void optics_ui_push_style(optics_ui *ui, optics_ui_style style) {
    if (!ui)
        return;
    if (ui->style_top >= OPTICS_UI_STYLE_STACK_MAX) {
        optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_STYLE_STACK);
        return;
    }
    ui->style_stack[ui->style_top++] = style;
}

void optics_ui_pop_style(optics_ui *ui) {
    if (ui && ui->style_top > 0)
        ui->style_top--;
}

/* ------------------------------------------------------------------ */
/*  Frame lifecycle                                                   */
/* ------------------------------------------------------------------ */

void optics_ui_begin(optics_ui *ui, const optics_ui_input *input) {
    OPTICS_GFX_PROFILE_FRAME_START("ui.frame");
    OPTICS_GFX_PROFILE_ZONE(z_begin, "ui.begin");
    /* The UI frame is the ledger's frame-lifetime unit (ADR-0129 decision 4).
     * optics_ui_begin opens it and optics_ui_end closes it, and the balance is enforced
     * at the frame boundary by optics_gfx_observe_frame_drain_check, which gfx's
     * frame present/abandon paths already call. A ui frame that opens
     * without closing is the exact regression class that per-frame
     * enforcement exists to catch within one frame instead of at exit. */
    if (ui->device)
        OPTICS_GFX_OBSERVE_ACQUIRE(ui->device, OPTICS_GFX_SCOPE_CONTEXT, OPTICS_GFX_LIFETIME_FRAME,
                                   "frame", "ui/core", 0, OPTICS_GFX_SITE_NONE);
    ui->building = true;
    ui->frame++;
    ui->overflow = 0;
    ui->duplicate_count = 0;
    ui->duplicate_id = 0;
    ui->duplicate_parent_id = 0;
    ui->anim_pending = false;     /* set true by any eased value still in transit */
    ui->inspect_captured = false; /* the probe captures at most one node per frame */
#if OPTICS_DEVTOOLS_ENABLED
    ui->devtools_overlay_state = nullptr;
    ui->root_inset = (optics_ui_insets){};
#endif
    ui->focus_at_begin = ui->focused_id;
    ui->focus_visible_at_begin = ui->focus_visible;
    ui->feedback_prior = ui->feedback_count;
    ui->feedback_suppressed = false;
    /* The previous frame's commands die with the arena; so do the references
     * they held on host images / display lists (and the pending text fits). */
    optics_ui__frame_refs_release(ui);
    optics_gfx_arena_reset(&ui->arena);
    optics_ui__ghost_begin_frame(ui); /* ghosts survive the reset; clear refresh marks */

    ui->input = input ? *input : (optics_ui_input){};
    ui->tooltip = (typeof(ui->tooltip)){
        .opacity = 1.0f,
        .suppressed = ui->input.pointer_kind == OPTICS_UI_POINTER_TOUCH ||
                      ui->input.scroll_x != 0 || ui->input.scroll_y != 0 ||
                      ui->input.scroll_pixels_x != 0 || ui->input.scroll_pixels_y != 0 ||
                      ui->input.key_count != 0,
    };
    for (int i = 0; i < OPTICS_UI_MOUSE_COUNT; ++i)
        if (ui->input.mouse_down[i] || ui->input.mouse_pressed[i] || ui->input.mouse_released[i])
            ui->tooltip.suppressed = true;
    if (ui->input.key_count > OPTICS_UI_INPUT_MAX_KEYS)
        ui->input.key_count = OPTICS_UI_INPUT_MAX_KEYS;
#if OPTICS_DEVTOOLS_ENABLED
    {
        const bool armed = ui->devtools_pick_armed;
        ui->devtools_pick_armed = false;
        ui->devtools_pick_pending = false;
        if (armed && ui->input.mouse_pressed[OPTICS_UI_MOUSE_LEFT]) {
            bool on_devtools = false;
            for (const optics_ui_node *n = optics_ui_node_at(ui, ui->input.cursor); n;
                 n = n->parent)
                on_devtools = on_devtools || n->id == ui->devtools_root_id;
            if (!on_devtools) {
                ui->devtools_pick_pending = true;
                ui->devtools_pick_point = ui->input.cursor;
                ui->input.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = false;
                ui->input.mouse_down[OPTICS_UI_MOUSE_LEFT] = false;
            }
        }
    }
#endif
    memset(ui->key_consumed, 0, sizeof ui->key_consumed);
    ui->menu_nav = 0;
    ui->caret_rect = (optics_gfx_rect){};          /* refreshed by text widget */
    ui->text_context = (optics_ui_text_context){}; /* refreshed alongside it */
    /* Ownership is per-frame, like the rect it describes: whichever producer
     * claims the caret *this* frame decides whether ui owns its blink
     * (ADR-0151). A stale `true` would let a widget-owned caret keep claiming
     * a clock after the host took the caret back. */
    ui->caret_ui_owned = false;
    /* Advance the blink clock here, before any widget runs, so the phase is
     * identical for the skin draw, the repaint query and the damage walk
     * (ADR-0151). Doing it at widget-build time would let a frame that
     * builds two text widgets observe two different phases. */
    optics_ui__caret_advance_blink(ui);
    if (!ui->input.mouse_down[0] || ui->input.mouse_released[0]) {
        ui->dnd_source.active = false;
    }
    if (ui->frame > ui->dnd_drop.drop_frame + 1) {
        ui->dnd_drop.dropped = false;
        ui->dnd_drop.drop_len = 0;
    }

    /* per-frame build state */
    ui->id_top = 0;
    ui->cont_top = 0;
    ui->have_next_flex = ui->have_next_size = false;
    ui->have_next_col_span = ui->have_next_row_span = ui->have_next_grid_pos = false;
    ui->next_flex = 0;
    ui->next_w = ui->next_h = 0;
    ui->next_col_span = ui->next_row_span = 0;
    ui->next_grid_col = ui->next_grid_row = 0;
    ui->next_disabled = false;
    ui->next_error = false;
    ui->next_placeholder = nullptr;
    ui->next_style = optics_ui_style_init();
    ui->style_top = 0;  /* style scopes are frame-scoped (ADR-0061): a
                         * forgotten optics_ui_pop_style cannot leak across frames */
    ui->opacity = 1.0f; /* likewise: a forgotten optics_ui_set_opacity restore
                         * cannot dim the next frame */
    ui->clip_depth = 0; /* frame-scoped: a forgotten optics_ui_clip_end cannot
                         * leak a clip into the next frame */
    ui->clip_overflow = 0;
    ui->clip = (ui->input.display_size.x > 0.0f && ui->input.display_size.y > 0.0f)
                   ? (optics_gfx_rect){0, 0, ui->input.display_size.x, ui->input.display_size.y}
                   : (optics_gfx_rect){-1e6f, -1e6f, 2e6f, 2e6f};
    ui->click_hit_focusable = false;
    ui->theme_at_begin = ui->theme;
    ui->theme_changed_this_frame = false;
    ui->scroll_hot_id = 0;
    ui->touch_scroll_claimed_axes = 0;
    ui->cursor_hint = OPTICS_UI_CURSOR_DEFAULT;
    ui->cursor_hint_override = OPTICS_UI_CURSOR_DEFAULT;
    ui->has_cursor_hint_override = false;
    ui->tab_order = nullptr;
    ui->tab_count = 0; /* tab_cap retained: see the node cmd_cap note */
    ui->last_response = (optics_ui_response){};
    ui->last_node = nullptr;
    /* Band buckets are arena-backed; they reset with the arena and are
     * rebuilt by optics_ui__place_bucket at optics_ui_end. The per-band caps are
     * retained across the reset for the same reason as cmd_cap: the
     * rebuild allocates at last frame's high-water size in one step
     * instead of re-walking the doubling chain. */
    for (uint32_t b = 0; b < (uint32_t)OPTICS_UI_BAND_COUNT; b++) {
        ui->bands[b] = nullptr;
        ui->band_counts[b] = 0;
    }

#ifdef OPTICS_UI_DEBUG_BORROWS
    /* Borrow-checker reset (ADR-0085): a new frame starts with an empty
     * registered-borrow set; widgets re-register each label pointer as
     * they build. The check fires only when a *cross-frame* borrow
     * slips through (a pointer from frame N-1 handed to frame N), which
     * is the dangling-stack-string hazard. Same-frame pointers are
     * always registered by the widget that uses them. */
    ui->borrow_count = 0;
    ui->borrow_head = 0;
#endif

    /* implicit root: a column container covering the display (ADR-0028) */
    const optics_ui_id root_id = optics_ui__id_top(ui);
    ui->id_stack[ui->id_top++] = root_id;

    optics_ui_node *root = optics_ui__store_touch(ui, root_id);
    ui->root = root;
    if (root) {
        root->is_container = true;
        root->axis = OPTICS_UI_COLUMN;
        root->cross = OPTICS_UI_STRETCH;
        root->gap = ui->theme.gap;
        root->pad = (optics_ui_insets){};
        ui->cont_stack[ui->cont_top++] = root;
    }
    OPTICS_GFX_PROFILE_ZONE_END(z_begin);
}

void optics_ui_end(optics_ui *ui) {
    OPTICS_GFX_PROFILE_ZONE(z_end, "ui.end");
    /* close any containers the caller left open */
    while (ui->cont_top > 1)
        optics_ui__open_container_pop(ui);

    /* Realize any armed box.tooltip inside the single placement tree before
     * reaping and layout solve (ADR-0229). */
    optics_ui__tooltip_emit(ui);

    /* Close the frame-lifetime row opened by optics_ui_begin (ADR-0129 decision 4).
     * Balanced here; an early return or a throw between begin and end leaves
     * it open, which is precisely what the frame-boundary check reports. */
    if (ui->device)
        OPTICS_GFX_OBSERVE_RELEASE(ui->device, OPTICS_GFX_SCOPE_CONTEXT, "frame", "ui/core", 0);

    optics_ui__store_reap(ui);    /* phase transitions + GC (ADR-0027) */
    optics_ui__layout_solve(ui);  /* two-pass measure/arrange, ABS-aware (ADR-0028/0060) */
    optics_ui__place_bucket(ui);  /* bucket ABS nodes into z bands (ADR-0060)  */
    optics_ui__place_dismiss(ui); /* click-outside + Escape, post-build        */
    optics_ui__focus_tab(ui);     /* Tab / Shift+Tab focus traversal     */

    /* Single authority for keyboard focus transitions (Tab traversal as well as
     * roving arrow-key navigation in menus, trees, and grids, ADR-0213). */
    if (ui->focus_visible && ui->focused_id != 0 && ui->focused_id != ui->focus_at_begin) {
        optics_ui__feedback_push(ui, OPTICS_UI_FEEDBACK_FOCUS_MOVE, ui->focused_id,
                                 OPTICS_UI_ROLE_NONE, 0, 0.0f);
    }
    optics_ui__feedback_resolve_roles(ui); /* stamp final roles (ADR-0213) */

    /* Keep the resize cursor while a drag moves over widgets in either pane. */
    if (ui->active_id && ui->input.mouse_down[OPTICS_UI_MOUSE_LEFT]) {
        const optics_ui_node *active = optics_ui__store_find(ui, ui->active_id);
        if (active && active->place == OPTICS_UI_PLACE_SPLIT && !active->box_disabled)
            optics_ui_set_cursor_hint(ui, active->axis == OPTICS_UI_ROW
                                              ? OPTICS_UI_CURSOR_RESIZE_EW
                                              : OPTICS_UI_CURSOR_RESIZE_NS);
    }
    optics_ui__cursor_resolve(ui);

    /* Click outside any focusable widget clears focus. */
    if (ui->input.mouse_pressed[OPTICS_UI_MOUSE_LEFT] && !ui->click_hit_focusable) {
        ui->focused_id = 0;
        ui->focus_visible = false;
    }

    /* If focus moved during build (sibling pointer transfer, host
     * optics_ui_set_focus) or post-build (Tab traversal, click-outside clear,
     * reaped focused node), widgets built earlier in the pass still reflect
     * the pre-frame focus state. Request one follow-up frame so old and new
     * focus borders settle immediately without waiting for unrelated input. */
    if (ui->focused_id != ui->focus_at_begin || ui->focus_visible != ui->focus_visible_at_begin) {
        ui->anim_pending = true;
    }

    /* If the caller switched the active theme mid-frame (for example inside a
     * button's click handler) and did NOT restore it before frame end, widgets
     * built earlier in this pass still carry the old theme's tokens. Request
     * one follow-up frame so the whole tree converges immediately even under
     * reduced motion or without further pointer input. Scoped overrides that
     * restore the opening theme before optics_ui_end leave the frame converged
     * and must not force an infinite redraw loop. */
    if (ui->theme_changed_this_frame && !optics_ui__theme_equal(&ui->theme, &ui->theme_at_begin)) {
        ui->anim_pending = true;
    }

    /* Scrollbar chrome is emitted here — after the whole tree (base +
     * placed subtrees) is solved and placed, before damage tracking —
     * because layout itself must not author draw commands (ADR-0059). */
    optics_ui__scrollbars_emit(ui);
    /* Ellipsis is resolved against solved geometry for the same reason, and
     * before damage tracking so the fitted run is what the frame reports. */
    optics_ui__text_fit_resolve(ui);
    optics_ui__text_scroll_resolve(ui);

    optics_ui__mark_dirty(ui);      /* compute subtree_changed for culling */
    optics_ui__ghost_capture(ui);   /* freeze leaving subtrees (ADR-0078) */
    optics_ui__ghost_end_frame(ui); /* expire unrefreshed ghosts */

    /* An AT activation that no widget consumed this frame (the node
     * vanished, is not focusable, or is disabled) is dropped: requests
     * are single-frame, never queued (ADR-0062). */
    ui->a11y_activate_id = 0;

    /* Modal focus trap is per-frame; reset so a frame with no open modal
     * falls back to whole-range Tab cycling (ADR-0039). The nesting stack
     * resets with it. */
    ui->modal_active = false;
    ui->modal_tab_lo = ui->modal_tab_hi = 0;
    ui->modal_trap_depth = 0;
    ui->modal_trap_best_depth = 0;

    /* Advance immutable scene snapshot generation (ADR-0094) */
    ui->generation++;
    ui->building = false;
    optics_ui__cache_damage(ui);
    OPTICS_GFX_PROFILE_ZONE_END(z_end);
    OPTICS_GFX_PROFILE_FRAME_END("ui.frame");
}
