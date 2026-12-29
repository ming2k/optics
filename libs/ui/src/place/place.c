/* place.c — absolute placement, z bands, and the transient open-set
 * (ADR-0060).
 *
 * One tree: a placed container keeps its parent chain and sibling
 * sequence position, but escapes its parent's layout flow and clip and
 * is emitted in a closed z band (OPTICS_UI_BAND_*). Placement itself — the
 * EXACT / ANCHORED / CENTERED modes — is resolved by the arrange pass
 * (layout/solve.c); this file owns:
 *
 *   - the public optics_ui_place_begin/end container pair, which links an ABS
 *     node into the tree and stages its placement metadata;
 *   - the band bucketing walk (optics_ui__place_bucket), the single choke
 *     point that defines the global emission order consumed by render
 *     (replay.c) and, reversed, by hit-testing (input.c);
 *   - the transient open-set: retained per id, orthogonal to stacking.
 *     Escape closes the top dismissable transient; a mouse press outside
 *     its last-frame rect closes it, subject to a same-frame-open grace.
 *     Non-transient placed nodes (chrome, backdrops) never enter the
 *     table and are never dismissed.
 *
 * ADR-0037's parallel overlay_layers[] roots and the eclipse mechanism
 * are gone: occlusion *is* the band-reversed hit-test order, and damage,
 * a11y, scrollbar chrome, and GC all flow through the one tree. */

#include "../internal.h"
#include "../layout/geometry.h"
#include "../render/drawlist.h"
#include "../store/node.h"

/* ---- open-set helpers --------------------------------------------- */
/* Tracked only for transients (dismissal + is_open queries); persistent
 * placed nodes never enter this table. */

static void open_id(optics_ui *ui, optics_ui_id id, bool dismissable); /* fwd */

static int find_open_slot(const optics_ui *ui, optics_ui_id id) {
    for (uint32_t i = 0; i < ui->open_transient_count; i++)
        if (ui->open_transients[i].id == id)
            return (int)i;
    return -1;
}

bool optics_ui__place_is_open_id(const optics_ui *ui, optics_ui_id id) {
    return ui && find_open_slot(ui, id) >= 0;
}

static void open_id(optics_ui *ui, optics_ui_id id, bool dismissable) {
    if (find_open_slot(ui, id) >= 0)
        return;
    if (ui->open_transient_count >= OPTICS_UI_TRANSIENT_MAX) {
        /* drop the oldest to make room; a noisy transient set is a bug we
         * surface via behaviour rather than a crash */
        for (uint32_t i = 0; i + 1 < ui->open_transient_count; i++)
            ui->open_transients[i] = ui->open_transients[i + 1];
        ui->open_transient_count--;
    }
    ui->open_transients[ui->open_transient_count++] = (struct optics_ui_transient_slot){
        .id = id,
        .opened_frame = ui->frame,
        .dismissable = dismissable,
    };
}

static void close_id(optics_ui *ui, optics_ui_id id) {
    int i = find_open_slot(ui, id);
    if (i < 0)
        return;
    for (uint32_t j = (uint32_t)i; j + 1 < ui->open_transient_count; j++)
        ui->open_transients[j] = ui->open_transients[j + 1];
    ui->open_transient_count--;
}

/* ---- public open/close/is_open/hovered ---------------------------- */

void optics_ui_place_open(optics_ui *ui, const char *id) {
    if (!ui || !id || !id[0])
        return;
    open_id(ui, optics_ui__gen_widget_id(ui, id), true);
}

void optics_ui_place_close(optics_ui *ui, const char *id) {
    if (!ui || !id || !id[0])
        return;
    close_id(ui, optics_ui__gen_widget_id(ui, id));
}

void optics_ui_place_toggle(optics_ui *ui, const char *id) {
    if (!ui || !id || !id[0])
        return;
    if (optics_ui_place_is_open(ui, id))
        optics_ui_place_close(ui, id);
    else
        optics_ui_place_open(ui, id);
}

void optics_ui_place_close_all(optics_ui *ui) {
    if (!ui)
        return;
    ui->open_transient_count = 0;
}

bool optics_ui_place_is_open(const optics_ui *ui, const char *id) {
    if (!ui || !id || !id[0])
        return false;
    /* optics_ui_current_id derives the same id optics_ui_place_begin used, without
     * touching any build-side counter — a pure query. */
    return optics_ui__place_is_open_id(ui, optics_ui_current_id(ui, id));
}

bool optics_ui_place_hovered(const optics_ui *ui, const char *id) {
    if (!ui || !id || !id[0])
        return false;
    optics_ui_id place_id = optics_ui_current_id(ui, id);
    if (!optics_ui__place_is_open_id(ui, place_id))
        return false;
    optics_ui_node *n = optics_ui__store_find(ui, place_id);
    return n && n->has_prev && optics_ui__point_in(ui->input.cursor, n->prev_rect) &&
           optics_ui__point_in(ui->input.cursor, n->prev_clip);
}

bool optics_ui_has_open_overlay(const optics_ui *ui) {
    return ui && ui->open_transient_count > 0;
}

/* ---- place begin / end -------------------------------------------- */

bool optics_ui_place_begin(optics_ui *ui, const optics_ui_place_opts *opts) {
    if (!ui)
        return false;
    optics_ui_place_opts default_opts = {};
    if (!opts)
        opts = &default_opts;

    optics_ui_id id = optics_ui__gen_id(ui, opts->layout.box.id, nullptr, "place");
    if (opts->transient && !optics_ui__place_is_open_id(ui, id))
        return false;

    optics_ui_node *n = optics_ui__store_touch(ui, id);
    if (!n)
        return false;

    /* Link into the current container BEFORE pushing: a placed node keeps
     * its parent chain and sibling sequence position in the one tree
     * (ADR-0060) even though it escapes the parent's flow and clip. Only
     * container sub-roots may be ABS — this begin is the single place that
     * sets OPTICS_UI_PLACE_ABS, so leaf widgets cannot place. */
    optics_ui__link_child(ui, n);
    optics_ui__node_box(ui, n, &opts->layout.box);

    n->is_container = true;
    n->place = OPTICS_UI_PLACE_ABS;
    /* Band validation. Out-of-range falls back to POPUP. OPTICS_UI_BAND_BASE is
     * reserved for FLOW content (ADR-0060 item 2): an ABS node asking for
     * BASE is clamped to CHROME — it would render above the base tree, and
     * the "what paints above also hit-tests above" invariant requires it to
     * occlude like one. */
    optics_ui_band band =
        (opts->band >= OPTICS_UI_BAND_BACKDROP && opts->band < OPTICS_UI_BAND_COUNT)
            ? opts->band
            : OPTICS_UI_BAND_POPUP;
    if (band == OPTICS_UI_BAND_BASE)
        band = OPTICS_UI_BAND_CHROME;
    n->band = band;
    n->mode = (opts->mode >= OPTICS_UI_PLACE_EXACT && opts->mode <= OPTICS_UI_PLACE_BACKDROP)
                  ? opts->mode
                  : OPTICS_UI_PLACE_EXACT;
    n->place_align = (opts->anchor_align == OPTICS_UI_CENTER || opts->anchor_align == OPTICS_UI_END)
                         ? opts->anchor_align
                         : OPTICS_UI_START;
    n->place_rect = opts->rect;
    if (opts->bounds.w > 0.0f && opts->bounds.h > 0.0f) {
        n->place_bounds = opts->bounds;
        n->has_place_bounds = true;
    }
    n->place_unclamped = opts->unclamped;
    n->transient = opts->transient;
    n->interactive = opts->interactive;

    /* The subtree's internal flexbox (same contract as open_flex). */
    n->axis = OPTICS_UI_COLUMN;
    n->align = opts->layout.align;
    n->gap = opts->layout.gap;
    n->pad = optics_ui__insets_sanitize(opts->layout.padding);
    n->cross = opts->layout.cross;
    if (opts->layout.box.flex != 0)
        n->flex_grow = opts->layout.box.flex;
    if (opts->layout.box.min_width > 0)
        n->min_w = opts->layout.box.min_width;
    if (opts->layout.box.max_width > 0)
        n->max_w = opts->layout.box.max_width;
    if (opts->layout.box.min_height > 0)
        n->min_h = opts->layout.box.min_height;
    if (opts->layout.box.max_height > 0)
        n->max_h = opts->layout.box.max_height;

    /* Fixed size: box.width/height win; else min_width fixes the width (the
     * popup contract — a dropdown's menu matches its trigger). For EXACT
     * the rect is additionally a minimum extent: content may grow beyond
     * it, but an empty paint-only node (scrims, dim backdrops, selection
     * borders) must still cover the caller-supplied rectangle. */
    float fw = opts->layout.box.width > 0.0f       ? opts->layout.box.width
               : opts->layout.box.min_width > 0.0f ? opts->layout.box.min_width
                                                   : 0.0f;
    float fh = opts->layout.box.height > 0.0f ? opts->layout.box.height : 0.0f;
    if (n->mode == OPTICS_UI_PLACE_EXACT) {
        if (opts->rect.w > fw)
            fw = opts->rect.w;
        if (opts->rect.h > fh)
            fh = opts->rect.h;
    }
    if (fw > 0.0f)
        n->fixed_w = fw;
    if (fh > 0.0f)
        n->fixed_h = fh;

    /* Surface shadow + fill + border, resolved at replay against final_rect. */
    if (opts->layout.shadow.blur > 0.0f && (opts->layout.shadow.color >> 24) != 0) {
        optics_ui__drawlist_push(
            ui, n,
            (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_SHADOW,
                                 .rel = {0, 0, 0, 0},
                                 .corner_radii = opts->layout.corner_radii,
                                 .corner_curvature = opts->layout.corner_curvature,
                                 .shadow = opts->layout.shadow});
    }
    if ((opts->layout.bg & 0xFF000000u) != 0) {
        optics_ui__drawlist_push(
            ui, n,
            (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                                 .rel = {0, 0, 0, 0},
                                 .color = opts->layout.bg,
                                 .corner_radii = opts->layout.corner_radii,
                                 .corner_curvature = opts->layout.corner_curvature});
    }
    if ((opts->layout.border & 0xFF000000u) != 0 && opts->layout.border_width > 0.0f) {
        optics_ui__drawlist_push(
            ui, n,
            (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_BORDER,
                                 .rel = {0, 0, 0, 0},
                                 .color = opts->layout.border,
                                 .corner_radii = opts->layout.corner_radii,
                                 .corner_curvature = opts->layout.corner_curvature,
                                 .width = opts->layout.border_width,
                                 .border_edges = opts->layout.border_edges});
    }

    if (band == OPTICS_UI_BAND_MODAL && ui->modal_trap_depth < OPTICS_UI_MODAL_STACK_MAX) {
        ui->modal_trap_lo[ui->modal_trap_depth] = ui->tab_count;
        ui->modal_trap_depth++;
    }

    optics_ui__open_container_push(ui, n);
    return true;
}

void optics_ui_place_end(optics_ui *ui) {
    if (!ui)
        return;
    optics_ui_node *n = optics_ui__open_container(ui);
    if (n && n->place == OPTICS_UI_PLACE_ABS && n->band == OPTICS_UI_BAND_MODAL &&
        ui->modal_trap_depth > 0) {
        const uint32_t depth = ui->modal_trap_depth;
        ui->modal_trap_depth--;
        if (depth >= ui->modal_trap_best_depth) {
            ui->modal_active = true;
            ui->modal_tab_lo = ui->modal_trap_lo[ui->modal_trap_depth];
            ui->modal_tab_hi = ui->tab_count;
            ui->modal_trap_best_depth = depth;
        }
    }
    optics_ui__open_container_pop(ui);
}

/* ---- band bucketing: the single emission-order choke point -------- */

static void band_push(optics_ui *ui, optics_ui_band band, optics_ui_node *n) {
    if (!ui->bands[band] || ui->band_counts[band] == ui->band_caps[band]) {
        uint32_t nc = ui->band_caps[band] ? ui->band_caps[band] : 4;
        if (ui->bands[band] && ui->band_counts[band] == nc)
            nc = nc * 2;
        optics_ui_node **na = optics_gfx_arena_alloc(
            &ui->arena, nc * sizeof *na); // NOLINT(bugprone-sizeof-expression)
        if (!na) {
            optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ARENA);
            return;
        }
        if (ui->bands[band])
            memcpy(na, ui->bands[band],
                   ui->band_counts[band] *
                       sizeof *ui->bands[band]); // NOLINT(bugprone-sizeof-expression)
        ui->bands[band] = na;
        ui->band_caps[band] = nc;
    }
    n->band_order = ui->band_counts[band];
    ui->bands[band][ui->band_counts[band]++] = n;
}

static void band_collect(optics_ui *ui, optics_ui_node *n) {
    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        if (c->place == OPTICS_UI_PLACE_ABS && c->band >= OPTICS_UI_BAND_BACKDROP &&
            c->band < OPTICS_UI_BAND_COUNT)
            band_push(ui, c->band, c);
        /* Recurse into ABS nodes as well: a nested placed node (a submenu
         * inside its parent menu) registers in its own band. Tree pre-order
         * within a band = registration order (ADR-0060). */
        band_collect(ui, c);
    }
}

void optics_ui__place_bucket(optics_ui *ui) {
    if (ui && ui->root)
        band_collect(ui, ui->root);
}

/* ---- dismissal: Escape + click-outside (transients only) ----------- */
/* Persistent placed nodes are never dismissed; they are not in the
 * open_transients[] slot table, so this pass leaves them alone. */

/* An interactive placed descendant can extend beyond its owner's bounds.
 * Use the same previous-frame geometry as the input pass. */
static bool hit_descendant(const optics_ui *ui, const optics_ui_node *owner, optics_gfx_point cur) {
    for (uint32_t band = OPTICS_UI_BAND_BACKDROP; band < OPTICS_UI_BAND_COUNT; ++band) {
        for (uint32_t i = 0; i < ui->band_counts[band]; ++i) {
            const optics_ui_node *child = ui->bands[band][i];
            if (!child->interactive || !child->has_prev ||
                !optics_ui__point_in(cur, child->prev_rect))
                continue;
            for (const optics_ui_node *p = child->parent; p; p = p->parent)
                if (p == owner)
                    return true;
        }
    }
    return false;
}

void optics_ui__place_dismiss(optics_ui *ui) {
    if (!ui || !ui->open_transient_count)
        return;

    /* Escape closes the top dismissable transient. A key a widget already
     * consumed this frame (key_consumed) is not seen here — the open-set
     * has exactly one writer for dismissal, and double-handling (a widget
     * closing its own popup AND this pass closing another) is a bug we
     * structurally prevent. Key repeats are not filtered: the OS repeat
     * rate applies, matching text-editing keys (ADR-0029). */
    bool esc = false;
    for (uint32_t i = 0; i < ui->input.key_count; i++) {
        if (ui->input.keys[i].key == OPTICS_UI_KEY_ESCAPE && ui->input.keys[i].pressed &&
            !ui->key_consumed[i]) {
            esc = true;
            break;
        }
    }
    if (esc) {
        /* Close the top *dismissable* transient (ADR-0039: a modal pinned
         * with dismissable=false stops Escape here). */
        for (int i = (int)ui->open_transient_count - 1; i >= 0; i--) {
            if (ui->open_transients[i].dismissable) {
                for (uint32_t j = (uint32_t)i; j + 1 < ui->open_transient_count; j++)
                    ui->open_transients[j] = ui->open_transients[j + 1];
                ui->open_transient_count--;
                return;
            }
        }
        return;
    }

    bool press = ui->input.mouse_pressed[OPTICS_UI_MOUSE_LEFT] ||
                 ui->input.mouse_pressed[OPTICS_UI_MOUSE_RIGHT] ||
                 ui->input.mouse_pressed[OPTICS_UI_MOUSE_MIDDLE];
    if (!press)
        return;

    optics_gfx_point cur = ui->input.cursor;
    for (int i = (int)ui->open_transient_count - 1; i >= 0; i--) {
        struct optics_ui_transient_slot *slot = &ui->open_transients[i];
        if (slot->opened_frame >= ui->frame)
            continue; /* same-frame grace */
        if (!slot->dismissable)
            continue; /* modal-pinned (ADR-0039) */
        optics_ui_node *n = optics_ui__store_find(ui, slot->id);
        bool hit_node = n && n->has_prev && optics_ui__point_in(cur, n->prev_rect);
        /* For ANCHORED/TOOLTIP nodes, place_rect IS the owner trigger: pressing
         * it must not dismiss before the trigger's own click handler toggles
         * the popup on release. Non-anchored modes have no trigger anchor. */
        bool hit_anchor =
            n && (n->mode == OPTICS_UI_PLACE_ANCHORED || n->mode == OPTICS_UI_PLACE_TOOLTIP) &&
            optics_ui__point_in(cur, n->place_rect);
        if (!hit_node && !hit_anchor && !hit_descendant(ui, n, cur)) {
            for (uint32_t j = (uint32_t)i; j + 1 < ui->open_transient_count; j++)
                ui->open_transients[j] = ui->open_transients[j + 1];
            ui->open_transient_count--;
        }
    }
}
