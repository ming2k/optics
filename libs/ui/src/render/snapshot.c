/* Snapshot ownership, publication and hit testing of the presented tree. */
#include "../input/input.h"
#include "../internal.h"
#include "../store/store.h"
#include "paint_bounds.h"
#include "replay.h"
#include <stdatomic.h>

typedef struct snapshot_node {
    optics_ui_id id, semantic_parent;
    uint64_t incarnation;
    uint32_t cmd_hash, child_hash;
    float opacity, hover_t, active_t;
    optics_gfx_rect bounds, clip;
    /* The pixels this node's own draw commands covered, resolved against
     * `bounds` at capture time (ADR-0144). `bounds` is where layout put the
     * node — for a stretched label that is the whole column — so it cannot
     * describe a vacated region. Captured while the command list is still
     * alive, and kept as a plain value so it survives the per-frame arena. */
    optics_gfx_rect paint_bounds;
    /* The clip this node imposed on its children, and the band it was composited
     * into (ADR-0149). Persisted here because the next frame's change detection
     * must compare against what was *presented*, not against what was merely
     * built — a frame that is built and then superseded never reached the screen,
     * so its clip and band are not the baseline. */
    optics_gfx_rect child_clip;
    optics_ui_scroll_geometry scroll;
    bool is_scroll;
    optics_ui_semantics semantics;
    optics_ui_hit_order order;
    bool has_frame_clip, hit_transparent;
    size_t next_occluder;
} snapshot_node;

struct optics_ui_scene_snapshot {
    atomic_uint ref_count;
    /* Retained device, for allocation attribution and ledger settlement
     * (ADR-0135). Deliberately NOT a `ui *`: a snapshot's last release can
     * happen after `optics_ui_release` (a host may hold a reference), so reaching
     * back through the context would be a use-after-free. The device is
     * refcounted and outlives the context, which is exactly the lifetime the
     * snapshot needs. */
    optics_gfx_device *device;
    uint64_t generation;
    optics_gfx_display_list *display_list;
    /* The caret phase this snapshot paints, captured at build time
     * (ADR-0151). Activation records it as "what is on screen", which is
     * what the next frame's phase comparison is made against. */
    bool caret_visible;
    /* The theme background colour this snapshot was built against. Hosts clear
     * the surface to `theme.color_bg`, which no widget draw command paints, so
     * activation records it alongside the node state for background damage. */
    optics_gfx_color bg_color;
    uint64_t owner_identity;
    snapshot_node *nodes;
    char *semantics_blob;
    size_t node_count, occluder_head;
};

static optics_gfx_result capture_metadata(optics_ui *ui, optics_ui_scene_snapshot *snapshot);

/* Record a diagnostic for a failure ui detected itself (ADR-0153).
 *
 * gfx's slot is thread-local and is what every binding reads, so a ui-side
 * rejection that did not write it left the *previous* gfx diagnostic in place —
 * a different function, a different cause, or nothing. That is worse than no
 * detail: a reader would chase the wrong code path. Recording here keeps the
 * slot describing the failure the caller just received. */
#define OPTICS_UI_DIAG(result_, message_)                                                          \
    do {                                                                                           \
        optics_gfx_set_diagnostic(&(optics_gfx_error_info){.code = (result_),                      \
                                                           .function = __func__,                   \
                                                           .file = __FILE__,                       \
                                                           .line = __LINE__,                       \
                                                           .message = (message_)});                \
    } while (0)

optics_gfx_result optics_ui_snapshot_create(optics_ui *ui,
                                            optics_ui_scene_snapshot **out_snapshot) {
    if (!out_snapshot) {
        OPTICS_UI_DIAG(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                       "optics_ui_snapshot_create needs an output slot");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    *out_snapshot = nullptr;
    if (!ui) {
        OPTICS_UI_DIAG(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                       "optics_ui_snapshot_create needs a live ui context");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (ui->building) {
        OPTICS_UI_DIAG(OPTICS_GFX_ERROR_INVALID_STATE,
                       "optics_ui_snapshot_create called while a frame is being built");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    if (!ui->generation) {
        OPTICS_UI_DIAG(OPTICS_GFX_ERROR_INVALID_STATE,
                       "optics_ui_snapshot_create called before any frame was built");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    optics_ui_scene_snapshot *s = optics_ui__alloc_by_device(ui->device, sizeof(*s));
    if (!s) {
        OPTICS_UI_DIAG(OPTICS_GFX_ERROR_OUT_OF_MEMORY, "could not allocate a scene snapshot");
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    atomic_init(&s->ref_count, 1u);
    s->device = optics_gfx_device_retain(ui->device);
    s->owner_identity = ui->identity;
    s->occluder_head = SIZE_MAX;
    /* Capture the phase this snapshot paints (ADR-0151). Taken here rather
     * than read back from the context at activation: the context may have
     * advanced its clock (and built a newer snapshot) by the time this one is
     * presented, and the pixels being published are this snapshot's. */
    s->caret_visible = ui->caret_visible;
    s->bg_color = ui->theme.color_bg;
    optics_gfx_result result = capture_metadata(ui, s);
    if (result == OPTICS_GFX_OK)
        result = optics_ui__compile_visuals(ui, &s->display_list);
    if (result != OPTICS_GFX_OK) {
        optics_ui_snapshot_release(s);
        return result;
    }
    s->generation = ui->generation;
    *out_snapshot = s;
    return OPTICS_GFX_OK;
}

const optics_gfx_display_list *
optics_ui_snapshot_display_list(const optics_ui_scene_snapshot *snapshot) {
    return snapshot ? snapshot->display_list : nullptr;
}

optics_ui_scene_snapshot *optics_ui_snapshot_retain(optics_ui_scene_snapshot *snapshot) {
    if (snapshot)
        atomic_fetch_add_explicit(&snapshot->ref_count, 1u, memory_order_relaxed);
    return snapshot;
}

void optics_ui_snapshot_release(optics_ui_scene_snapshot *snapshot) {
    if (!snapshot)
        return;
    if (atomic_fetch_sub_explicit(&snapshot->ref_count, 1u, memory_order_acq_rel) != 1u)
        return;
    if (snapshot->display_list)
        optics_gfx_display_list_release(snapshot->display_list);
    /* Order matters and is easy to get wrong: `snapshot` itself is about to be
     * freed, so its `device` field must be read into a local BEFORE the free,
     * and the device reference dropped AFTER — releasing it first left the
     * subsequent free reading a freed pointer, which is what this crash was. */
    optics_gfx_device *device = snapshot->device;
    optics_ui__free_by_device(device, snapshot->semantics_blob);
    optics_ui__free_by_device(device, snapshot->nodes);
    optics_ui__free_by_device(device, snapshot);
    if (device)
        optics_gfx_device_release(device);
}

uint64_t optics_ui_snapshot_generation(const optics_ui_scene_snapshot *snapshot) {
    return snapshot ? snapshot->generation : 0;
}

optics_gfx_result optics_ui_snapshot_submit(const optics_ui_scene_snapshot *snapshot,
                                            optics_gfx_canvas *canvas) {
    if (!snapshot || !canvas)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    return optics_gfx_canvas_submit_display_list(
        canvas, &(optics_gfx_canvas_submit_display_list_opts){.list = snapshot->display_list});
}

static size_t measure_semantics_bytes(const optics_ui_node *n) {
    if (!n)
        return 0;
    size_t total = 0;
    if (n->semantics.name)
        total += strlen(n->semantics.name) + 1u;
    if (n->semantics.value)
        total += strlen(n->semantics.value) + 1u;
    if (n->semantics.description)
        total += strlen(n->semantics.description) + 1u;
    for (const optics_ui_node *child = n->first_child; child; child = child->next_sibling)
        total += measure_semantics_bytes(child);
    return total;
}

static const char *pack_semantics_str(char **cursor, const char *src) {
    if (!src)
        return nullptr;
    size_t len = strlen(src) + 1u;
    char *dst = *cursor;
    memcpy(dst, src, len);
    *cursor = dst + len;
    return dst;
}

static optics_gfx_result capture_node(optics_ui *ui, optics_ui_scene_snapshot *s, size_t node_cap,
                                      optics_ui_node *n, char **sem_cursor, optics_gfx_rect clip,
                                      optics_ui_id semantic_parent, optics_ui_band band,
                                      uint32_t order, bool hit_transparent) {
    if (!n)
        return OPTICS_GFX_OK;
    if (s->node_count >= node_cap)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    if (n->place == OPTICS_UI_PLACE_ABS) {
        clip = n->has_place_bounds ? n->place_bounds : (optics_gfx_rect){-1e6f, -1e6f, 2e6f, 2e6f};
        band = n->band;
        hit_transparent = optics_ui__place_hit_transparent(band, n->mode, n->interactive);
        order = n->band_order;
    }
    /* The scoped clip is a build-time stamp that survives ABS placement. The
     * snapshot's `clip` is both the hit region and the child inheritance, so
     * intersecting it here makes rendering and hit-testing agree. */
    if (n->has_frame_clip)
        clip = optics_ui__rect_intersect(clip, n->frame_clip);
    snapshot_node *entry = &s->nodes[s->node_count++];
    *entry = (snapshot_node){
        .id = n->id,
        .incarnation = n->incarnation,
        .cmd_hash = n->cmd_hash,
        .child_hash = n->child_hash,
        .opacity = n->opacity,
        .hover_t = n->hover_t,
        .active_t = n->active_t,
        .bounds = n->final_rect,
        .paint_bounds = optics_ui__node_paint_bounds(n),
        .child_clip = optics_ui__node_child_clip(n),
        .clip = clip,
        .semantic_parent = semantic_parent,
        .order = {band, order, n->place == OPTICS_UI_PLACE_SPLIT},
        .has_frame_clip = n->has_frame_clip,
        .hit_transparent =
            hit_transparent || (n->place == OPTICS_UI_PLACE_SPLIT && n->box_disabled),
        .semantics = {.role = n->semantics.role, .flags = n->semantics.flags},
    };
    if (n->is_scroll) {
        const optics_ui_scroll_state *ss =
            n->state_bytes == sizeof(optics_ui_scroll_state) ? n->state : nullptr;
        if (ss) {
            float width = ui->theme.scrollbar_width;
            float edge = optics_ui__scrollbar_edge_inset(&ui->theme);
            float track_y = 0.0f, track_h = 0.0f;
            optics_ui__scrollbar_track_span(n->final_rect.h, edge, &track_y, &track_h);
            float x = n->final_rect.x + fmaxf(n->final_rect.w - width - edge, 0.0f);
            entry->is_scroll = true;
            entry->scroll = (optics_ui_scroll_geometry){
                .thumb = {x, n->final_rect.y + ss->thumb_y, width, ss->thumb_h},
                .track = {x, n->final_rect.y + track_y, width, track_h},
                .offset_y = ss->offset_y,
                .track_len = ss->track_len,
                .scroll_range = ss->scroll_range,
            };
        }
    }
    if (!entry->hit_transparent && (n->place == OPTICS_UI_PLACE_ABS || entry->order.split_handle)) {
        entry->next_occluder = s->occluder_head;
        s->occluder_head = s->node_count - 1;
    }
    /* Every string the snapshot publishes is owned by the snapshot's single
     * contiguous semantics_blob: the arena ui built it from is reset at the
     * next optics_ui_begin, and the accessibility walk runs against this
     * snapshot long after that. Packing into one allocation avoids 3*N
     * per-frame strdup/free calls. */
    entry->semantics.name = pack_semantics_str(sem_cursor, n->semantics.name);
    entry->semantics.value = pack_semantics_str(sem_cursor, n->semantics.value);
    entry->semantics.description = pack_semantics_str(sem_cursor, n->semantics.description);
    if (n->semantics.role != OPTICS_UI_ROLE_NONE)
        semantic_parent = n->id;
    if (n->is_scroll) {
        optics_gfx_rect viewport = optics_ui__scroll_clip_rect(n->final_rect, n->scroll_gutter);
        clip = optics_ui__rect_intersect(clip, viewport);
    }
    for (optics_ui_node *child = n->first_child; child; child = child->next_sibling) {
        optics_gfx_result result = capture_node(ui, s, node_cap, child, sem_cursor, clip,
                                                semantic_parent, band, order, hit_transparent);
        if (result != OPTICS_GFX_OK)
            return result;
    }
    return OPTICS_GFX_OK;
}

static optics_gfx_result capture_metadata(optics_ui *ui, optics_ui_scene_snapshot *snapshot) {
    if (!ui->root)
        return OPTICS_GFX_OK;
    const size_t node_cap = ui->store.count;
    snapshot->nodes = optics_ui__alloc_by_device(ui->device, node_cap * sizeof(*snapshot->nodes));
    if (!snapshot->nodes)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    size_t sem_bytes = measure_semantics_bytes(ui->root);
    if (sem_bytes > 0) {
        snapshot->semantics_blob = optics_ui__alloc_by_device(ui->device, sem_bytes);
        if (!snapshot->semantics_blob)
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    char *sem_cursor = snapshot->semantics_blob;
    return capture_node(ui, snapshot, node_cap, ui->root, &sem_cursor,
                        (optics_gfx_rect){-1e6f, -1e6f, 2e6f, 2e6f}, 0, OPTICS_UI_BAND_BASE, 0,
                        false);
}

optics_gfx_result optics_ui_snapshot_activate(optics_ui *ui, optics_ui_scene_snapshot *snapshot) {
    if (!ui || !snapshot) {
        OPTICS_UI_DIAG(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                       "optics_ui_snapshot_activate needs both a ui and a snapshot");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (ui->building) {
        OPTICS_UI_DIAG(OPTICS_GFX_ERROR_INVALID_STATE,
                       "optics_ui_snapshot_activate called while a frame is being built");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    if (snapshot->owner_identity != ui->identity) {
        OPTICS_UI_DIAG(OPTICS_GFX_ERROR_INVALID_STATE,
                       "snapshot belongs to a different ui context");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    if (snapshot->generation > ui->generation) {
        OPTICS_UI_DIAG(
            OPTICS_GFX_ERROR_INVALID_STATE,
            optics_gfx_diagnostic_format("snapshot generation %llu is newer than the context's "
                                         "%llu",
                                         (unsigned long long)snapshot->generation,
                                         (unsigned long long)ui->generation));
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    if (snapshot->generation < ui->last_presented_generation) {
        OPTICS_UI_DIAG(
            OPTICS_GFX_ERROR_INVALID_STATE,
            optics_gfx_diagnostic_format("snapshot generation %llu predates the last presented "
                                         "%llu (stale snapshot)",
                                         (unsigned long long)snapshot->generation,
                                         (unsigned long long)ui->last_presented_generation));
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    optics_ui_scene_snapshot *retained = optics_ui_snapshot_retain(snapshot);
    optics_ui_snapshot_release(ui->presented_snapshot);
    ui->presented_snapshot = retained;
    ui->last_presented_generation = snapshot->generation;
    uint32_t cursor = ui->store.live_head;
    optics_ui_node *live;
    while ((live = optics_ui__store_next(&ui->store, &cursor))) {
        live->has_prev = false;
        /* Reset presented presence before restoring from `snapshot` so
         * `has_render_rect` strictly reflects membership in the newly
         * activated snapshot, even across pipelined or pinned hide/show
         * transitions. */
        live->has_render_rect = false;
    }
    for (size_t i = 0; i < snapshot->node_count; i++) {
        const snapshot_node *entry = &snapshot->nodes[i];
        optics_ui_node *n = optics_ui__store_find(ui, entry->id);
        if (!n || n->incarnation != entry->incarnation)
            continue;
        n->render_rect = entry->bounds;
        n->render_paint_rect = entry->paint_bounds;
        n->has_render_rect = true;
        /* Presentation is the moment "what is on screen" becomes true, so the
         * clip, band, and visual state this snapshot imposed are what the next
         * change detection compares against (ADR-0149, ADR-0229). Advancing
         * them at build time would compare against a frame the user never saw. */
        n->prev_clip = entry->child_clip;
        n->presented_frame_clip = entry->has_frame_clip;
        n->prev_band = entry->order.band;
        n->prev_band_order = entry->order.index;
        n->presented_incarnation = entry->incarnation;
        n->presented_cmd_hash = entry->cmd_hash;
        n->presented_child_hash = entry->child_hash;
        n->presented_opacity = entry->opacity;
        n->presented_hover_t = entry->hover_t;
        n->presented_active_t = entry->active_t;
        if (n->phase != OPTICS_UI_NODE_LEAVING) {
            n->prev_rect = entry->bounds;
            n->presented_index = i;
            n->has_prev = true;
        }
    }
    /* Presentation is what makes a caret phase real (ADR-0151). Recording it
     * here — not at build time — is what lets a skipped frame keep its damage
     * pending: the next build compares its phase against the one the user is
     * actually looking at. */
    ui->caret_presented_visible = snapshot->caret_visible;
    ui->presented_bg = snapshot->bg_color;
    ui->has_presented_bg = true;
    return OPTICS_GFX_OK;
}

static const snapshot_node *presented_node(const optics_ui_node *n) {
    if (!n || !n->has_prev || !n->ui->presented_snapshot)
        return nullptr;
    const optics_ui_scene_snapshot *s = n->ui->presented_snapshot;
    if (n->presented_index >= s->node_count)
        return nullptr;
    const snapshot_node *entry = &s->nodes[n->presented_index];
    return entry->id == n->id && entry->incarnation == n->incarnation ? entry : nullptr;
}

bool optics_ui__snapshot_scroll_geometry(const optics_ui_node *n, optics_ui_scroll_geometry *out) {
    const snapshot_node *entry = presented_node(n);
    if (!entry || !entry->is_scroll || !out)
        return false;
    *out = entry->scroll;
    return true;
}

bool optics_ui__snapshot_point_clipped(const optics_ui_node *n, optics_gfx_point p) {
    const snapshot_node *entry = presented_node(n);
    return !entry || !optics_ui__point_in(p, entry->clip);
}

static bool hit_above(const snapshot_node *a, const snapshot_node *b) {
    return optics_ui__hit_above(a->order, b->order, a > b);
}

bool optics_ui__widget_occluded(const optics_ui *ui, const optics_ui_node *n) {
    const snapshot_node *entry = presented_node(n);
    if (!entry || entry->hit_transparent)
        return true;
    const optics_ui_scene_snapshot *s = ui->presented_snapshot;
    for (size_t i = s->occluder_head; i != SIZE_MAX; i = s->nodes[i].next_occluder) {
        const snapshot_node *above = &s->nodes[i];
        if (hit_above(above, entry) && optics_ui__point_in(ui->input.cursor, above->bounds) &&
            optics_ui__point_in(ui->input.cursor, above->clip))
            return true;
    }
    return false;
}

void optics_ui_snapshot_accessibility_walk(const optics_ui_scene_snapshot *snapshot,
                                           optics_ui_a11y_visit_fn visit, void *user) {
    if (!snapshot || !visit)
        return;
    for (size_t i = 0; i < snapshot->node_count; i++) {
        const snapshot_node *entry = &snapshot->nodes[i];
        if (entry->semantics.role != OPTICS_UI_ROLE_NONE)
            visit(&entry->semantics, entry->bounds, entry->id, entry->semantic_parent, user);
    }
}

optics_ui_node *optics_ui_node_at(optics_ui *ui, optics_gfx_point p) {
    if (!ui || !ui->presented_snapshot)
        return nullptr;
    const optics_ui_scene_snapshot *s = ui->presented_snapshot;

    const snapshot_node *best = nullptr;
    for (size_t i = 0; i < s->node_count; ++i) {
        const snapshot_node *e = &s->nodes[i];
        if (e->hit_transparent)
            continue;
        if (!optics_ui__point_in(p, e->bounds) || !optics_ui__point_in(p, e->clip))
            continue;
        if (!best || hit_above(e, best))
            best = e;
    }
    return best ? optics_ui__store_find(ui, best->id) : nullptr;
}
