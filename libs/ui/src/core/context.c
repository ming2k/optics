/* Context lifetime, persistent settings and public inspection (ADR-0024). */
#include "../../../context_alloc.h"
#include "../../../version.h"
#include "../internal.h"
#include "../render/ghost.h"
#include "../render/icon_mask.h"
#include "../render/icon_registry.h"
#include "../store/store.h"
#include <optics/gfx/observe.h>
#include <stdatomic.h>

OPTICS_DEFINE_VERSION(optics_ui, OPTICS_UI)

/* The platform's own text-editing convention (ADR-0202). The one place ui
 * looks at the platform: a preprocessor fact, not a windowing header. */
static optics_ui_key_convention native_key_convention(void) {
#if defined(__APPLE__)
    return OPTICS_UI_KEYS_MAC;
#else
    return OPTICS_UI_KEYS_PC;
#endif
}

optics_gfx_result optics_ui_create(const optics_ui_desc *desc, optics_ui **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;

    const optics_ui_desc d = desc ? *desc : (optics_ui_desc){};
    optics_ui *ui = optics_context_alloc(d.device, sizeof *ui, "ui/core", "context");
    if (!ui)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;

    static atomic_uint_fast64_t next_identity = 1;
    ui->identity = atomic_fetch_add_explicit(&next_identity, 1, memory_order_relaxed);
    ui->device = optics_gfx_device_retain(d.device);

    optics_ui_set_theme(ui, d.theme ? *d.theme : optics_ui_theme_default());
    ui->scale = (isfinite(d.scale) && d.scale > 0.0f) ? d.scale : 1.0f;
    ui->text_scale = (d.text_scale > 0.0f && isfinite(d.text_scale)) ? d.text_scale : 1.0f;
    ui->opacity = 1.0f;
    ui->tooltip.opacity = 1.0f;
    ui->clipboard = d.clipboard;
    ui->key_convention =
        (d.key_convention == OPTICS_UI_KEYS_PC || d.key_convention == OPTICS_UI_KEYS_MAC)
            ? d.key_convention
            : native_key_convention();
    ui->dnd_host = d.dnd;

    /* Caret blink clock defaults (ADR-0151). 530 ms is the platform
     * convention every toolkit converged on; the clock starts visible so the
     * first frame after focus shows a caret rather than a gap. The clock is
     * inactive until a *widget* claims the caret (`optics_ui__set_caret_rect`): a
     * host-owned caret has its own clock in the app, and driving it from here
     * as well would make ui report flips the app's painter never made. */
    ui->caret_blink_enabled = true;
    ui->caret_ui_owned = false;
    ui->caret_blink_period_s = (isfinite(d.caret_blink_period_s) && d.caret_blink_period_s > 0.0f)
                                   ? d.caret_blink_period_s
                                   : OPTICS_UI_CARET_BLINK_PERIOD_S;
    ui->caret_phase_s = 0.0f;
    ui->caret_visible = true;
    ui->caret_presented_visible = true;

    size_t arena_bytes = d.arena_bytes ? d.arena_bytes : OPTICS_UI_DEFAULT_ARENA_BYTES;
    optics_gfx_result r = optics_ui__arena_init(ui, &ui->arena, arena_bytes);
    if (r != OPTICS_GFX_OK)
        goto fail_arena;

    uint32_t cap = d.store_capacity ? d.store_capacity : OPTICS_UI_DEFAULT_STORE_CAP;
    r = optics_ui__store_init(ui, cap);
    if (r != OPTICS_GFX_OK)
        goto fail_store;

    /* Shared text engine (text). Always usable: it degrades to
     * monospace metrics internally when no shaping backend or font is
     * available, so widgets never branch on backend presence. Only fails
     * on allocation, which is non-fatal here (text simply stays blank). */
    if (optics_text_create(&(optics_text_desc){.device = ui->device, .scale = ui->scale},
                           &ui->text) != OPTICS_GFX_OK)
        ui->text = nullptr;

    /* Per-context vector icon registry and coverage-mask cache (ADR-0112). */
    optics_ui__icon_registry_init(ui);
    optics_ui__icon_mask_pool_init(ui);

    *out = ui;
    return OPTICS_GFX_OK;

fail_store:
    optics_gfx_arena_deinit(&ui->arena);
fail_arena:
    optics_context_free(d.device, ui, "ui/core", "context");
    optics_gfx_device_release(d.device);
    return r;
}

void optics_ui_release(optics_ui *ui) {
    if (!ui)
        return;
    optics_ui_snapshot_release(ui->presented_snapshot);
    optics_ui__frame_refs_release(ui); /* before the device the images belong to */
    /* Nodes die first. Their state was created during frames, after every
     * subsystem below, so its destructors (ADR-0198) run while text, icons,
     * ghosts and the device are all still alive: reverse order of creation. */
    optics_ui__store_destroy(ui);
    optics_ui__icon_mask_pool_destroy(ui);
    optics_ui__icon_registry_destroy(ui);
    optics_ui__ghost_destroy(ui);
    optics_text_release(ui->text); /* null-safe */
    optics_gfx_arena_deinit(&ui->arena);
    optics_gfx_device *device = ui->device;
    optics_context_free(device, ui, "ui/core", "context");
    if (device) {
        optics_gfx_observe_report_emit(device, OPTICS_GFX_SCOPE_CONTEXT);
        optics_gfx_device_release(device);
    }
}

void optics_ui_set_text_family(optics_ui *ui, optics_ui_text_family family) {
    if (!ui)
        return;
    ui->text_family = (int)family;
}

optics_ui_text_family optics_ui_get_text_family(const optics_ui *ui) {
    return ui ? (optics_ui_text_family)ui->text_family : OPTICS_UI_TEXT_FAMILY_DEFAULT;
}

optics_ui_key_convention optics_ui_get_key_convention(const optics_ui *ui) {
    return ui ? ui->key_convention : native_key_convention();
}

void optics_ui_set_scale(optics_ui *ui, float scale) {
    if (ui && isfinite(scale) && scale > 0.0f) {
        ui->scale = scale;
        optics_text_set_scale(ui->text, scale); /* null-safe */
    }
}

/* Accessibility text scale — see ui.h for the contract. Applied at the
 * resolved-style funnel (style.c) and the explicit-size entry points, so
 * measure/paint/caret stay in agreement with no further invalidation
 * plumbing: font sizes already ride the draw-command hash (drawlist.c),
 * so a factor change re-keys records automatically. */
void optics_ui_set_text_scale(optics_ui *ui, float factor) {
    if (ui && factor > 0.0f && isfinite(factor))
        ui->text_scale = factor;
}

float optics_ui_text_scale(const optics_ui *ui) {
    return ui ? ui->text_scale : 1.0f;
}

void optics_ui_set_language(optics_ui *ui, const char *bcp47) {
    if (ui)
        optics_text_set_language(ui->text, bcp47); /* null-safe */
}

const char *optics_ui_language(const optics_ui *ui) {
    return ui ? optics_text_language(ui->text) : nullptr;
}

float optics_ui_scale(const optics_ui *ui) {
    return ui ? ui->scale : 1.0f;
}

void optics_ui_set_reduced_motion(optics_ui *ui, bool reduced) {
    if (ui)
        ui->reduced_motion = reduced;
}
bool optics_ui_reduced_motion(const optics_ui *ui) {
    return ui && ui->reduced_motion;
}

optics_ui_node_motion optics_ui_node_motion_get(optics_ui *ui, const char *key) {
    if (!ui || !key || !key[0])
        return (optics_ui_node_motion){0.0f, 0.0f};
    optics_ui_id id = optics_ui_current_id(ui, key);
    optics_ui_node *n = optics_ui__store_find(ui, id);
    /* Queries run before opening the widget. A leaving incarnation still
     * occupies its store slot, but its motion belongs to the retired node. */
    if (!n || n->phase == OPTICS_UI_NODE_LEAVING)
        return (optics_ui_node_motion){0.0f, 0.0f};
    n->motion_observed = true;
    return (optics_ui_node_motion){.hover_t = n->hover_t, .active_t = n->active_t};
}

float optics_ui_approach(optics_ui *ui, const char *key, float target, float rate) {
    if (!ui || !key || !key[0])
        return target;
    optics_ui_id id = optics_ui_current_id(ui, key);
    optics_ui_node *n = optics_ui__store_touch(ui, id);
    if (!n)
        return target;
    if (!n->has_anim_value || ui->reduced_motion || rate <= 0.0f) {
        n->anim_value = target;
        n->has_anim_value = true;
        return target;
    }
    n->anim_value = optics_ui__approach(ui, n->anim_value, target, ui->input.dt_seconds, rate);
    return n->anim_value;
}

void optics_ui_set_focus(optics_ui *ui, optics_ui_id id) {
    if (ui) {
        ui->focused_id = id;
        /* Programmatic focus is not keyboard navigation: no focus ring
         * until the next Tab traversal (ADR-0058). */
        ui->focus_visible = false;
    }
}

void optics_ui_a11y_activate(optics_ui *ui, optics_ui_id id) {
    /* Record only; the next build's optics_ui__interact consumes it (ADR-0062).
     * A second call before the frame replaces the first — AT-SPI actions
     * are synchronous/sequential, so one pending slot is enough. */
    optics_ui_node *n = ui ? optics_ui__store_find(ui, id) : nullptr;
    if (n && n->has_prev && n->phase != OPTICS_UI_NODE_LEAVING)
        ui->a11y_activate_id = id;
}
optics_ui_id optics_ui_active(const optics_ui *ui) {
    return ui ? ui->active_id : 0;
}
bool optics_ui_focused(const optics_ui *ui, optics_ui_id id) {
    return ui && ui->focused_id == id;
}
optics_ui_response optics_ui_get_response(const optics_ui *ui) {
    return ui ? ui->last_response : (optics_ui_response){};
}
optics_ui_cursor_hint optics_ui_get_cursor_hint(const optics_ui *ui) {
    return ui ? ui->cursor_hint : OPTICS_UI_CURSOR_DEFAULT;
}
void optics_ui_set_control_cursor_policy(optics_ui *ui, optics_ui_cursor_policy policy) {
    if (ui)
        ui->control_cursor_policy = policy;
}
void optics_ui_set_cursor_hint(optics_ui *ui, optics_ui_cursor_hint hint) {
    if (ui) {
        ui->cursor_hint = hint;
        ui->cursor_hint_override = hint;
        ui->has_cursor_hint_override = true;
    }
}

optics_ui_node *optics_ui_root(optics_ui *ui) {
    return ui ? ui->root : nullptr;
}
optics_ui_node *optics_ui_find(optics_ui *ui, optics_ui_id id) {
    return ui ? optics_ui__store_find(ui, id) : nullptr;
}

uint64_t optics_ui_generation(const optics_ui *ui) {
    return ui ? ui->generation : 0;
}

uint64_t optics_ui_last_presented_generation(const optics_ui *ui) {
    return ui ? ui->last_presented_generation : 0;
}

/* ---- introspection (ADR-0189) ------------------------------------- */

bool optics_ui_get_stats(const optics_ui *ui, optics_ui_stats *out) {
    if (!ui || !out)
        return false;
    optics_text_stats tstats = {};
    if (ui->text)
        optics_text_get_stats(ui->text, &tstats);
    *out = (optics_ui_stats){
        .live_nodes = ui->store.count,
        .node_capacity = ui->store.cap,
        .damage_rects = ui->last_damage_rects,
        .arena_used = ui->arena.used,
        .arena_capacity = ui->arena.capacity,
        .style_depth = ui->style_top,
        .open_overlays = ui->open_transient_count,
        .overflow = ui->overflow,
        .duplicate_count = ui->duplicate_count,
        .duplicate_id = ui->duplicate_id,
        .duplicate_parent_id = ui->duplicate_parent_id,
        .generation = ui->generation,
        .presented_generation = ui->last_presented_generation,
        .pending_announcements = ui->announce_count,
        .focused_id = ui->focused_id,
        .active_id = ui->active_id,
        .text_glyphs = tstats.glyph_count,
        .text_atlas_pages = tstats.atlas_pages,
        .text_atlas_uploads = tstats.atlas_uploads,
        .pending_feedback = ui->feedback_count,
    };
    /* Between end and the next begin the live answer is exact (a theme change
     * after end can still widen it); during a build the cached count from the
     * last end is the only defined one. */
    if (!ui->building)
        out->damage_rects = optics_ui_damage_rects(ui, nullptr);
    return true;
}

uint32_t optics_ui_node_child_count(const optics_ui_node *n) {
    return n ? n->child_count : 0;
}

optics_ui_band optics_ui_node_band(const optics_ui_node *n) {
    return n ? n->band : OPTICS_UI_BAND_BASE;
}

bool optics_ui_node_style(const optics_ui_node *n, optics_ui_node_style_info *out) {
    if (!n || !out || !n->ui || !n->ui->inspect_captured)
        return false;
    if (n->ui->inspect_capture.id != n->id)
        return false;
    *out = n->ui->inspect_capture;
    return true;
}

bool optics_ui_node_semantics(const optics_ui_node *n, optics_ui_semantics *out) {
    if (!n || n->semantics.role == OPTICS_UI_ROLE_NONE)
        return false;
    if (out)
        *out = n->semantics;
    return true;
}
