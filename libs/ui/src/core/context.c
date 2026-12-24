/* context.c — ui lifecycle and the per-frame envelope (ADR-0024/0009). */

#include "../internal.h"
#include "../render/icon_mask.h"
#include <stdatomic.h>

void optics_ui_version(int *major, int *minor, int *patch) {
    if (major)
        *major = OPTICS_UI_VERSION_MAJOR;
    if (minor)
        *minor = OPTICS_UI_VERSION_MINOR;
    if (patch)
        *patch = OPTICS_UI_VERSION_PATCH;
}

uint32_t optics_ui_version_number(void) {
    return OPTICS_UI_VERSION_NUMBER;
}

bool optics_ui_version_check(int major, int minor, int patch) {
    if (major != OPTICS_UI_VERSION_MAJOR)
        return false;
    if (minor > OPTICS_UI_VERSION_MINOR)
        return false;
    if (minor == OPTICS_UI_VERSION_MINOR && patch > OPTICS_UI_VERSION_PATCH)
        return false;
    return true;
}

const char *optics_ui_version_string(void) {
    return OPTICS_UI_STRINGIFY(OPTICS_UI_VERSION_MAJOR) "." OPTICS_UI_STRINGIFY(
        OPTICS_UI_VERSION_MINOR) "." OPTICS_UI_STRINGIFY(OPTICS_UI_VERSION_PATCH);
}

/* The one ui allocation funnel (ADR-0129, ADR-0135).
 *
 * The ledger row is now written by optics_gfx_device_alloc itself, with ui's own
 * (owner, kind) pair — previously this function counted by hand *and* called
 * the device allocator, so attribution lived in two places. The device-less
 * fallback keeps plain malloc: a ui context created without a device (CPU-only
 * layout, unit tests) has no ledger to write to, and that is a legitimate state,
 * not a violation. */
void *optics_ui__alloc(optics_ui *ui, size_t bytes) {
    if (!ui->device)
        return malloc(bytes); // RAW_ALLOC_OK(no-device)
    void *p = nullptr;
    if (optics_gfx_device_alloc(ui->device,
                                &(optics_gfx_device_alloc_opts){
                                    .type = OPTICS_GFX_TYPE_DEVICE_ALLOC_OPTS,
                                    .bytes = bytes,
                                    .owner = "ui/core",
                                    .kind = "host",
                                    .scope = OPTICS_GFX_SCOPE_CONTEXT,
                                },
                                &p) != OPTICS_GFX_OK)
        return nullptr;
    return p;
}

/* Device-scoped allocation pair for owners that outlive their ui context
 * (currently: scene snapshots, whose last release can come from a host after
 * optics_ui_release). Same attribution as optics_ui__alloc, but keyed on the device the
 * memory belongs to rather than on a context that may be gone. */
void *optics_ui__alloc_by_device(optics_gfx_device *d, size_t bytes) {
    /* Zeroed on both paths: optics_gfx_device_alloc guarantees it, and the device-less
     * fallback must match, because callers rely on the zeroing (a snapshot
     * struct's display_list/node_count start life as zero). Returning unzeroed
     * malloc here was a real bug — it turned a zeroed struct into garbage. */
    if (!d)
        return calloc(1, bytes); // RAW_ALLOC_OK(no-device)
    void *p = nullptr;
    if (optics_gfx_device_alloc(d,
                                &(optics_gfx_device_alloc_opts){
                                    .type = OPTICS_GFX_TYPE_DEVICE_ALLOC_OPTS,
                                    .bytes = bytes,
                                    .owner = "ui/core",
                                    .kind = "snapshot",
                                    .scope = OPTICS_GFX_SCOPE_CONTEXT,
                                },
                                &p) != OPTICS_GFX_OK)
        return nullptr;
    return p;
}

void optics_ui__free_by_device(optics_gfx_device *d, void *ptr) {
    if (!ptr)
        return;
    if (!d) {
        free(ptr); // RAW_ALLOC_OK(no-device)
        return;
    }
    optics_gfx_device_free(d, &(optics_gfx_device_free_opts){
                                  .type = OPTICS_GFX_TYPE_DEVICE_FREE_OPTS,
                                  .ptr = ptr,
                                  .owner = "ui/core",
                                  .kind = "snapshot",
                                  .scope = OPTICS_GFX_SCOPE_CONTEXT,
                              });
}

void optics_ui__free(optics_ui *ui, void *ptr) {
    if (!ptr)
        return;
    if (!ui->device) {
        free(ptr); // RAW_ALLOC_OK(no-device)
        return;
    }
    optics_gfx_device_free(ui->device, &(optics_gfx_device_free_opts){
                                           .type = OPTICS_GFX_TYPE_DEVICE_FREE_OPTS,
                                           .ptr = ptr,
                                           .owner = "ui/core",
                                           .kind = "host",
                                           .scope = OPTICS_GFX_SCOPE_CONTEXT,
                                       });
}

static void optics_ui__theme_normalize(optics_ui_theme *t);

/* Size-aware theme copy (ADR-0032 decision 1 — previously documented but
 * not implemented, which made it an over-read on input and an over-write
 * on output for callers built against different optics_ui_theme layouts).
 * Semantics match the implemented optics_ui_input guard in optics_ui_begin():
 *   size == 0        -> legacy caller: trust the full struct (pre-guard ABI)
 *   0 < size < lib   -> copy only the caller's prefix, default the rest
 *   size > lib size  -> copy only the library's prefix (caller is newer)
 * In every case the stored theme ends with size = sizeof(optics_ui_theme) as
 * the library now sees it.
 *
 * The prefix is taken LITERALLY (ADR-0196). "Default the rest" is what makes
 * that safe: a token this caller could not know about — because the struct
 * grew after it was compiled — keeps the library's value, so forward
 * compatibility is a property of the size guard rather than of a colour
 * heuristic. The heuristic this replaces rewrote every zero colour, which made
 * `transparent` inexpressible: a caller asking for an unfilled well silently
 * got a filled one, in a colour of the library's choosing. */
static bool optics_ui__float_equal(float a, float b) {
    return a == b || (isnan(a) && isnan(b));
}

static bool optics_ui__shadow_equal(optics_ui_shadow a, optics_ui_shadow b) {
    return optics_ui__float_equal(a.offset_x, b.offset_x) &&
           optics_ui__float_equal(a.offset_y, b.offset_y) &&
           optics_ui__float_equal(a.blur, b.blur) && optics_ui__float_equal(a.spread, b.spread) &&
           a.color == b.color;
}

/* Field-wise theme equality. optics_ui_theme carries alignment padding (8-byte
 * aligned for `font`, fields end on a 4-byte boundary); struct assignment and
 * by-value calls do not preserve padding bytes (C23 6.2.6.1p6), so memcmp
 * produces spurious mismatches. */
static bool optics_ui__theme_equal(const optics_ui_theme *a, const optics_ui_theme *b) {
    static_assert(sizeof(optics_ui_theme) -
                          (offsetof(optics_ui_theme, focus_ring_width) + sizeof(float)) <
                      alignof(optics_ui_theme),
                  "optics_ui__theme_equal must be updated when optics_ui_theme grows");
    return a->size == b->size && a->color_bg == b->color_bg && a->color_fg == b->color_fg &&
           a->color_accent == b->color_accent && a->color_border == b->color_border &&
           a->color_hover == b->color_hover && a->color_active == b->color_active &&
           a->color_disabled == b->color_disabled && a->color_error == b->color_error &&
           a->color_surface == b->color_surface &&
           a->color_surface_sunken == b->color_surface_sunken &&
           a->color_surface_elevated == b->color_surface_elevated &&
           optics_ui__float_equal(a->padding, b->padding) &&
           optics_ui__float_equal(a->gap, b->gap) &&
           optics_ui__float_equal(a->corner_radius, b->corner_radius) &&
           optics_ui__float_equal(a->border_width, b->border_width) && a->font == b->font &&
           optics_ui__float_equal(a->font_size, b->font_size) &&
           optics_ui__float_equal(a->icon_size, b->icon_size) &&
           optics_ui__float_equal(a->font_size_title, b->font_size_title) &&
           optics_ui__float_equal(a->font_size_h1, b->font_size_h1) &&
           optics_ui__float_equal(a->font_size_h2, b->font_size_h2) &&
           optics_ui__float_equal(a->font_size_h3, b->font_size_h3) &&
           optics_ui__float_equal(a->font_weight, b->font_weight) &&
           optics_ui__float_equal(a->font_weight_bold, b->font_weight_bold) &&
           optics_ui__float_equal(a->scrollbar_width, b->scrollbar_width) &&
           optics_ui__float_equal(a->scrollbar_radius, b->scrollbar_radius) &&
           optics_ui__float_equal(a->scrollbar_min_thumb_h, b->scrollbar_min_thumb_h) &&
           optics_ui__float_equal(a->scrollbar_edge_inset, b->scrollbar_edge_inset) &&
           optics_ui__float_equal(a->scrollbar_content_gap, b->scrollbar_content_gap) &&
           a->color_scrollbar_track == b->color_scrollbar_track &&
           a->color_scrollbar_thumb == b->color_scrollbar_thumb &&
           a->color_scrollbar_thumb_hover == b->color_scrollbar_thumb_hover &&
           a->color_scrollbar_thumb_active == b->color_scrollbar_thumb_active &&
           a->scrollbar_auto_hide == b->scrollbar_auto_hide &&
           optics_ui__float_equal(a->slider_track_thickness, b->slider_track_thickness) &&
           optics_ui__float_equal(a->slider_knob_size, b->slider_knob_size) &&
           a->color_slider_track == b->color_slider_track &&
           a->color_slider_fill == b->color_slider_fill &&
           a->color_slider_knob == b->color_slider_knob && a->color_success == b->color_success &&
           a->color_warning == b->color_warning &&
           optics_ui__shadow_equal(a->shadow_overlay, b->shadow_overlay) &&
           optics_ui__float_equal(a->focus_ring_width, b->focus_ring_width);
}

static optics_ui_theme optics_ui__theme_copy_in(const optics_ui_theme *src) {
    optics_ui_theme t = optics_ui_theme_default();
    if (!src)
        return t;
    size_t n = src->size ? src->size : sizeof(optics_ui_theme);
    if (n > sizeof(optics_ui_theme))
        n = sizeof(optics_ui_theme);
    memcpy(&t, src, n);
    /* The library's notion of the layout wins from here on. */
    t.size = sizeof(optics_ui_theme);
    return t;
}

/* Size-aware optics_ui_desc read (mirrors the optics_ui_input guard in optics_ui_begin):
 * read only min(caller, library) bytes so a caller compiled against a
 * different optics_ui_desc layout — older or newer — cannot make the library
 * read past its own struct. Returns a fully library-local copy. */
static optics_ui_desc optics_ui__desc_copy_in(const optics_ui_desc *desc) {
    optics_ui_desc d;
    memset(&d, 0, sizeof d);
    if (!desc)
        return d;
    size_t n = desc->size ? desc->size : sizeof(optics_ui_desc);
    if (n > sizeof(optics_ui_desc))
        n = sizeof(optics_ui_desc);
    memcpy(&d, desc, n);
    /* Sanitize: the guard itself is the library's, never the caller's. */
    d.size = sizeof(optics_ui_desc);
    return d;
}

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

    optics_ui *ui = calloc(1, sizeof *ui); // RAW_ALLOC_OK(no-device)
    if (!ui)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;

    /* Read the caller's descriptor through the size guard: a caller built
     * against a different optics_ui_desc layout never makes the library read
     * past its own struct. All field reads below come from this local
     * copy, never from `desc` directly. (The parameter re-point is what
     * the dead-store check flags; the parameter itself is never read
     * again after this line — drop the re-point and read the copy `d`
     * directly.) */
    const optics_ui_desc d = optics_ui__desc_copy_in(desc);

    static atomic_uint_fast64_t next_identity = 1;
    ui->identity = atomic_fetch_add_explicit(&next_identity, 1, memory_order_relaxed);
    ui->device = d.device;
    if (ui->device) {
        optics_gfx_device *dev = optics_gfx_device_retain(ui->device);
        (void)dev;
    }

    ui->theme = d.theme.size ? optics_ui__theme_copy_in(&d.theme) : optics_ui_theme_default();
    optics_ui__theme_normalize(&ui->theme);
    ui->scale = (d.scale > 0.0f) ? d.scale : 1.0f;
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
    ui->caret_blink_period_s =
        d.caret_blink_period_s > 0.0f ? d.caret_blink_period_s : OPTICS_UI_CARET_BLINK_PERIOD_S;
    ui->caret_phase_s = 0.0f;
    ui->caret_visible = true;
    ui->caret_presented_visible = true;

    size_t arena_bytes = d.arena_bytes ? d.arena_bytes : OPTICS_UI_DEFAULT_ARENA_BYTES;
    optics_gfx_result r = optics_gfx_arena_init(&ui->arena, arena_bytes, nullptr);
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
    if (ui->device)
        optics_gfx_device_release(ui->device);
    free(ui); // RAW_ALLOC_OK(no-device)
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
    /* Context scope drain point (ADR-0129). Emitted while the device is
     * still alive so the report can name rows; the device is released
     * afterwards. A non-zero row here is a ui-owned leak, which is
     * exactly what had no attribution at all before this point. */
    if (ui->device) {
        optics_gfx_observe_report_emit(ui->device, OPTICS_GFX_SCOPE_CONTEXT);
        optics_gfx_device_release(ui->device);
    }
    free(ui); // RAW_ALLOC_OK(no-device)
}

static void optics_ui__theme_normalize(optics_ui_theme *t) {
    if (t->font_size_title <= 0.0f)
        t->font_size_title = t->font_size * (24.0f / 14.0f);
    if (t->font_size_h1 <= 0.0f)
        t->font_size_h1 = t->font_size * (20.0f / 14.0f);
    if (t->font_size_h2 <= 0.0f)
        t->font_size_h2 = t->font_size * (16.0f / 14.0f);
    if (t->font_size_h3 <= 0.0f)
        t->font_size_h3 = t->font_size;
    if (t->font_weight <= 0.0f)
        t->font_weight = 400.0f;
    if (t->font_weight_bold <= 0.0f)
        t->font_weight_bold = 700.0f;
    if (t->scrollbar_width <= 0.0f)
        t->scrollbar_width = 8.0f;
    if (t->scrollbar_radius < 0.0f)
        t->scrollbar_radius = t->scrollbar_width * 0.5f;
    if (t->scrollbar_min_thumb_h <= 0.0f)
        t->scrollbar_min_thumb_h = 28.0f;
    if (t->scrollbar_edge_inset < 0.0f || !isfinite(t->scrollbar_edge_inset))
        t->scrollbar_edge_inset = 0.0f;
    if (t->scrollbar_content_gap < 0.0f || !isfinite(t->scrollbar_content_gap))
        t->scrollbar_content_gap = 0.0f;
    if (t->slider_track_thickness <= 0.0f)
        t->slider_track_thickness = 6.0f;
    if (t->slider_knob_size <= 0.0f)
        t->slider_knob_size = 14.0f;
}

void optics_ui_set_text_family(optics_ui *ui, optics_ui_text_family family) {
    if (!ui)
        return;
    ui->text_family = (int)family;
}

optics_ui_text_family optics_ui_get_text_family(const optics_ui *ui) {
    return ui ? (optics_ui_text_family)ui->text_family : OPTICS_UI_TEXT_FAMILY_DEFAULT;
}

void optics_ui_set_theme(optics_ui *ui, optics_ui_theme theme) {
    if (!ui)
        return;
    optics_ui_theme next =
        theme.size ? optics_ui__theme_copy_in(&theme) : optics_ui_theme_default();
    optics_ui__theme_normalize(&next);
    if (ui->building && !optics_ui__theme_equal(&ui->theme, &next))
        ui->theme_changed_this_frame = true;
    ui->theme = next;
}

optics_ui_key_convention optics_ui_get_key_convention(const optics_ui *ui) {
    return ui ? ui->key_convention : native_key_convention();
}

optics_ui_theme optics_ui_get_theme(const optics_ui *ui) {
    /* By-value return cannot clamp against the caller's layout (the
     * library cannot know it), so the guard works the other way: the
     * caller copies the prefix it knows and must consult .size. The
     * returned struct always carries the library's current
     * sizeof(optics_ui_theme) so a mismatch is detectable rather than silent. */
    optics_ui_theme t = ui ? ui->theme : optics_ui_theme_default();
    t.size = sizeof(optics_ui_theme);
    return t;
}

void optics_ui_set_opacity(optics_ui *ui, float opacity) {
    if (!ui)
        return;
    if (!isfinite(opacity) || opacity < 0.0f)
        opacity = 0.0f;
    else if (opacity > 1.0f)
        opacity = 1.0f;
    ui->opacity = opacity;
}

/* Ghost replay (ADR-0078): the public pin. */
void optics_ui_set_ghost(optics_ui *ui, const optics_ui_set_ghost_opts *opts) {
    if (!opts)
        return;
    float alpha = opts->alpha;
    if (!isfinite(alpha) || alpha < 0.0f)
        alpha = 0.0f;
    else if (alpha > 1.0f)
        alpha = 1.0f;
    optics_ui__ghost_pin(ui, opts->subtree_root, alpha);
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
float optics_ui_dt(const optics_ui *ui) {
    return ui ? ui->input.dt_seconds : 0.0f;
}

bool optics_ui_anim_pending(const optics_ui *ui) {
    return ui && ui->anim_pending;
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
static bool optics_ui__caret_phase_changed(const optics_ui *ui) {
    if (!ui->caret_ui_owned)
        return false;
    if (ui->caret_rect.w <= 0.0f || ui->caret_rect.h <= 0.0f)
        return false;
    return ui->caret_visible != ui->caret_presented_visible;
}

bool optics_ui_caret_flip_pending(const optics_ui *ui) {
    return ui ? optics_ui__caret_phase_changed(ui) : false;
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
    if (optics_ui__caret_phase_changed(ui))
        return true;

    return false;
}

static optics_gfx_rect rect_union_bounds(optics_gfx_rect a, optics_gfx_rect b) {
    if (a.w <= 0.0f || a.h <= 0.0f)
        return b;
    if (b.w <= 0.0f || b.h <= 0.0f)
        return a;
    float x0 = fminf(a.x, b.x);
    float y0 = fminf(a.y, b.y);
    float x1 = fmaxf(a.x + a.w, b.x + b.w);
    float y1 = fmaxf(a.y + a.h, b.y + b.h);
    return (optics_gfx_rect){x0, y0, x1 - x0, y1 - y0};
}

static optics_gfx_rect rect_intersect_bounds(optics_gfx_rect a, optics_gfx_rect b) {
    float x = fmaxf(a.x, b.x);
    float y = fmaxf(a.y, b.y);
    float r = fminf(a.x + a.w, b.x + b.w);
    float btm = fminf(a.y + a.h, b.y + b.h);
    if (r <= x || btm <= y)
        return (optics_gfx_rect){0, 0, 0, 0};
    return (optics_gfx_rect){x, y, r - x, btm - y};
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
static optics_gfx_rect node_paint_bounds(const optics_ui_node *n) {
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
    /* Fixed capacity: the damage set is bounded by the public contract, so the
     * walk never allocates. `rects == nullptr` asks for the count only. */
    optics_gfx_rect *rects;
    uint32_t capacity;
    uint32_t count;  /* rectangles accepted, including any that did not fit */
    bool overflowed; /* at least one rectangle did not fit in `rects` */
} damage_accum;

/* Append a viewport-clipped, pixel-snapped rectangle. */
static void damage_push(damage_accum *acc, const optics_ui *ui, optics_gfx_rect rect) {
    if (rect.w <= 0.0f || rect.h <= 0.0f)
        return;
    if (ui->input.display_size.x > 0.0f && ui->input.display_size.y > 0.0f) {
        const optics_gfx_rect viewport = {0, 0, ui->input.display_size.x, ui->input.display_size.y};
        rect = rect_intersect_bounds(rect, viewport);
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

    if (acc->rects && acc->count < acc->capacity)
        acc->rects[acc->count] = rect;
    else if (acc->rects)
        acc->overflowed = true;
    acc->count++;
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
    optics_gfx_rect bbox = {0, 0, 0, 0};
    for (uint32_t i = 0; i < count; i++)
        bbox = rect_union_bounds(bbox, in[i]);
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
        const optics_gfx_rect cur = node_paint_bounds(n);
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
    const optics_ui_store *s = &ui->store;
    for (uint32_t i = s->live_head; i != OPTICS_UI_STORE_LINK_NONE; i = s->slots[i].next_live) {
        const optics_ui_node *n = s->slots[i].node;
        if (!n || n->phase != OPTICS_UI_NODE_LEAVING)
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
    optics_gfx_rect hit = (optics_gfx_rect){0, 0, 0, 0};
    for (uint32_t i = 0; i < g->cmd_count; i++) {
        const optics_gfx_rect paint = optics_ui__cmd_paint_extent(g->final_rect, &g->cmds[i].cmd);
        hit = rect_union_bounds(hit, paint);
    }
    /* No commands of its own (a departing container): the children paint, and the
     * container's box is the only thing that can still say where. */
    if (hit.w <= 0.0f || hit.h <= 0.0f)
        hit = g->final_rect;
    damage_push(acc, ui, hit);
    for (const optics_ui_ghost_node *c = g->first_child; c; c = c->next_sibling)
        damage_push_ghost(acc, ui, c);
}

static uint32_t damage_resolve(const optics_ui *ui, const optics_ui_damage_opts *opts) {
    optics_gfx_rect *out = opts ? opts->rects : nullptr;
    uint32_t capacity = out ? opts->capacity : 0;
    if (capacity > OPTICS_UI_DAMAGE_RECTS_CAPACITY)
        capacity = OPTICS_UI_DAMAGE_RECTS_CAPACITY;

    /* When `theme.color_bg` changed since the last presented snapshot, the
     * host's surface clear colour changed across the whole viewport. Widget
     * paint bounds only cover individual controls and would leave stale
     * background pixels everywhere else. */
    if (optics_ui__bg_changed(ui)) {
        const optics_gfx_rect viewport = {0, 0, ui->input.display_size.x, ui->input.display_size.y};
        const optics_gfx_rect cover =
            viewport.w > 0.0f && viewport.h > 0.0f
                ? viewport
                : (ui->root ? ui->root->final_rect : (optics_gfx_rect){0, 0, 0, 0});
        if (cover.w <= 0.0f || cover.h <= 0.0f)
            return 0;
        if (capacity == 0)
            return 1;
        out[0] = cover;
        return 1;
    }

    /* Two fixed buffers: raw accumulation and the normalized result. Both are
     * bounded by the public contract, so the walk never allocates. */
    optics_gfx_rect raw[OPTICS_UI_DAMAGE_RECTS_CAPACITY];
    optics_gfx_rect normalized[OPTICS_UI_DAMAGE_RECTS_CAPACITY];
    damage_accum acc = {.rects = raw, .capacity = OPTICS_UI_DAMAGE_RECTS_CAPACITY};

    damage_walk(ui, ui->root, false, &acc);
    damage_walk_leaving(ui, &acc);

    /* The caret rect is damage only when its visible phase flipped
     * (ADR-0151). Its *existence* is not a pixel change — pushing the rect
     * unconditionally meant a focused field dirtied its caret box every
     * frame, which is the same defect the repaint query carried. */
    if (optics_ui__caret_phase_changed(ui))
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

    /* Only the entries actually written may be read: `acc.count` includes any
     * that overflowed. */
    uint32_t written = acc.count < acc.capacity ? acc.count : acc.capacity;
    uint32_t count = damage_normalize(raw, written, normalized);

    /* A frame that needs a repaint but names no region falls back to the whole
     * viewport, as one rectangle, so the failure stays visible in the list instead
     * of silently becoming "no damage". */
    if (count == 0) {
        const optics_gfx_rect viewport = {0, 0, ui->input.display_size.x, ui->input.display_size.y};
        const optics_gfx_rect fallback =
            viewport.w > 0.0f && viewport.h > 0.0f
                ? viewport
                : (ui->root ? ui->root->final_rect : (optics_gfx_rect){0, 0, 0, 0});
        if (fallback.w <= 0.0f || fallback.h <= 0.0f)
            return 0;
        normalized[0] = rect_intersect_bounds(
            fallback, (optics_gfx_rect){0, 0, ui->input.display_size.x, ui->input.display_size.y});
        count = normalized[0].w > 0.0f && normalized[0].h > 0.0f ? 1 : 0;
        if (count == 0)
            return 0;
    }

    /* Caller's slice limits how much of the set can be delivered. */
    if (count > capacity) {
        if (capacity == 0)
            return count;
        out[0] = damage_bbox(normalized, count);
        return out[0].w > 0.0f && out[0].h > 0.0f ? 1 : 0;
    }
    if (count)
        memcpy(out, normalized, count * sizeof *out);

    /* An overflowed accumulation is reported as a one-rect answer *in addition*
     * to the regions that fit, because the omitted ones are unknown: any list
     * that excluded them would under-cover, and under-covering leaves stale
     * pixels on screen. The caller sees one full-viewport rect it can repaint.
     * Callers that need the true regions raise the bound, which is a compile-time
     * contract (`OPTICS_UI_DAMAGE_RECTS_CAPACITY`). */
    if (acc.overflowed) {
        if (capacity == 0)
            return count;
        const optics_gfx_rect viewport = {0, 0, ui->input.display_size.x, ui->input.display_size.y};
        const optics_gfx_rect cover =
            viewport.w > 0.0f && viewport.h > 0.0f ? viewport : damage_bbox(normalized, count);
        out[0] = cover;
        return cover.w > 0.0f && cover.h > 0.0f ? 1 : 0;
    }
    return count;
}

uint32_t optics_ui_damage_rects(const optics_ui *ui, const optics_ui_damage_opts *opts) {
    if (!ui || !optics_ui_frame_needs_repaint(ui))
        return 0;
    if (ui->damage_cache_valid && ui->damage_cache_generation == ui->generation &&
        ui->damage_cache_presented_gen == ui->last_presented_generation) {
        const uint32_t count = ui->damage_cache_count;
        optics_gfx_rect *out = opts ? opts->rects : nullptr;
        uint32_t capacity = out ? opts->capacity : 0;
        if (capacity > OPTICS_UI_DAMAGE_RECTS_CAPACITY)
            capacity = OPTICS_UI_DAMAGE_RECTS_CAPACITY;
        if (capacity == 0)
            return count;
        if (count > capacity) {
            out[0] = damage_bbox(ui->damage_cache_rects, count);
            return out[0].w > 0.0f && out[0].h > 0.0f ? 1 : 0;
        }
        if (count)
            memcpy(out, ui->damage_cache_rects, count * sizeof *out);
        return count;
    }
    return damage_resolve(ui, opts);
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

    /* Size-aware copy (ADR-0036): zero = legacy/trust full struct; >0
     * clamps to min(caller, lib) so apps compiled against older or newer
     * headers degrade cleanly without ABI break. */
    ui->input = (optics_ui_input){};
    if (input) {
        size_t want = input->size ? input->size : sizeof(optics_ui_input);
        if (want > sizeof(optics_ui_input))
            want = sizeof(optics_ui_input);
        /* A partial snapshot cannot describe which keys are held. */
        if (want > offsetof(optics_ui_input, key_state) &&
            want < offsetof(optics_ui_input, key_state) + sizeof input->key_state)
            want = offsetof(optics_ui_input, key_state);
        memcpy(&ui->input, input, want);
        ui->input.size = sizeof(optics_ui_input);
        /* A hostile or buggy host key_count must never drive reads past the
         * fixed keys[] array. */
        if (ui->input.key_count > OPTICS_UI_INPUT_MAX_KEYS)
            ui->input.key_count = OPTICS_UI_INPUT_MAX_KEYS;
    }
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
    ui->caret_rect = (optics_gfx_rect){0, 0, 0, 0}; /* refreshed by text widget */
    ui->text_context = (optics_ui_text_context){};  /* refreshed alongside it */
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
    ui->tooltip.active = false;

#ifdef OPTICS_UI_DEBUG_BORROWS
    /* Borrow-checker reset (ADR-0085): a new frame starts with an empty
     * registered-borrow set; widgets re-register each label pointer as
     * they build. The check fires only when a *cross-frame* borrow
     * slips through (a pointer from frame N-1 handed to frame N), which
     * is the dangling-stack-string hazard. Same-frame pointers are
     * always registered by the widget that uses them. */
    ui->borrow_count = 0;
#endif

    /* implicit root: a column container covering the display (ADR-0028) */
    optics_ui_id root_id = optics_ui__hash("##root", 6, 0);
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
    ui->current_tooltip = tooltip_visual(ui);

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

    /* Advance immutable scene snapshot generation (ADR-0094) */
    ui->generation++;
    ui->building = false;
    /* Resolved once here into the per-generation damage cache, after damage
     * tracking, so stats queried during the next build see this frame's count
     * (ADR-0189) AND the host's subsequent optics_ui_damage_rects query reuses
     * the normalized rects in O(1). Bounded, no allocation. */
    ui->damage_cache_valid = false;
    const optics_ui_damage_opts cache_opts = {
        .rects = ui->damage_cache_rects,
        .capacity = OPTICS_UI_DAMAGE_RECTS_CAPACITY,
    };
    ui->damage_cache_count = optics_ui_damage_rects(ui, &cache_opts);
    ui->damage_cache_generation = ui->generation;
    ui->damage_cache_presented_gen = ui->last_presented_generation;
    ui->damage_cache_valid = true;
    ui->last_damage_rects = ui->damage_cache_count;
    OPTICS_GFX_PROFILE_ZONE_END(z_end);
    OPTICS_GFX_PROFILE_FRAME_END("ui.frame");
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
        .struct_size = (uint32_t)sizeof(optics_ui_stats),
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

optics_gfx_rect optics_ui_node_paint_rect(const optics_ui_node *n) {
    return n ? optics_ui__node_paint_bounds(n) : (optics_gfx_rect){0, 0, 0, 0};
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
