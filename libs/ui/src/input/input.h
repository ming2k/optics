#ifndef OPTICS_UI_INPUT_INPUT_H
#define OPTICS_UI_INPUT_INPUT_H

#include "../store/node.h"

/* Live cursor selection and snapshot hit testing follow the same paint order.
 * The caller breaks ties by traversal order. */
typedef struct optics_ui_hit_order {
    optics_ui_band band;
    uint32_t index;
    bool split_handle;
} optics_ui_hit_order;

static inline unsigned optics_ui__band_rank(optics_ui_band band) {
    return band == OPTICS_UI_BAND_BACKDROP ? 0 : band == OPTICS_UI_BAND_BASE ? 1 : (unsigned)band;
}

static inline bool optics_ui__hit_above(optics_ui_hit_order a, optics_ui_hit_order b, bool later) {
    if (a.band != b.band)
        return optics_ui__band_rank(a.band) > optics_ui__band_rank(b.band);
    if (a.index != b.index)
        return a.index > b.index;
    if (a.split_handle != b.split_handle)
        return a.split_handle;
    return later;
}

/* input / interaction (input.c, focus.c) */
optics_ui_response optics_ui__interact(optics_ui *ui, optics_ui_node *n, bool focusable,
                                       bool tab_stop, bool disabled);
void optics_ui__cursor_resolve(optics_ui *ui);
static inline void optics_ui__node_set_cursor(optics_ui_node *n, optics_ui_cursor_hint hint) {
    if (n) {
        n->cursor_hint = hint;
        n->has_cursor_hint = true;
    }
}
void optics_ui__focus_tab(optics_ui *ui);

/* Semantic interaction feedback helpers (input/feedback.c, ADR-0213). */
void optics_ui__feedback_push(optics_ui *ui, optics_ui_feedback_kind kind, optics_ui_id id,
                              optics_ui_role role, uint32_t tag, float value);
void optics_ui__feedback_replace(optics_ui *ui, optics_ui_id id, optics_ui_feedback_kind from_kind,
                                 optics_ui_feedback_kind to_kind);
void optics_ui__feedback_drop(optics_ui *ui, optics_ui_id id, optics_ui_feedback_kind kind);
void optics_ui__feedback_resolve_roles(optics_ui *ui);

/* clipboard + IME (clipboard.c, ADR-0036) — internal helpers for text
 * widgets (a single-line text input is the intended consumer). */
void optics_ui__set_caret_rect(optics_ui *ui, optics_gfx_rect r);
/* The focused text widget pushes its surrounding-text context every frame
 * (borrowed buffer; see optics_ui_text_context in ui.h). */
void optics_ui__set_text_context(optics_ui *ui, const char *utf8, uint32_t len, uint32_t cursor,
                                 bool multiline);
/* Borrow + clear any pending paste. Returns NULL when none. The buffer
 * is valid for the rest of the frame. */
const char *optics_ui__take_paste(optics_ui *ui, uint32_t *out_len);

/* True when a node emitted ABOVE the widget — a strictly-higher band, or
 * the same band with a strictly greater registration index — covers the
 * cursor: occlusion *is* the reversed global emission order (ADR-0060; the
 * old eclipse mechanism is deleted). Also true for widgets inside a
 * hit-transparent BACKDROP node. Widgets with their own hit-testing (table
 * rows, scrollbars, wheel routing) must check this in addition to
 * optics_ui__interact so placed nodes above them swallow the interaction too. */
bool optics_ui__widget_occluded(const optics_ui *ui, const optics_ui_node *n);
bool optics_ui__snapshot_point_clipped(const optics_ui_node *n, optics_gfx_point p);
/* True when point `p` falls outside the viewport of any scroll ancestor
 * of `n`. Scroll containers clip their children's RENDERING to the
 * viewport; hit-testing must apply the same clip, otherwise children
 * scrolled out of view stay hoverable/clickable through whatever is
 * painted over them (a queue item folded below the viewport edge
 * reacting under the player bar). ABS ancestors escape ancestor clips
 * (ADR-0060), so the walk stops at the nearest ABS node. Every
 * interactive hit-test must consult this in addition to the widget's
 * own rect. */
bool optics_ui__point_clipped_by_scroll(const optics_ui_node *n, optics_gfx_point p);

#endif
