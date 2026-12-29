#ifndef OPTICS_UI_LAYOUT_SCROLL_H
#define OPTICS_UI_LAYOUT_SCROLL_H

#include "../store/node.h"
#include <math.h>

/* ------------------------------------------------------------------ */
/*  Scroll state (shared between scroll.c and solve.c)                */
/* ------------------------------------------------------------------ */

/* Predict the visible slice before scroll_end applies the pending input. */
float optics_ui__scroll_rows_y(optics_ui *ui, float stride);

typedef struct optics_ui_scroll_geometry {
    optics_gfx_rect thumb, track;
    float offset_y, track_len, scroll_range;
} optics_ui_scroll_geometry;

#define OPTICS_UI_SCROLLBAR_HOLD_S 0.85f

typedef struct optics_ui_scroll_state {
    float offset_x, offset_y; /* persistent scroll offsets */
    /* Pending layout geometry; input reads activated snapshot geometry. */
    float thumb_y, thumb_h;  /* thumb position & height in node-local space */
    float track_len;         /* draggable track length */
    float scroll_range;      /* max scroll offset */
    bool dragging;           /* thumb is being dragged */
    float drag_start_offset; /* offset_y when drag began */
    float drag_start_y;      /* cursor.y when drag began */
    float drag_ratio;        /* presented content/track ratio when drag began */
    bool hovering;           /* cursor over the track this frame (hover styling) */
    /* OPTICS_UI_SCROLL_ANCHOR_END bookkeeping: the offset the last clamp
     * settled on (anything else is a user move this frame), and whether the
     * user has scrolled away from the end. Zeroed state = following. */
    float settled_y;
    bool end_detached;
    /* Per-container auto-hide overlay scrollbar state (active when
     * theme.scrollbar_auto_hide is true). Zeroed state = hidden at rest. */
    float activity_hold_s;
    float visibility;
    float prev_offset_x, prev_offset_y;
    bool has_prev_offset;
    /* Clamped scrollable ranges persisted by layout/solve.c so direct touch
     * drag scrolling works even when scrollbar chrome is hidden (ADR-0230). */
    float max_scroll_x, max_scroll_y;
    /* Direct-manipulation touch drag + momentum fling state (ADR-0230). */
    bool touch_scrolling;
    uint8_t touch_axes; /* nonzero while tracking a contact */
    float touch_last_x, touch_last_y;
    float vel_x, vel_y;
} optics_ui_scroll_state;

/* Scrollbar geometry helpers shared across flex layout (gutter reservation),
 * skin/scrollbar.c (drawing), and render/snapshot.c (hit-testing) so visual
 * placement, content clearance, and pointer targeting share one source of truth. */
static inline float optics_ui__scrollbar_edge_inset(const optics_ui_theme *t) {
    return (t && isfinite(t->scrollbar_edge_inset) && t->scrollbar_edge_inset > 0.0f)
               ? t->scrollbar_edge_inset
               : 0.0f;
}

static inline void optics_ui__scrollbar_track_span(float box_h, float edge_inset, float *out_y,
                                                   float *out_h) {
    float track_y = edge_inset;
    float track_h = fmaxf(box_h - 2.0f * edge_inset, 0.0f);
    if (track_h < 4.0f) {
        track_y = 0.0f;
        track_h = box_h;
    }
    *out_y = track_y;
    *out_h = track_h;
}

static inline float optics_ui__scrollbar_content_gap(const optics_ui_theme *t) {
    return (t && isfinite(t->scrollbar_content_gap) && t->scrollbar_content_gap > 0.0f)
               ? t->scrollbar_content_gap
               : 0.0f;
}

static inline float optics_ui__scrollbar_reserve(const optics_ui_theme *t) {
    if (!t || !(t->scrollbar_width > 0.0f))
        return 0.0f;
    return t->scrollbar_width + optics_ui__scrollbar_edge_inset(t) +
           optics_ui__scrollbar_content_gap(t);
}

/* Clip rect for a scrolling container: spans the full vertical and leading
 * bounds so content glides cleanly through scroll padding, trimmed on the
 * trailing edge by `scroll_gutter` so overflowing children never paint into
 * the scrollbar gap or under the thumb. */
static inline optics_gfx_rect optics_ui__scroll_clip_rect(optics_gfx_rect box,
                                                          float scroll_gutter) {
    return (optics_gfx_rect){box.x, box.y, fmaxf(0.0f, box.w - scroll_gutter), box.h};
}

/* Sub-half-pixel residual between solved content and viewport extents is
 * floating-point cancellation (e.g. fractional display coordinates), not
 * scrollable overflow. All four scroll stages (measure, arrange, clamp,
 * and scrollbar emission) share this predicate so gutter reservation,
 * scroll clamping, and thumb visibility never disagree. */
#define OPTICS_UI_SCROLL_OVERFLOW_EPS 0.5f

[[nodiscard]] static inline bool optics_ui__scroll_overflows(float content, float viewport) {
    return content - viewport > OPTICS_UI_SCROLL_OVERFLOW_EPS;
}

/* Content extent of a scroll container: the bounding box of its FLOW
 * children, seeded from the first flow child so ABS subtrees (ADR-0060)
 * and large single-frame wheel deltas never inflate the scrollable range.
 * Shared between layout/solve.c (clamping) and skin/scrollbar.c (chrome). */
[[nodiscard]] static inline bool optics_ui__scroll_flow_extent(const optics_ui_node *n,
                                                               optics_gfx_point *out) {
    const optics_ui_node *seed = nullptr;
    for (const optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        if (c->place == OPTICS_UI_PLACE_FLOW) {
            seed = c;
            break;
        }
    }
    if (!seed)
        return false;
    float min_x = seed->final_rect.x;
    float min_y = seed->final_rect.y;
    float max_x = min_x + seed->final_rect.w;
    float max_y = min_y + seed->final_rect.h;
    for (const optics_ui_node *c = seed->next_sibling; c; c = c->next_sibling) {
        if (c->place != OPTICS_UI_PLACE_FLOW)
            continue;
        const optics_gfx_rect r = c->final_rect;
        if (r.x < min_x)
            min_x = r.x;
        if (r.y < min_y)
            min_y = r.y;
        if (r.x + r.w > max_x)
            max_x = r.x + r.w;
        if (r.y + r.h > max_y)
            max_y = r.y + r.h;
    }
    *out = (optics_gfx_point){max_x - min_x, max_y - min_y};
    return true;
}

bool optics_ui__snapshot_scroll_geometry(const optics_ui_node *n, optics_ui_scroll_geometry *out);

#endif
