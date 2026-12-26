/* nav.c — navigation stack over opaque route indices (ADR-0188).
 *
 * The host owns the route table and the meaning of each index. This module
 * owns only the history, the focus save/restore across a route change, and the
 * edge signal a host uses to start a transition or announce the new page.
 *
 * The stack lives in the nav scope's retained node state, so it survives
 * frames without a host-side struct and is reaped with the node (ADR-0038).
 * What a route owns stays with the host; nav_end reports the routes the
 * history can still reach, so the host disposes the rest (ADR-0198).
 */

#include "../internal.h"
#include "../store/node.h"
#include <optics/ui/patterns.h>

#include <string.h>

typedef struct optics_ui_nav_entry {
    uint32_t route;
    optics_ui_id focus; /* keyboard focus saved when this entry was left */
} optics_ui_nav_entry;

typedef struct optics_ui_nav_state {
    uint32_t route_count;
    uint32_t depth;  /* number of valid entries, 1..OPTICS_UI_NAV_MAX_DEPTH */
    uint32_t cursor; /* index of the current entry */
    optics_ui_nav_entry entries[OPTICS_UI_NAV_MAX_DEPTH];

    /* Frame-scoped plumbing: set by nav_begin, cleared by nav_end. The
     * navigation commands may only run inside that window. */
    uint32_t *route_out;
    bool *out_back;
    bool *out_forward;
    bool *out_changed;
    const char *const *route_titles; /* frame-scoped; set by nav_begin */
    optics_ui_nav_reachable *out_reachable;
    void *outer; /* enclosing scope's state, restored by nav_end (nesting) */
    bool changed;
} optics_ui_nav_state;

static optics_ui_nav_state *nav_state_of(optics_ui *ui) {
    return ui ? (optics_ui_nav_state *)ui->nav_active : nullptr;
}

/* The distinct routes of the history, oldest entry first. A level, not an
 * edge: it is the whole answer every frame, whatever sequence of commands ran,
 * so a host reconciling against it cannot miss a route. O(depth^2) over at
 * most 16 entries, no allocation: the steady-state frame stays alloc-free. */
static void nav_report_reachable(const optics_ui_nav_state *st, optics_ui_nav_reachable *out) {
    out->count = 0;
    for (uint32_t i = 0; i < st->depth; i++) {
        const uint32_t route = st->entries[i].route;
        bool seen = false;
        for (uint32_t j = 0; j < out->count && !seen; j++)
            seen = out->routes[j] == route;
        if (!seen)
            out->routes[out->count++] = route;
    }
}

static void nav_publish(optics_ui_nav_state *st) {
    if (!st)
        return;
    if (st->route_out)
        *st->route_out = st->entries[st->cursor].route;
    if (st->out_back)
        *st->out_back = st->cursor > 0;
    if (st->out_forward)
        *st->out_forward = st->cursor + 1 < st->depth;
    if (st->out_changed)
        *st->out_changed = st->changed;
}

/* Save the focus of the entry being left, move the cursor to `index`, then
 * restore that entry's focus: a live, non-leaving node, else no focus. A
 * replace arrives at the cursor itself; nothing is left, so nothing is saved
 * and the fresh entry's empty focus clears the old page's. */
static void nav_arrive(optics_ui *ui, optics_ui_nav_state *st, uint32_t index) {
    if (index != st->cursor)
        st->entries[st->cursor].focus = ui->focused_id;
    st->cursor = index;

    const optics_ui_id saved = st->entries[st->cursor].focus;
    optics_ui_node *node = saved ? optics_ui_find(ui, saved) : nullptr;
    /* Focus is an id, not a node pointer: the arriving route rebuilds its
     * nodes later in this same frame. A node that still exists but is LEAVING
     * is therefore the normal case for "back"; an id that has been evicted
     * past the leave grace is the dead-id fallback. */
    optics_ui_set_focus(ui, node ? saved : 0);

    /* Announce the page the user landed on (ADR-0191). A route without a
     * title is silent rather than announcing an index nobody understands. */
    if (st->route_titles && st->entries[st->cursor].route < st->route_count) {
        const char *title = st->route_titles[st->entries[st->cursor].route];
        if (title && title[0])
            optics_ui_announce(ui, &(optics_ui_announce_opts){
                                       .text = title,
                                       .priority = OPTICS_UI_ANNOUNCEMENT_POLITE,
                                   });
    }

    st->changed = true;
    nav_publish(st);
}

OPTICS_UI_API bool optics_ui_nav_begin(optics_ui *ui, const optics_ui_nav_opts *opts) {
    if (!ui || !opts || !opts->route || opts->route_count == 0)
        return false;

    optics_ui_push_id(ui, opts->id ? opts->id : "nav");
    const optics_ui_id state_id = optics_ui_current_id(ui, "nav_state");
    optics_ui_node *state_node = optics_ui__store_touch(ui, state_id);
    optics_ui_nav_state *st = state_node ? (optics_ui_nav_state *)optics_ui_node_state(
                                               state_node, sizeof(optics_ui_nav_state), nullptr)
                                         : nullptr;
    if (!st) {
        optics_ui_pop_id(ui);
        return false;
    }

    /* A changed route table invalidates the history: indices no longer mean
     * what they meant. Start over rather than restore an unrelated page. */
    if (st->route_count != opts->route_count || st->depth == 0) {
        st->route_count = opts->route_count;
        st->depth = 1;
        st->cursor = 0;
        st->entries[0] = (optics_ui_nav_entry){.route = 0, .focus = 0};
    }

    st->route_out = opts->route;
    st->out_back = opts->out_back;
    st->out_forward = opts->out_forward;
    st->out_changed = opts->out_changed;
    st->route_titles = opts->route_titles;
    st->out_reachable = opts->out_reachable;
    st->changed = false;

    /* An out-of-range host value is clamped, never stored: the history must
     * stay inside the table the host promised. */
    uint32_t route = *opts->route;
    if (route >= st->route_count)
        route = 0;

    /* A host that wrote *route between frames (a deep link, a command-line
     * argument) has replaced the current entry, not pushed a new one. */
    if (st->entries[st->cursor].route != route) {
        st->entries[st->cursor].route = route;
        st->changed = true;
    }

    st->outer = ui->nav_active;
    ui->nav_active = st;
    nav_publish(st);

    optics_ui_layout_opts layout = opts->layout;
    layout.box.id = "nav_page";
    if (layout.box.flex == 0.0f)
        layout.box.flex = 1.0f; /* a page fills the space its host gives the nav scope */
    optics_ui_column_begin(ui, &layout);
    return true;
}

OPTICS_UI_API void optics_ui_nav_end(optics_ui *ui) {
    optics_ui_nav_state *st = nav_state_of(ui);
    if (!st)
        return;
    optics_ui_column_end(ui);
    if (st->out_reachable)
        nav_report_reachable(st, st->out_reachable);
    st->route_out = nullptr;
    st->out_back = nullptr;
    st->out_forward = nullptr;
    st->out_changed = nullptr;
    st->route_titles = nullptr;
    st->out_reachable = nullptr;
    ui->nav_active = st->outer;
    st->outer = nullptr;
    optics_ui_pop_id(ui);
}

OPTICS_UI_API bool optics_ui_nav_push(optics_ui *ui, uint32_t route) {
    optics_ui_nav_state *st = nav_state_of(ui);
    if (!st || route >= st->route_count)
        return false;

    st->entries[st->cursor].focus = ui->focused_id;
    st->depth = st->cursor + 1; /* a new push truncates the forward tail */

    if (st->depth >= OPTICS_UI_NAV_MAX_DEPTH) {
        /* Bounded history: drop the oldest entry rather than allocate. */
        memmove(&st->entries[0], &st->entries[1],
                sizeof(st->entries[0]) * (OPTICS_UI_NAV_MAX_DEPTH - 1));
        st->depth = OPTICS_UI_NAV_MAX_DEPTH - 1;
        st->cursor = st->depth - 1;
    }

    st->entries[st->depth] = (optics_ui_nav_entry){.route = route, .focus = 0};
    st->depth++;
    nav_arrive(ui, st, st->depth - 1);
    return true;
}

OPTICS_UI_API bool optics_ui_nav_replace(optics_ui *ui, uint32_t route) {
    optics_ui_nav_state *st = nav_state_of(ui);
    if (!st || route >= st->route_count)
        return false;

    st->entries[st->cursor] = (optics_ui_nav_entry){.route = route, .focus = 0};
    nav_arrive(ui, st, st->cursor);
    return true;
}

OPTICS_UI_API bool optics_ui_nav_back(optics_ui *ui) {
    optics_ui_nav_state *st = nav_state_of(ui);
    if (!st || st->cursor == 0)
        return false;
    nav_arrive(ui, st, st->cursor - 1);
    return true;
}

OPTICS_UI_API bool optics_ui_nav_forward(optics_ui *ui) {
    optics_ui_nav_state *st = nav_state_of(ui);
    if (!st || st->cursor + 1 >= st->depth)
        return false;
    nav_arrive(ui, st, st->cursor + 1);
    return true;
}
