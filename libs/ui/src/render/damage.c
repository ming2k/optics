/* Damage is measured against the last activated snapshot. The live tree
 * can be built several times before a new snapshot reaches the screen. */
#include "damage.h"
#include "../internal.h"
#include "../store/store.h"
#include "../style/style.h"
#include "ghost.h"
#include "paint_bounds.h"
#include <optics/gfx/math.h>

static bool optics_ui__bg_changed(const optics_ui *ui) {
    return ui && ui->has_presented_bg && ui->theme.color_bg != ui->presented_bg;
}

/* Freeze replay inputs. Comparing against the activated snapshot keeps
 * damage pending across skipped or superseded builds. */
static optics_ui_tooltip_visual tooltip_visual(const optics_ui *ui) {
    if (!ui->tooltip.active)
        return (optics_ui_tooltip_visual){};
    const optics_ui_theme *t = &ui->theme;
    const float opacity = ui->tooltip.opacity;
    const optics_gfx_color bg = t->color_surface_elevated ? t->color_surface_elevated : t->color_bg;
    const optics_gfx_color border = optics_ui__opacity_color(t->color_border, opacity);
    return (optics_ui_tooltip_visual){
        .active = true,
        .box = ui->tooltip.painted,
        .text_hash = optics_ui__hash(ui->tooltip.text, strlen(ui->tooltip.text), 0),
        .bg = optics_ui__opacity_color(bg, opacity),
        .fg = optics_ui__opacity_color(t->color_fg, opacity),
        .border = border,
        .stroke = (border >> 24) && t->border_width > 0 ? t->border_width : 0,
        .size = optics_ui__font_px(ui, t->font_size * 0.85f),
        .scale = ui->scale,
    };
}

static bool mark_subtree_changed(optics_ui_node *n) {
    /* `self_changed` is the node's OWN paint delta: lifecycle, geometry,
     * opacity, eased hover/active, draw-list hash, and its own linked-child
     * sequence. `subtree_changed` adds every FLOW descendant's delta, because a
     * container's display list owns its flow children's commands.
     *
     * The distinction is what makes regional damage possible: optics_ui_damage_rects
     * consumes `subtree_changed` at ABS/band roots (a placed body owns its whole
     * subtree's pixels) but `self_changed` for FLOW interior nodes, so editing one
     * label inside a stretch column reports that label's rect rather than the
     * column's — which is the full display. */
    bool self = false;
    bool clip_changed = false;
    bool restacked = false;
    if (n->phase != OPTICS_UI_NODE_STABLE)
        self = true;
    n->prev_paint_rect = n->has_render_rect ? n->render_paint_rect : (optics_gfx_rect){};
    n->damage_prev_clip = n->has_render_rect ? n->prev_clip : (optics_gfx_rect){};
    if (n->has_render_rect) {
        if (n->final_rect.x != n->render_rect.x || n->final_rect.y != n->render_rect.y ||
            n->final_rect.w != n->render_rect.w || n->final_rect.h != n->render_rect.h)
            self = true;
    } else {
        /* First rendered frame with geometry: must paint. */
        if (n->final_rect.w > 0.0f || n->final_rect.h > 0.0f)
            self = true;
    }
    if (n->opacity != n->last_opacity)
        self = true;
    n->last_opacity = n->opacity;
    if (n->hover_t != n->last_hover_t || n->active_t != n->last_active_t)
        self = true;
    if (n->cmd_hash != n->last_cmd_hash)
        self = true;
    /* Child-list churn (removal/reorder/replacement) is invisible to the
     * per-node checks above: untouched children simply vanish from the
     * sibling walk. Compare the linked-child sequence hash instead. */
    if (n->child_hash != n->last_child_hash)
        self = true;
    /* The clip this node imposed on its children changed. A scrolling viewport
     * that shrinks (a scrollbar appeared, a `place_bounds` clamp moved) reveals
     * and hides descendants' pixels without touching any descendant's own state,
     * and without touching this node's box, opacity or command list — so nothing
     * above notices. Compared against `prev_clip`, which is updated on snapshot
     * *activation* rather than here: the pixels that have to be erased are the
     * ones the last presented frame showed, not the ones this frame will. */
    if (n->has_frame_clip != n->presented_frame_clip)
        self = true;
    if ((n->is_scroll && n->child_count > 0) || n->has_frame_clip) {
        const optics_gfx_rect clip_now = optics_ui__node_child_clip(n);
        if (!n->has_render_rect || clip_now.x != n->prev_clip.x || clip_now.y != n->prev_clip.y ||
            clip_now.w != n->prev_clip.w || clip_now.h != n->prev_clip.h) {
            clip_changed = true;
            self = true;
        }
    }
    /* Re-compositing without repainting. Moving a placed node between bands or
     * reordering it within one changes which pixels it occludes, but leaves the
     * node's own geometry, opacity and draw list identical, so nothing else here
     * fires. Order is the node's index in the band bucket, which is what replay
     * actually composites by — `child_seq` is a sibling-disambiguation counter,
     * not a z-index, and comparing it would be comparing the wrong thing. */
    if (n->place == OPTICS_UI_PLACE_ABS &&
        (n->band != n->prev_band || n->band_order != n->prev_band_order)) {
        restacked = true;
        self = true;
    }
    n->last_hover_t = n->hover_t;
    n->last_active_t = n->active_t;

    bool changed = self;
    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        bool child_changed = mark_subtree_changed(c);
        if (c->place != OPTICS_UI_PLACE_ABS && child_changed)
            changed = true;
    }
    if (self) {
        n->self_revision++;
    }
    if (changed) {
        n->visual_revision++;
    }
    n->self_changed = self;
    n->clip_changed = clip_changed;
    n->restacked = restacked;
    n->subtree_changed = changed;
    return changed;
}

void optics_ui__mark_dirty(optics_ui *ui) {
    ui->current_tooltip = tooltip_visual(ui);
    /* Placed subtrees remain linked to the root. A second band walk would
     * compare their animation values against this same frame. */
    if (ui->root)
        mark_subtree_changed(ui->root);
}

static bool tooltip_changed(const optics_ui *ui) {
    const optics_ui_tooltip_visual *a = &ui->current_tooltip, *b = &ui->presented_tooltip;
    if (!a->active || !b->active)
        return a->active != b->active;
    return a->text_hash != b->text_hash || a->box.x != b->box.x || a->box.y != b->box.y ||
           a->box.w != b->box.w || a->box.h != b->box.h || a->bg != b->bg || a->fg != b->fg ||
           a->border != b->border || a->stroke != b->stroke || a->size != b->size ||
           a->scale != b->scale;
}

/* Read-only repaint query for damage-driven hosts (valid between optics_ui_end
 * and the next optics_ui_begin). True when anything the last snapshot publication would
 * have produced differs from what is already on screen. */
bool optics_ui_frame_needs_repaint(const optics_ui *ui) {
    if (!ui)
        return false;

    /* Surface background change: hosts clear to `theme.color_bg`, which no
     * widget draw command paints, so a colour flip damages the whole extent
     * even when widgets are sparse or unchanged. */
    if (optics_ui__bg_changed(ui))
        return true;

    /* Base tree damage: lifecycle, geometry, hover/active eases and
     * draw-list hash changes, rolled up bottom-up by optics_ui__mark_dirty. */
    if (ui->root &&
        (ui->root->subtree_changed || ui->root->visual_revision != ui->root->presented_revision))
        return true;

    /* Placed subtrees (popups, menus, chrome, backdrops) carry their own
     * subtree_changed (their damage deliberately does not roll up into the
     * root's display-list record — replay.c), so the query consults the
     * band buckets directly. An open/close alters the parent's child
     * sequence, which the base-tree check above already catches. */
    for (uint32_t b = 0; b < (uint32_t)OPTICS_UI_BAND_COUNT; b++)
        for (uint32_t i = 0; i < ui->band_counts[b]; i++)
            if (ui->bands[b][i] &&
                (ui->bands[b][i]->subtree_changed ||
                 ui->bands[b][i]->visual_revision != ui->bands[b][i]->presented_revision))
                return true;

    if (tooltip_changed(ui))
        return true;

    /* Time-driven state: an eased value (hover/active fade, slide) still
     * in transit — the next frame differs from this one even with no
     * input. */
    if (ui->anim_pending)
        return true;

    /* Ghosts are time-driven by contract (ADR-0078 decision 6): a fade
     * host re-pins alpha every frame and the countdown ticks every
     * optics_ui_end, so while any ghost exists the next frame differs from the
     * last painted one even when no other damage source is live. Without
     * this term a ghost-only fade stalls the moment the base tree is
     * clean — the leaving surface freezes mid-fade. */
    if (optics_ui__ghost_active(ui))
        return true;

    /* The caret's *flip*, not its existence (ADR-0151). The old term was
     * `ui->caret_rect.w > 0.0f`, which is a constant for as long as any text
     * widget holds focus: it made `needs_repaint` permanently true, so every
     * host with a focused field could never reach quiescence, and every frame
     * it did paint re-painted an identical caret because no phase existed to
     * advance. A blink is a 2-state clock sampled at the display cadence; only
     * the transition between the two states changes pixels. */
    if (optics_ui_caret_flip_pending(ui))
        return true;

    return false;
}

/* Pixels one node's OWN paint covers this frame: the union of its draw commands
 * resolved against its box, exactly as replay rasterises them.
 *
 * Deliberately not `final_rect`. A label in a stretch column is laid out across
 * the column's full width while its glyphs occupy a few dozen pixels, and the
 * root's box is the entire display — reporting layout boxes is what turned a
 * one-cell terminal edit into a whole-output composite. Command geometry is the
 * only bound that describes what actually changed.
 *
 * Two command kinds are ignored: `CLIP_PUSH`/`CLIP_POP` paint nothing themselves,
 * and including them would re-widen every clipped subtree to its clip rect. A
 * node with no commands has no own paint and contributes nothing here; its
 * descendants are visited separately. */
optics_gfx_rect optics_ui_node_paint_rect(const optics_ui_node *n) {
    return optics_ui__node_paint_bounds(n);
}

/* ---- regional damage ------------------------------------------------------
 *
 * optics_ui_damage_rects reports the frame's damage as a bounded rectangle list. The
 * walk is deliberately not a bounding-box accumulator: a host that repaints
 * regionally (and a compositor hands the list straight to its per-plane damage
 * hint) must never see a HUD chip and a Dock spring merged into one nearly
 * full-output box. A host whose presentation API takes one rectangle collapses
 * the list with `optics_gfx_rect_union` at that boundary — never before.
 *
 * Two rules carry the localization:
 *
 *   1. An ABS node owns its whole subtree. A placed band is drawn as one body;
 *      anything inside it that changed changes pixels the band owns.
 *   2. A FLOW node owns only its own paint delta. Its `subtree_changed` rolls
 *      up from every flow descendant, and its `final_rect` is the container's
 *      layout box — for the root that is the entire display. Rolling up here
 *      would report the display for a single edited label.
 */

typedef struct damage_accum {
    optics_gfx_rect rects[OPTICS_UI_DAMAGE_RECTS_CAPACITY];
    uint32_t count;
    bool overflowed;
} damage_accum;

/* Append a viewport-clipped, pixel-snapped rectangle. */
static void damage_push(damage_accum *acc, const optics_ui *ui, optics_gfx_rect rect) {
    if (rect.w <= 0.0f || rect.h <= 0.0f)
        return;
    const bool have_viewport = ui->input.display_size.x > 0.0f && ui->input.display_size.y > 0.0f;
    if (have_viewport) {
        const optics_gfx_rect viewport = {0, 0, ui->input.display_size.x, ui->input.display_size.y};
        rect = optics_ui__rect_intersect(rect, viewport);
        if (rect.w <= 0.0f || rect.h <= 0.0f)
            return;
    }
    /* Snap outward to whole logical pixels: the host maps these through its
     * output scale, and a fractional edge would round in whichever direction
     * that mapping happened to choose. */
    const float x1 = ceilf(rect.x + rect.w);
    const float y1 = ceilf(rect.y + rect.h);
    rect.x = floorf(rect.x);
    rect.y = floorf(rect.y);
    rect.w = x1 - rect.x;
    rect.h = y1 - rect.y;
    if (rect.w <= 0.0f || rect.h <= 0.0f)
        return;

    if (acc->count < OPTICS_UI_DAMAGE_RECTS_CAPACITY) {
        acc->rects[acc->count++] = rect;
    } else {
        acc->overflowed = true;
        /* Without a viewport there is no known outer bound. Keep extending
         * the last slot so the final union also covers every excess rect. */
        if (!have_viewport) {
            optics_gfx_rect *last = &acc->rects[OPTICS_UI_DAMAGE_RECTS_CAPACITY - 1];
            *last = optics_gfx_rect_union(*last, rect);
        }
    }
}

/* Drop rectangles fully contained in another, then sort into a stable
 * top-left-first order. Overlap is *safe* (a scissored repaint is idempotent and
 * over-covering never leaves stale pixels); this pass exists so repeated or
 * nested reports of the same region — the common shape of an animation tick —
 * do not multiply the list a host has to walk.
 *
 * Reads `in` and writes `out`, which must not alias: compacting in place would
 * let a later candidate's containment test run against an already-overwritten
 * slot, and a candidate wrongly judged "covered" is a damage rectangle silently
 * dropped from the frame. */
static uint32_t damage_normalize(const optics_gfx_rect *in, uint32_t count, optics_gfx_rect *out) {
    uint32_t kept = 0;
    for (uint32_t i = 0; i < count; i++) {
        const optics_gfx_rect candidate = in[i];
        bool covered = false;
        for (uint32_t j = 0; j < count && !covered; j++) {
            if (i == j)
                continue;
            const optics_gfx_rect other = in[j];
            if (other.w <= 0.0f || other.h <= 0.0f)
                continue;
            const bool contains = candidate.x >= other.x && candidate.y >= other.y &&
                                  candidate.x + candidate.w <= other.x + other.w &&
                                  candidate.y + candidate.h <= other.y + other.h;
            /* Strict containment, plus equality broken by index so exactly one
             * of two identical rects survives. */
            if (contains && (other.w > candidate.w || other.h > candidate.h || j < i))
                covered = true;
        }
        if (!covered)
            out[kept++] = candidate;
    }
    for (uint32_t i = 1; i < kept; i++) {
        const optics_gfx_rect key = out[i];
        uint32_t j = i;
        while (j > 0 && (out[j - 1].y > key.y || (out[j - 1].y == key.y && out[j - 1].x > key.x))) {
            out[j] = out[j - 1];
            j--;
        }
        out[j] = key;
    }
    return kept;
}

/* The single rectangle covering `count` rectangles of `in`, or a zero rect when
 * the set is empty. */
static optics_gfx_rect damage_bbox(const optics_gfx_rect *in, uint32_t count) {
    optics_gfx_rect bbox = {};
    for (uint32_t i = 0; i < count; i++)
        bbox = optics_gfx_rect_union(bbox, in[i]);
    return bbox;
}

static void damage_walk(const optics_ui *ui, const optics_ui_node *n, bool owned,
                        damage_accum *acc) {
    if (!n)
        return;
    /* Past an ABS node the whole subtree is owned by that body: its pixels are
     * the body's pixels, so every changed descendant belongs in the damage. */
    if (n->place == OPTICS_UI_PLACE_ABS)
        owned = true;

    /* An owned body repaints as a unit, so every changed descendant belongs in
     * the damage; it is reported through its own paint bounds below.
     *
     * A FLOW node contributes only its own paint delta. `visual_revision` is
     * never consulted here: it rolls up from descendants, and the root's own
     * rect is the entire display, so drift is an owned-body question only. */
    const bool changed = owned
                             ? (n->subtree_changed || n->visual_revision != n->presented_revision)
                             : (n->self_changed || n->self_revision != n->presented_self_revision);
    if (changed) {
        const optics_gfx_rect cur = optics_ui__node_paint_bounds(n);
        /* `prev_paint_rect` is the exact pixels the last activated snapshot
         * painted for this node (snapshotted during `optics_ui_end` before any
         * activation overwrites `render_paint_rect`). Whenever the node changes
         * — whether it moved, resized, shortened its text, or dropped a
         * hover/selection/focus background or border while keeping the same
         * layout box — any pixels it previously painted and no longer covers
         * still hold the old frame and must be repainted. */
        const optics_gfx_rect prev = n->prev_paint_rect;
        if (prev.w > 0.0f && prev.h > 0.0f) {
            const bool cur_valid = cur.w > 0.0f && cur.h > 0.0f;
            if (cur_valid && prev.x >= cur.x && prev.y >= cur.y &&
                prev.x + prev.w <= cur.x + cur.w && prev.y + prev.h <= cur.y + cur.h) {
                damage_push(acc, ui, cur);
            } else if (cur_valid && cur.x >= prev.x && cur.y >= prev.y &&
                       cur.x + cur.w <= prev.x + prev.w && cur.y + cur.h <= prev.y + prev.h) {
                damage_push(acc, ui, prev);
            } else {
                damage_push(acc, ui, cur);
                damage_push(acc, ui, prev);
            }
        } else {
            damage_push(acc, ui, cur);
        }

        /* A clip that changed and a placed node that re-composited both change
         * pixels this node does not own: the clip's old band held descendants that
         * are now hidden, and a re-stacked node changed what it occludes. Neither
         * is derivable from the node's own paint, so the regions are reported from
         * the state they changed away from. */
        if (n->restacked) {
            /* The whole placed body, since a re-stacked node can occlude or reveal
             * any part of it, plus the extent the previous stacking showed. */
            damage_push(acc, ui, cur);
            if (n->has_render_rect)
                damage_push(acc, ui, prev.w > 0.0f ? prev : n->render_rect);
        }
        if (n->clip_changed && n->damage_prev_clip.w > 0.0f && n->damage_prev_clip.h > 0.0f) {
            /* The clip's *previous* extent, which is where pixels the new clip
             * excludes still show the last presented frame, unioned with the new
             * one so a widening clip repaints what it reveals. */
            damage_push(acc, ui, n->damage_prev_clip);
            damage_push(acc, ui, optics_ui__node_child_clip(n));
        }
    }
    for (const optics_ui_node *c = n->first_child; c; c = c->next_sibling)
        damage_walk(ui, c, owned, acc);
}

/* Nodes that left the child lists still own pixels on screen.
 *
 * `optics_ui__store_reap` keeps a node in the store for OPTICS_UI_LEAVE_GRACE_FRAMES and
 * only then frees it, but it detaches the node from its parent's sibling list
 * immediately. `damage_walk` traverses `first_child`/`next_sibling`, so it can
 * never reach such a node — while the geometry the last activated snapshot
 * recorded for it still describes the pixels that have to be erased. Before
 * ADR-0143 this was covered by the (grossly over-wide) whole-display fallback;
 * once damage was localized the omission left the vacated band frozen on screen
 * until an unrelated full repaint crossed it.
 *
 * Only PERSISTENT geometry is read here, never `n->cmds`:
 *
 *   - `render_rect` is a value copied out of the snapshot at activation
 *     (`optics_ui_snapshot_activate`), so it is valid on any later frame.
 *   - `n->cmds` and the strings they point at live in the per-frame arena
 *     (`optics_ui_begin` calls `optics_gfx_arena_reset`, which only rewinds the cursor and
 *     recycles immediately). A LEAVING node is never touched, so
 *     `optics_ui__node_reset_frame` never clears its `cmds` — the pointer survives
 *     while the memory behind it is handed to *this* frame's nodes. Deriving
 *     paint bounds from it reads whatever was allocated there this frame:
 *     measured, one unrelated label appearing elsewhere moved a departed row's
 *     reported damage from `{0,65 36x20}` to `{0,73 291x20}`. A stale region,
 *     not a crash — and precisely the class of bug this walk exists to fix.
 *   - `c->final_rect` for children is likewise a plain value.
 *
 * Because `render_rect` is only ever set by activation, this walk stays silent
 * for a node whose last frame was built but never presented — one transient
 * frame's worth of under-report, against damage read out of recycled memory.
 *
 * This is a store scan, not a tree walk — no allocation, and it reads the store
 * array the frame already touches. */
static void damage_walk_leaving(const optics_ui *ui, damage_accum *acc) {
    uint32_t cursor = ui->store.live_head;
    const optics_ui_node *n;
    while ((n = optics_ui__store_next(&ui->store, &cursor))) {
        if (n->phase != OPTICS_UI_NODE_LEAVING)
            continue;
        if (n->has_render_rect && n->render_paint_rect.w > 0.0f && n->render_paint_rect.h > 0.0f)
            damage_push(acc, ui, n->render_paint_rect);
        /* Children still hanging off the departed node: a container paints
         * nothing of its own, so the node's own paint misses a removed panel's
         * text. Their `paint_bounds` is captured per node by the same snapshot
         * for exactly this reason. */
        for (const optics_ui_node *c = n->first_child; c; c = c->next_sibling)
            damage_push(acc, ui, c->has_render_rect ? c->render_paint_rect : c->final_rect);
    }
}

/* Damage for one ghost subtree. A ghost node carries its own box, opacity and
 * command list, but no `optics_ui_node` — so its paint extent is resolved command by
 * command through the same predictor the live walk uses, which is what keeps the
 * fading outline/halo fringe from being left behind. */
static void damage_push_ghost(damage_accum *acc, const optics_ui *ui,
                              const optics_ui_ghost_node *g) {
    if (!g)
        return;
    optics_gfx_rect hit = {};
    for (uint32_t i = 0; i < g->cmd_count; i++) {
        const optics_gfx_rect paint = optics_ui__cmd_paint_extent(g->final_rect, &g->cmds[i]);
        hit = optics_gfx_rect_union(hit, paint);
    }
    /* No commands of its own (a departing container): the children paint, and the
     * container's box is the only thing that can still say where. */
    if (hit.w <= 0.0f || hit.h <= 0.0f)
        hit = g->final_rect;
    damage_push(acc, ui, hit);
    for (const optics_ui_ghost_node *c = g->first_child; c; c = c->next_sibling)
        damage_push_ghost(acc, ui, c);
}

/* Resolve a complete bounded list independent of the caller's capacity.
 * The destination is either the frame cache or a temporary after activation. */
static uint32_t damage_resolve(const optics_ui *ui,
                               optics_gfx_rect out[static OPTICS_UI_DAMAGE_RECTS_CAPACITY]) {
    const optics_gfx_rect viewport = {0, 0, ui->input.display_size.x, ui->input.display_size.y};
    const bool have_viewport = viewport.w > 0.0f && viewport.h > 0.0f;
    if (optics_ui__bg_changed(ui)) {
        /* The host's clear colour changes every pixel, including the gaps
         * between controls. */
        out[0] = have_viewport ? viewport : (ui->root ? ui->root->final_rect : (optics_gfx_rect){});
        return out[0].w > 0.0f && out[0].h > 0.0f ? 1 : 0;
    }

    damage_accum acc = {};
    damage_walk(ui, ui->root, false, &acc);
    damage_walk_leaving(ui, &acc);

    /* The caret rect is damage only when its visible phase flipped
     * (ADR-0151). Its *existence* is not a pixel change — pushing the rect
     * unconditionally meant a focused field dirtied its caret box every
     * frame, which is the same defect the repaint query carried. */
    if (optics_ui_caret_flip_pending(ui))
        damage_push(&acc, ui, ui->caret_rect);
    /* Cover both the vacated pixels and the new ink, including the outer
     * half of the stroke. The anchor widget tracks its own damage. */
    if (tooltip_changed(ui)) {
        const optics_ui_tooltip_visual *tips[] = {&ui->presented_tooltip, &ui->current_tooltip};
        for (size_t i = 0; i < 2; ++i) {
            const optics_ui_tooltip_visual *tip = tips[i];
            if (!tip->active)
                continue;
            const float half = tip->stroke * 0.5f;
            damage_push(&acc, ui,
                        (optics_gfx_rect){tip->box.x - half, tip->box.y - half,
                                          tip->box.w + tip->stroke, tip->box.h + tip->stroke});
        }
    }
    /* Fade ghosts paint outside the live tree (ADR-0078). Their damage must be
     * their *paint*, not their container box: a ghost's commands are the same ones
     * replay emits — outlines, icon halos, connected-tab shoulders — and those
     * reach outside the node rectangle. Reporting the box alone would leave the
     * fringe of a fading ghost frozen mid-fade. */
    for (uint32_t i = 0; i < ui->ghost_count; i++) {
        const optics_ui_ghost *g = ui->ghosts[i];
        if (!g || !g->root)
            continue;
        damage_push_ghost(&acc, ui, g->root);
    }

    /* Resolve overflow before any count or slice query. */
    if (acc.overflowed) {
        out[0] = have_viewport ? viewport : damage_bbox(acc.rects, acc.count);
        return out[0].w > 0.0f && out[0].h > 0.0f ? 1 : 0;
    }
    const uint32_t count = damage_normalize(acc.rects, acc.count, out);
    if (count > 0)
        return count;

    /* A repaint with no named region still has to cover the viewport. */
    if (!have_viewport)
        return 0;
    out[0] = viewport;
    return 1;
}

uint32_t optics_ui_damage_rects(const optics_ui *ui, const optics_ui_damage_opts *opts) {
    if (!ui || !optics_ui_frame_needs_repaint(ui))
        return 0;

    optics_gfx_rect scratch[OPTICS_UI_DAMAGE_RECTS_CAPACITY];
    const optics_gfx_rect *rects = ui->damage_cache_rects;
    uint32_t count = ui->damage_cache_count;
    if (!ui->damage_cache_valid || ui->damage_cache_generation != ui->generation ||
        ui->damage_cache_presented_gen != ui->last_presented_generation) {
        count = damage_resolve(ui, scratch);
        rects = scratch;
    }
    if (!count || !opts || !opts->rects || !opts->capacity)
        return count;
    if (count > opts->capacity) {
        opts->rects[0] = damage_bbox(rects, count);
        return 1;
    }
    memcpy(opts->rects, rects, count * sizeof *rects);
    return count;
}

void optics_ui__cache_damage(optics_ui *ui) {
    /* Capture once per generation for both stats and host queries (ADR-0189). */
    ui->damage_cache_count =
        optics_ui_frame_needs_repaint(ui) ? damage_resolve(ui, ui->damage_cache_rects) : 0;
    ui->damage_cache_generation = ui->generation;
    ui->damage_cache_presented_gen = ui->last_presented_generation;
    ui->damage_cache_valid = true;
    ui->last_damage_rects = ui->damage_cache_count;
}
