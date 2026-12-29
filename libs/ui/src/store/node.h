#ifndef OPTICS_UI_STORE_NODE_H
#define OPTICS_UI_STORE_NODE_H

#include <optics/ui.h>

/* Node placement (ADR-0060): FLOW participates in its parent's flexbox;
 * ABS escapes the flow and the ancestor clips and is emitted in its z
 * band. Only container sub-roots may be ABS (optics_ui_place_begin). */
typedef enum optics_ui_place : uint32_t {
    OPTICS_UI_PLACE_FLOW = 0,
    OPTICS_UI_PLACE_ABS = 1,
    OPTICS_UI_PLACE_SPLIT = 2, /* hit area centred on the preceding pane's edge */
} optics_ui_place;

/* ------------------------------------------------------------------ */
/*  Retained node slot (ADR-0027)                                     */
/* ------------------------------------------------------------------ */

typedef enum optics_ui_button_join : uint8_t {
    OPTICS_UI_BUTTON_JOIN_NONE = 0,
    OPTICS_UI_BUTTON_JOIN_LEFT = 1u << 0,
    OPTICS_UI_BUTTON_JOIN_RIGHT = 1u << 1,
} optics_ui_button_join;

typedef struct optics_ui__memo_cache optics_ui__memo_cache;
typedef struct optics_ui_wrap_label optics_ui_wrap_label;

struct optics_ui_node {
    optics_ui_id id;
    optics_ui *ui; /* owning context (for optics_ui_node_state) */

    /* lifecycle (persistent) */
    uint64_t incarnation;
    size_t presented_index;
    uint64_t last_seen;      /* frame stamp */
    uint32_t leaving_frames; /* grace countdown when LEAVING */
    optics_ui_node_phase phase;
    bool has_prev; /* prev_rect is valid */
    /* Pinned internal nodes (built-in tooltip) stay in the store across
     * hide/show transitions instead of reaping and re-allocating, keeping
     * steady-state pointer sweeps allocation-free ([INV-ARCH-ARENA]). */
    bool pinned;

    /* tree (rebuilt each frame) */
    optics_ui_node *parent;
    optics_ui_node *first_child;
    optics_ui_node *last_child;
    optics_ui_node *next_sibling;
    uint32_t child_count;
    uint32_t child_seq;       /* sibling-disambiguation counter */
    uint32_t child_hash;      /* rolling hash of this frame's child id sequence */
    uint32_t last_child_hash; /* previous frame's child_hash */

    /* layout inputs (per frame) */
    bool is_container;
    bool is_scroll;
    bool scroll_anchor_end; /* OPTICS_UI_SCROLL_ANCHOR_END (scroll.c) */
    bool is_grid;
    bool is_stack;
    bool wrap;
    optics_ui_button_join button_join;
    float row_gap;
    /* placement metadata (ADR-0060). FLOW nodes are ordinary flex items and
     * live in OPTICS_UI_BAND_BASE. An ABS node keeps its parent chain and sibling
     * sequence position but consumes no flow space: it is measured, then
     * resolved by `mode` against `place_rect`/`place_bounds` after the flow
     * children are arranged, escapes every ancestor clip (render + hit), and
     * is emitted in `band` order. `transient` gates the node on the open-set
     * (Esc / click-outside dismissal); `interactive` opts a BACKDROP or
     * TOOLTIP node into hit-testing (all other bands always occlude/hit). */
    optics_ui_place place;
    optics_ui_band band;
    uint32_t band_order; /* Assigned by band_collect in replay order. */
    optics_ui_place_mode mode;
    optics_ui_node *side_anchor; /* frame-local row for a lateral popup */

    optics_ui_align place_align;  /* ANCHORED/TOOLTIP horizontal alignment against rect */
    optics_gfx_rect place_rect;   /* EXACT: position+min extent; ANCHORED: owner anchor */
    optics_gfx_rect place_bounds; /* placement/render boundary; default = display */
    bool has_place_bounds;
    bool place_unclamped;
    bool transient;
    bool interactive;
    optics_ui_axis axis;
    float gap;
    optics_ui_insets pad;
    optics_ui_align cross;
    optics_ui_align align;
    bool space_between, fit;
    bool box_disabled;
    uint32_t grid_columns;
    float grid_row_gap;
    float grid_row_height;
    uint32_t col_span;
    uint32_t row_span;
    int32_t grid_col;
    int32_t grid_row;
    uint32_t resolved_col;
    uint32_t resolved_row;
    uint32_t resolved_col_span;
    uint32_t resolved_row_span;
    float flex_grow;
    float fixed_w, fixed_h; /* 0 = intrinsic */
    float min_w, max_w;     /* 0 = unconstrained */
    float min_h, max_h;     /* 0 = unconstrained */
    float scroll_x, scroll_y;
    float scroll_gutter; /* trailing viewport space reserved for scrollbar */
    /* Build-time stamp of the context opacity (optics_ui_set_opacity): emission
     * bakes it into every command pushed onto this node this frame. */
    float opacity;
    /* Build-time stamp of the context frame clip (optics_ui_clip_begin). Unlike a
     * parent's flow viewport, this stamp follows the node into a placed band,
     * so absolute overlays cannot escape a scoped clip. */
    bool has_frame_clip;
    optics_gfx_rect frame_clip;
    /* Declarative per-node hover cursor (per frame, resolved post-layout in
     * optics_ui__cursor_resolve against solved final_rect, clips, and z bands).
     * When has_cursor_hint is false the node inherits its parent's cursor. */
    optics_ui_cursor_hint cursor_hint;
    bool has_cursor_hint;

    /* layout outputs */
    optics_gfx_point measured;        /* measure pass */
    optics_gfx_rect final_rect;       /* arrange pass (this frame) */
    optics_gfx_rect prev_rect;        /* last frame's final_rect (hit-test) */
    optics_ui_wrap_label *wrap_label; /* arena-backed auto-wrap state */

    /* draw list (per frame, arena-allocated) */
    struct optics_ui_draw_cmd *cmds;
    uint32_t cmd_count, cmd_cap;
    uint32_t cmd_hash;      /* rolling hash of this frame's cmds */
    uint32_t last_cmd_hash; /* previous frame's cmd_hash */

    /* accessibility semantics (per frame; ADR-0035) */
    optics_ui_semantics semantics;

    /* animation (persistent) */
    float hover_t;
    float active_t;
    float last_hover_t;
    float last_active_t;
    float last_opacity;
    float anim_value;
    bool has_anim_value;
    bool motion_observed;
    bool prev_hovered;          /* persistent hover edge state for feedback (ADR-0213) */
    uint32_t active_span_plus1; /* persistent pressed rich-label span index + 1; 0 = none */

    /* damage tracking (per frame) */
    bool subtree_changed;
    /* True when *this* node's own paint changed (geometry, opacity, hover/active
     * ease, draw-list hash, or its own linked-child sequence). Narrower than
     * `subtree_changed`, which additionally rolls up every FLOW descendant.
     *
     * `optics_ui_damage_rects` unions `subtree_changed` over ABS/band roots but only
     * `self_changed` over FLOW interior nodes, so a single edited cell reports
     * its own cell instead of the enclosing container's full-display rect. */
    bool self_changed;
    /* The two deltas that are NOT the node's own paint, tracked separately so the
     * damage walk can report the region each one affects instead of the node's box
     * (ADR-0149):
     *
     *   - `clip_changed` — the clip this node imposes on its children narrowed,
     *     widened or moved. The affected pixels belong to descendants, so they are
     *     reported from the clip's *previous* extent.
     *   - `restacked` — a placed node changed band or position within its band, so
     *     which pixels it occludes changed without its own paint changing.
     *
     * Both contribute to `self_changed`; they exist so the walk does not have to
     * re-derive which of several causes applied. */
    bool clip_changed;
    bool restacked;
    /* Last successfully compiled geometry for visual cache invalidation.
     * prev_rect belongs exclusively to the activated interaction snapshot. */
    bool has_render_rect;
    optics_gfx_rect render_rect;
    /* The pixels `render_rect`'s frame actually covered, captured from the
     * snapshot (ADR-0144). Survives the arena, so a LEAVING node's vacated
     * region is still known after its command list has been recycled.
     * `prev_paint_rect` snapshots `render_paint_rect` during `optics_ui_end`
     * so `optics_ui_damage_rects` still sees the previous frame's paint even
     * if a caller activates the new snapshot before querying damage. */
    optics_gfx_rect render_paint_rect;
    optics_gfx_rect prev_paint_rect;
    /* The clip this node imposed on its children last frame, and the band it was
     * composited into (ADR-0149). Both change what descendants look like without
     * any descendant's own state changing:
     *
     *   - a scrolling container's viewport shrinks when a scrollbar appears, or a
     *     `place_bounds` clamp moves, and the pixels that newly fall outside must
     *     be erased — but the container's *own* box, opacity and command list are
     *     untouched;
     *   - moving a placed node between bands, or reordering it within one,
     *     changes which pixels it occludes.
     *
     * Neither is visible to the geometry/hash comparison, so they are compared
     * explicitly. A scoped clip can disappear without a geometry change. */
    bool presented_frame_clip;
    optics_gfx_rect prev_clip;
    /* Snapshot of `prev_clip` captured during `optics_ui_end` before any
     * activation overwrites `prev_clip`, keeping `optics_ui_damage_rects`
     * order-independent with respect to `optics_ui_snapshot_activate`. */
    optics_gfx_rect damage_prev_clip;
    optics_ui_band prev_band;
    uint32_t prev_band_order;

    /* Activated-snapshot visual baseline (updated only by
     * `optics_ui_snapshot_activate`). Comparing the current frame directly
     * against these fields makes damage and `optics_ui_frame_needs_repaint`
     * track what is actually on screen across skipped or reverted frames. */
    uint64_t presented_incarnation;
    uint32_t presented_cmd_hash;
    uint32_t presented_child_hash;
    float presented_opacity;
    float presented_hover_t;
    float presented_active_t;

    /* Previous-build baseline for `cached_dl` invalidation (`visual_revision`).
     * Distinct from the activated baseline so a compiled-but-unactivated
     * snapshot can never poison a later build that reverts to the screen state. */
    bool has_last_build;
    optics_gfx_rect last_final_rect;
    bool last_has_frame_clip;
    optics_gfx_rect last_child_clip;
    optics_ui_band last_band;
    uint32_t last_band_order;

    /* Cached DisplayList for static subtrees (ADR-0094) */
    optics_gfx_display_list *cached_dl;
    optics_gfx_rect cached_clip;
    uint64_t visual_revision, cached_revision;
    float cached_scale;

    /* persistent per-node user state (optics_ui_node_state); `state_bytes`
     * and `state_release` are its fixed type, bound at first allocation */
    void *state;
    size_t state_bytes;
    optics_ui_node_release_fn state_release;

    /* skin scratch (ADR-0061 item 9): four retained floats for caller-owned
     * skins (a spring's position/velocity), exposed via optics_ui_skin_scratch.
     * Persistent like `state`: zeroed by the store_touch memset at creation,
     * deliberately NOT cleared by optics_ui__node_reset_frame, and freed with the
     * node by the ADR-0038 GC. Mechanism, not animation — the library stores
     * but never integrates. */
    float skin_scratch[OPTICS_UI_SKIN_SCRATCH_FLOATS];

    /* Persistent subtree memoization cache (core/memo.c). Allocated lazily
     * only for memo containers and freed in optics_ui__node_free via
     * `memo_free` so store.c stays decoupled from memo.c. */
    optics_ui__memo_cache *memo;
    void (*memo_free)(optics_ui *ui, optics_ui__memo_cache *memo);
};

/* Single definition of placed-node hit transparency shared by snapshot
 * capture (hit-testing/occlusion) and cursor resolution (ADR-0060, ADR-0229). */
static inline bool optics_ui__place_hit_transparent(optics_ui_band band, optics_ui_place_mode mode,
                                                    bool interactive) {
    return !interactive && (band == OPTICS_UI_BAND_BACKDROP || band == OPTICS_UI_BAND_TOOLTIP ||
                            mode == OPTICS_UI_PLACE_TOOLTIP);
}

/* Node lookup and construction. */
optics_ui_node *optics_ui__store_find(const optics_ui *ui, optics_ui_id id);
optics_ui_node *optics_ui__store_touch(optics_ui *ui,
                                       optics_ui_id id); /* find-or-create, frame-reset */

/* node (node.c) */
void optics_ui__node_reset_frame(optics_ui_node *n);
void optics_ui__memo_free(optics_ui *ui, optics_ui__memo_cache *memo);

/* Release the immutable child-list cache owned by this node. */
void optics_ui__node_release_cache(optics_ui *ui, optics_ui_node *n);
/* Run the state destructor, then free state and node (ADR-0198). The only
 * path by which a node leaves memory: reap and store teardown both use it. */
void optics_ui__node_free(optics_ui *ui, optics_ui_node *n);

optics_ui_response optics_ui__button(optics_ui *ui, const optics_ui_button_opts *opts,
                                     optics_ui_button_join join);

#endif
