#ifndef OPTICS_UI_STORE_STORE_H
#define OPTICS_UI_STORE_STORE_H

/* Store lifetime and live-list traversal. Widget code uses node.h. */
#include "../internal.h"
#include "node.h"

#define OPTICS_UI_DEFAULT_STORE_CAP 256u /* initial hash slots    */
#define OPTICS_UI_LEAVE_GRACE_FRAMES 8u  /* reap delay (ADR-0027) */

/* Shrink hysteresis (see optics_ui__store_reap): the load must stay under 1/8
 * of capacity for this many consecutive frames before the table halves,
 * so a frame-to-frame population wobble never rehashes. */
#define OPTICS_UI_STORE_SHRINK_FRAMES 300
/* Floor for shrinkage: below this the table stays put (the initial
 * capacity is small; rehash churn would outweigh the scan savings). */
#define OPTICS_UI_STORE_MIN_CAP 64

/* Live-list terminator (see ui_store). Slot 0 is a valid index, so the
 * sentinel cannot be 0. Shared with the damage walk, which scans the live list
 * for nodes that have left the child lists but still own on-screen pixels. */
#define OPTICS_UI_STORE_LINK_NONE UINT32_MAX

typedef struct optics_ui_store_slot {
    optics_ui_id id; /* 0 = empty */
    optics_ui_node *node;
    /* Live-list link (see store.c): index of the next occupied slot in
     * insertion order, OPTICS_UI_STORE_LINK_NONE at the tail. Stored per
     * slot so the table stays one flat array. */
    uint32_t next_live;
    uint32_t prev_live;
} optics_ui_store_slot;

/* Start with the store's live_head. Walking allows node updates, but
 * inserting or reaping nodes would invalidate the cursor. */
static inline optics_ui_node *optics_ui__store_next(const optics_ui_store *s, uint32_t *cursor) {
    if (*cursor == OPTICS_UI_STORE_LINK_NONE)
        return nullptr;
    const optics_ui_store_slot *slot = &s->slots[*cursor];
    *cursor = slot->next_live;
    return slot->node;
}

/* store (store.c) */
optics_gfx_result optics_ui__store_init(optics_ui *ui, uint32_t cap);
void optics_ui__store_destroy(optics_ui *ui);
void optics_ui__store_reap(optics_ui *ui); /* phase + GC at frame end */
/* Structural self-check of the store: power-of-two capacity, load < 3/4,
 * every node reachable from its home slot, no duplicate ids, and a live
 * list that threads each occupied slot exactly once. Returns the first
 * broken invariant, or nullptr. O(cap + probe lengths); for tests and
 * debug builds. */
const char *optics_ui__store_validate(const optics_ui *ui);
/* optics_ui__store_validate, aborting with the reason on failure. */
void optics_ui__store_check(const optics_ui *ui);
/* Debug builds validate the store at the end of every reap; override with
 * -DOPTICS_UI_STORE_VALIDATE=0/1. */
#ifndef OPTICS_UI_STORE_VALIDATE
#ifdef NDEBUG
#define OPTICS_UI_STORE_VALIDATE 0
#else
#define OPTICS_UI_STORE_VALIDATE 1
#endif
#endif

#endif
