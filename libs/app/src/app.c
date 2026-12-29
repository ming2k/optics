/* app.c — ui bound to the window UI-host seam (window/host.h).
 *
 * Everything here is portable: no platform header, no backend #ifdef. The
 * window backends reach ui only through the function table built in
 * optics_app_run. */

#include "../../version.h"
#include "host_binding.h"

#include <optics/ui/devtools.h>
#include <stdlib.h>
#include <string.h>

OPTICS_DEFINE_VERSION(optics_app, OPTICS_APP)

/* ------------------------------------------------------------------ */
/*  Vocabulary agreement                                               */
/* ------------------------------------------------------------------ */
/* window and ui name the same things with their own constants so neither
 * includes the other. The conversions below are value copies; these
 * assertions are what make that sound. A change on either side fails here,
 * at compile time, in the one translation unit that sees both. */

#define AP_SAME(a, b) static_assert((int)(a) == (int)(b), #a " must equal " #b)

AP_SAME(OPTICS_WINDOW_BUTTON_LEFT, OPTICS_UI_MOUSE_LEFT);
AP_SAME(OPTICS_WINDOW_BUTTON_RIGHT, OPTICS_UI_MOUSE_RIGHT);
AP_SAME(OPTICS_WINDOW_BUTTON_MIDDLE, OPTICS_UI_MOUSE_MIDDLE);
AP_SAME(OPTICS_WINDOW_BUTTON_COUNT, OPTICS_UI_MOUSE_COUNT);

AP_SAME(OPTICS_WINDOW_POINTER_MOUSE, OPTICS_UI_POINTER_MOUSE);
AP_SAME(OPTICS_WINDOW_POINTER_TOUCH, OPTICS_UI_POINTER_TOUCH);
AP_SAME(OPTICS_WINDOW_POINTER_PEN, OPTICS_UI_POINTER_PEN);

AP_SAME(OPTICS_WINDOW_KEY_ESCAPE, OPTICS_UI_KEY_ESCAPE);
AP_SAME(OPTICS_WINDOW_KEY_TAB, OPTICS_UI_KEY_TAB);
AP_SAME(OPTICS_WINDOW_KEY_RETURN, OPTICS_UI_KEY_RETURN);
AP_SAME(OPTICS_WINDOW_KEY_BACKSPACE, OPTICS_UI_KEY_BACKSPACE);
AP_SAME(OPTICS_WINDOW_KEY_DELETE, OPTICS_UI_KEY_DELETE);
AP_SAME(OPTICS_WINDOW_KEY_LEFT, OPTICS_UI_KEY_LEFT);
AP_SAME(OPTICS_WINDOW_KEY_RIGHT, OPTICS_UI_KEY_RIGHT);
AP_SAME(OPTICS_WINDOW_KEY_HOME, OPTICS_UI_KEY_HOME);
AP_SAME(OPTICS_WINDOW_KEY_END, OPTICS_UI_KEY_END);
AP_SAME(OPTICS_WINDOW_KEY_UP, OPTICS_UI_KEY_UP);
AP_SAME(OPTICS_WINDOW_KEY_DOWN, OPTICS_UI_KEY_DOWN);
AP_SAME(OPTICS_WINDOW_KEY_F1, OPTICS_UI_KEY_F1);
AP_SAME(OPTICS_WINDOW_KEY_F12, OPTICS_UI_KEY_F12);

AP_SAME(OPTICS_WINDOW_MOD_SHIFT, OPTICS_UI_MOD_SHIFT);
AP_SAME(OPTICS_WINDOW_MOD_CTRL, OPTICS_UI_MOD_CTRL);
AP_SAME(OPTICS_WINDOW_MOD_ALT, OPTICS_UI_MOD_ALT);
AP_SAME(OPTICS_WINDOW_MOD_SUPER, OPTICS_UI_MOD_SUPER);

AP_SAME(OPTICS_WINDOW_INPUT_MAX_KEYS, OPTICS_UI_INPUT_MAX_KEYS);
AP_SAME(OPTICS_WINDOW_PREEDIT_MAX, OPTICS_UI_PREEDIT_MAX);
AP_SAME(OPTICS_WINDOW_DAMAGE_RECTS_CAPACITY, OPTICS_UI_DAMAGE_RECTS_CAPACITY);
static_assert(sizeof((optics_window_input *)nullptr)->text_utf8 ==
                  sizeof((optics_ui_input *)nullptr)->text_utf8,
              "committed-text buffers must match");
static_assert(sizeof((optics_window_input *)nullptr)->preedit_utf8 ==
                  sizeof((optics_ui_input *)nullptr)->preedit_utf8,
              "preedit buffers must match");

AP_SAME(OPTICS_WINDOW_ROLE_NONE, OPTICS_UI_ROLE_NONE);
AP_SAME(OPTICS_WINDOW_ROLE_GROUP, OPTICS_UI_ROLE_GROUP);
AP_SAME(OPTICS_WINDOW_ROLE_LABEL, OPTICS_UI_ROLE_LABEL);
AP_SAME(OPTICS_WINDOW_ROLE_BUTTON, OPTICS_UI_ROLE_BUTTON);
AP_SAME(OPTICS_WINDOW_ROLE_CHECKBOX, OPTICS_UI_ROLE_CHECKBOX);
AP_SAME(OPTICS_WINDOW_ROLE_SLIDER, OPTICS_UI_ROLE_SLIDER);
AP_SAME(OPTICS_WINDOW_ROLE_DISCLOSURE, OPTICS_UI_ROLE_DISCLOSURE);
AP_SAME(OPTICS_WINDOW_ROLE_SCROLLAREA, OPTICS_UI_ROLE_SCROLLAREA);
AP_SAME(OPTICS_WINDOW_ROLE_TEXTFIELD, OPTICS_UI_ROLE_TEXTFIELD);
AP_SAME(OPTICS_WINDOW_ROLE_TEXTAREA, OPTICS_UI_ROLE_TEXTAREA);
AP_SAME(OPTICS_WINDOW_ROLE_MENU, OPTICS_UI_ROLE_MENU);
AP_SAME(OPTICS_WINDOW_ROLE_RADIO, OPTICS_UI_ROLE_RADIO);
AP_SAME(OPTICS_WINDOW_ROLE_DIALOG, OPTICS_UI_ROLE_DIALOG);
AP_SAME(OPTICS_WINDOW_ROLE_PROGRESS, OPTICS_UI_ROLE_PROGRESS);
AP_SAME(OPTICS_WINDOW_ROLE_TABLE, OPTICS_UI_ROLE_TABLE);
AP_SAME(OPTICS_WINDOW_ROLE_ROW, OPTICS_UI_ROLE_ROW);
AP_SAME(OPTICS_WINDOW_ROLE_MENUITEM, OPTICS_UI_ROLE_MENUITEM);
AP_SAME(OPTICS_WINDOW_ROLE_LINK, OPTICS_UI_ROLE_LINK);
AP_SAME(OPTICS_WINDOW_ROLE_COLUMN_HEADER, OPTICS_UI_ROLE_COLUMN_HEADER);
AP_SAME(OPTICS_WINDOW_ROLE_TREE, OPTICS_UI_ROLE_TREE);
AP_SAME(OPTICS_WINDOW_ROLE_TREEITEM, OPTICS_UI_ROLE_TREEITEM);

AP_SAME(OPTICS_WINDOW_A11Y_FOCUSED, OPTICS_UI_A11Y_FOCUSED);
AP_SAME(OPTICS_WINDOW_A11Y_DISABLED, OPTICS_UI_A11Y_DISABLED);
AP_SAME(OPTICS_WINDOW_A11Y_CHECKED, OPTICS_UI_A11Y_CHECKED);
AP_SAME(OPTICS_WINDOW_A11Y_EXPANDED, OPTICS_UI_A11Y_EXPANDED);
AP_SAME(OPTICS_WINDOW_A11Y_READONLY, OPTICS_UI_A11Y_READONLY);
AP_SAME(OPTICS_WINDOW_A11Y_SELECTED, OPTICS_UI_A11Y_SELECTED);
static_assert(sizeof(optics_window_node_id) == sizeof(optics_ui_id),
              "node ids must have one width");

/* ------------------------------------------------------------------ */
/*  State                                                              */
/* ------------------------------------------------------------------ */

/* ap_app is declared in host_binding.h. */

static _Thread_local ap_app *g_active_app = nullptr;

#if OPTICS_DEVTOOLS_ENABLED
/* The toggle follows ui's key convention (ADR-0202), so it uses the same
 * shortcut modifier as text editing: Cmd+Option+I under MAC, Ctrl+Shift+I
 * under PC (ADR-0195). */
static bool ap_devtools_consume_shortcut(const optics_ui *ui, optics_ui_input *li) {
    const bool mac = optics_ui_get_key_convention(ui) == OPTICS_UI_KEYS_MAC;
    const uint32_t want =
        mac ? OPTICS_UI_MOD_SUPER | OPTICS_UI_MOD_ALT : OPTICS_UI_MOD_CTRL | OPTICS_UI_MOD_SHIFT;
    const uint32_t forbid =
        mac ? OPTICS_UI_MOD_CTRL | OPTICS_UI_MOD_SHIFT : OPTICS_UI_MOD_ALT | OPTICS_UI_MOD_SUPER;
    if ((li->mods & want) != want || (li->mods & forbid) != 0)
        return false;
    for (uint32_t i = 0; i < li->key_count; ++i) {
        const optics_ui_key_event *ev = &li->keys[i];
        if (ev->pressed && !ev->repeat && (ev->key == 'i' || ev->key == 'I')) {
            /* Strip the toggle key so opts->build never sees it. */
            for (uint32_t j = i + 1; j < li->key_count; ++j)
                li->keys[j - 1] = li->keys[j];
            li->key_count--;
            return true;
        }
    }
    return false;
}
#endif

/* ------------------------------------------------------------------ */
/*  Theme policy                                                       */
/* ------------------------------------------------------------------ */

/* Raised-contrast variant of the current token set: white on black, full
 * strength borders. Applied as a mutation of the scheme preset so the result
 * is deliberate, not a second preset to keep in sync. */
static void ap_apply_theme(ap_app *app) {
    optics_ui_theme th = app->dark ? optics_ui_theme_dark() : optics_ui_theme_default();
    if (app->high_contrast) {
        th.color_bg = optics_gfx_color_rgba(0x00, 0x00, 0x00, 0xff);
        th.color_fg = optics_gfx_color_rgba(0xff, 0xff, 0xff, 0xff);
        th.color_hover = optics_gfx_color_rgba(0x2a, 0x2a, 0x2a, 0xff);
        th.color_active = optics_gfx_color_rgba(0x55, 0x55, 0x55, 0xff);
        th.color_border = th.color_fg;
        th.color_disabled = optics_gfx_color_rgba(0xaa, 0xaa, 0xaa, 0xff);
    }
    optics_ui_set_theme(app->ui, th);
}

/* ------------------------------------------------------------------ */
/*  ui → window services                                             */
/* ------------------------------------------------------------------ */

static void ap_clip_request_text(void *user) {
    ap_app *app = user;
    if (app->services.clipboard_request_text)
        app->services.clipboard_request_text(app->services.user);
}

static void ap_clip_set_text(const char *utf8, size_t len, void *user) {
    ap_app *app = user;
    if (app->services.clipboard_set_text)
        app->services.clipboard_set_text(utf8, len, app->services.user);
}

static int ap_start_drag(const char *text, size_t len, uint32_t actions, void *user) {
    ap_app *app = user;
    return app->services.start_drag
               ? app->services.start_drag(text, len, actions, app->services.user)
               : -1;
}

/* ------------------------------------------------------------------ */
/*  optics_window_ui_host implementation                                        */
/* ------------------------------------------------------------------ */

static void ap_destroy(void *user) {
    ap_app *app = user;
    if (app->ui)
        optics_ui_release(app->ui);
    app->ui = nullptr;
}

static bool ap_start(void *user, const optics_window_ui_start_info *info) {
    ap_app *app = user;
    app->device = info->device;
    app->services = info->services;
    app->dark = info->dark;

    const optics_ui_theme theme = info->dark ? optics_ui_theme_dark() : optics_ui_theme_default();
    const optics_ui_desc desc = {
        .device = info->device,
        .theme = &theme,
        .scale = info->scale,
        .clipboard = {.request_text = ap_clip_request_text,
                      .set_text = ap_clip_set_text,
                      .user = app},
        .dnd = {.start_drag = ap_start_drag, .user = app},
        .key_convention = app->opts->key_convention,
    };
    if (optics_ui_create(&desc, &app->ui) != OPTICS_GFX_OK)
        return false;

    if (app->opts->start && !app->opts->start(app->ui, app->device, app->opts->user)) {
        /* Native hosts only tear down a UI whose start completed. */
        if (app->device)
            (void)optics_gfx_device_wait_idle(app->device);
        ap_destroy(app);
        return false;
    }
    app->app_started = true;
    return true;
}

static void ap_stop(void *user) {
    ap_app *app = user;
    if (app->app_started && app->opts->stop)
        app->opts->stop(app->ui, app->device, app->opts->user);
    app->app_started = false;
}

static optics_window_cursor ap_cursor(optics_ui_cursor_hint hint) {
    switch (hint) {
    case OPTICS_UI_CURSOR_POINTER:
        return OPTICS_WINDOW_CURSOR_POINTER;
    case OPTICS_UI_CURSOR_TEXT:
        return OPTICS_WINDOW_CURSOR_TEXT;
    case OPTICS_UI_CURSOR_RESIZE_EW:
        return OPTICS_WINDOW_CURSOR_RESIZE_EW;
    case OPTICS_UI_CURSOR_RESIZE_NS:
        return OPTICS_WINDOW_CURSOR_RESIZE_NS;
    case OPTICS_UI_CURSOR_GRAB:
        return OPTICS_WINDOW_CURSOR_GRAB;
    case OPTICS_UI_CURSOR_GRABBING:
        return OPTICS_WINDOW_CURSOR_GRABBING;
    case OPTICS_UI_CURSOR_BUSY:
        return OPTICS_WINDOW_CURSOR_BUSY;
    case OPTICS_UI_CURSOR_CROSSHAIR:
        return OPTICS_WINDOW_CURSOR_CROSSHAIR;
    case OPTICS_UI_CURSOR_NOT_ALLOWED:
        return OPTICS_WINDOW_CURSOR_NOT_ALLOWED;
    case OPTICS_UI_CURSOR_RESIZE_NWSE:
        return OPTICS_WINDOW_CURSOR_RESIZE_NWSE;
    case OPTICS_UI_CURSOR_RESIZE_NESW:
        return OPTICS_WINDOW_CURSOR_RESIZE_NESW;
    case OPTICS_UI_CURSOR_MOVE:
        return OPTICS_WINDOW_CURSOR_MOVE;
    case OPTICS_UI_CURSOR_COPY:
        return OPTICS_WINDOW_CURSOR_COPY;
    case OPTICS_UI_CURSOR_ZOOM_IN:
        return OPTICS_WINDOW_CURSOR_ZOOM_IN;
    case OPTICS_UI_CURSOR_ZOOM_OUT:
        return OPTICS_WINDOW_CURSOR_ZOOM_OUT;
    case OPTICS_UI_CURSOR_HIDDEN:
        return OPTICS_WINDOW_CURSOR_HIDDEN;
    case OPTICS_UI_CURSOR_DEFAULT:
    default:
        return OPTICS_WINDOW_CURSOR_DEFAULT;
    }
}

static void ap_fold_input(const optics_window_input *in, optics_ui_input *out) {
    *out = (optics_ui_input){};
    out->cursor = in->cursor;
    out->pointer_kind = (optics_ui_pointer_kind)in->pointer_kind;
    for (int i = 0; i < OPTICS_UI_MOUSE_COUNT; i++) {
        out->mouse_down[i] = in->mouse_down[i];
        out->mouse_pressed[i] = in->mouse_pressed[i];
        out->mouse_released[i] = in->mouse_released[i];
    }
    out->scroll_x = in->scroll_x;
    out->scroll_y = in->scroll_y;
    out->scroll_pixels_x = in->scroll_pixels_x;
    out->scroll_pixels_y = in->scroll_pixels_y;
    out->mods = in->mods;
    static_assert(sizeof out->key_state.down == sizeof in->key_state.down, "key masks must match");
    memcpy(out->key_state.down, in->key_state.down, sizeof out->key_state.down);
    out->key_state.overflowed = in->key_state.overflowed;
    memcpy(out->text_utf8, in->text_utf8, sizeof out->text_utf8);
    out->key_count =
        in->key_count < OPTICS_UI_INPUT_MAX_KEYS ? in->key_count : OPTICS_UI_INPUT_MAX_KEYS;
    for (uint32_t i = 0; i < out->key_count; i++)
        out->keys[i] = (optics_ui_key_event){
            .key = in->keys[i].key, .pressed = in->keys[i].pressed, .repeat = in->keys[i].repeat};
    out->display_size = in->display_size;
    out->dt_seconds = in->dt_seconds;
    memcpy(out->preedit_utf8, in->preedit_utf8, sizeof out->preedit_utf8);
    out->preedit_cursor = in->preedit_cursor;
    out->preedit_sel_lo = in->preedit_sel_lo;
    out->preedit_sel_hi = in->preedit_sel_hi;
    out->ime_delete_before = in->ime_delete_before;
    out->ime_delete_after = in->ime_delete_after;
    out->ime_field_id = in->ime_field_id;
    out->ime_selection = in->ime_selection;
    out->ime_cursor = in->ime_cursor;
    out->ime_anchor = in->ime_anchor;
    out->pen_active = in->pen_active;
    out->pen_pressure = in->pen_pressure;
    out->pen_eraser = in->pen_eraser;
}

static void ap_frame(void *user, const optics_window_input *in, optics_window_ui_frame *out) {
    ap_app *app = user;
    optics_ui_input li;
    ap_fold_input(in, &li);

#if OPTICS_DEVTOOLS_ENABLED
    if (app->devtools_active && ap_devtools_consume_shortcut(app->ui, &li)) {
        app->devtools.open = !app->devtools.open;
        if (!app->devtools.open)
            app->devtools.picking = false;
    }
    const int64_t build_start_ns = optics_window_now_ns();
#endif
    optics_ui_begin(app->ui, &li);
    if (app->opts->build)
        app->opts->build(app->ui, &li, app->opts->user);
#if OPTICS_DEVTOOLS_ENABLED
    if (app->devtools_active) {
        size_t bytes_resident = 0;
        /* Only sample GPU allocator stats while the Frame panel is visible
         * (optics_gfx_device_memory_stats settles in-flight upload fences). */
        if (app->devtools.open && app->devtools.panel == OPTICS_UI_DEVTOOLS_FRAME && app->device) {
            optics_gfx_memory_stats ms = {};
            optics_gfx_device_memory_stats(app->device, &ms);
            bytes_resident = (size_t)ms.bytes_in_use;
        }
        const optics_ui_devtools_metrics metrics = {
            .cpu_frame_ms = app->devtools_cpu_frame_ms,
            .bytes_resident = bytes_resident,
            .damage = app->devtools_damage_known ? app->devtools_damage : nullptr,
            .damage_count = app->devtools_damage_count,
        };
        (void)optics_ui_devtools(app->ui, &(optics_ui_devtools_opts){
                                              .id = "app_devtools",
                                              .state = &app->devtools,
                                              .metrics = &metrics,
                                          });
    }
#endif
    optics_ui_end(app->ui);
#if OPTICS_DEVTOOLS_ENABLED
    /* The panel shows the previous build: this one is still running while the
     * panel is built. */
    if (app->devtools_active)
        app->devtools_cpu_frame_ms = (float)(optics_window_now_ns() - build_start_ns) / 1.0e6f;
#endif

    /* Drain the live-region ring (ADR-0191): every announcement queued during
     * this build reaches the host once, in order. Draining happens even
     * without a sink so the ring never carries a stale message into the next
     * frame. */
    {
        char announce_text[OPTICS_UI_ANNOUNCEMENT_TEXT_MAX];
        optics_ui_announcement_priority prio = OPTICS_UI_ANNOUNCEMENT_POLITE;
        while (optics_ui_take_announcement(
            app->ui, &(optics_ui_take_announcement_opts){.out = announce_text,
                                                         .capacity = sizeof announce_text,
                                                         .out_priority = &prio})) {
#if OPTICS_DEVTOOLS_ENABLED
            if (app->devtools_active)
                optics_ui_devtools_record_announcement(&app->devtools, announce_text, prio);
#endif
            if (app->opts->announce)
                app->opts->announce(announce_text, prio, app->opts->user);
        }
    }

    /* Drain the semantic interaction feedback ring (ADR-0213): every event
     * emitted during this frame (including post-build Tab focus moves) reaches
     * the host once in FIFO order. Always drain even when no sink is installed
     * so stale events never carry into a later frame. */
    {
        optics_ui_feedback_event ev = {};
        while (optics_ui_take_feedback(app->ui, &ev)) {
            if (app->opts->feedback)
                app->opts->feedback(&ev, app->opts->user);
        }
    }

    const optics_ui_text_context text = optics_ui_text_context_get(app->ui);
    *out = (optics_window_ui_frame){
        .damaged = optics_ui_frame_needs_repaint(app->ui),
        .animating = optics_ui_anim_pending(app->ui),
        /* ui is the single authority for the blink phase (ADR-0151). */
        .caret_ticking = optics_ui_caret_clock_live(app->ui),
        .cursor = ap_cursor(optics_ui_get_cursor_hint(app->ui)),
        .text = {.utf8 = text.utf8,
                 .len = text.len,
                 .cursor = text.cursor,
                 .field_id = text.field_id,
                 .password = text.password,
                 .selection_anchor = text.selection_anchor,
                 .multiline = text.multiline,
                 .caret = optics_ui_caret_rect(app->ui)},
        .clear_color = optics_ui_get_theme(app->ui).color_bg,
    };
}

static void ap_set_scale(void *user, float scale) {
    ap_app *app = user;
    optics_ui_set_scale(app->ui, scale);
}

static void ap_set_color_scheme(void *user, optics_window_color_scheme scheme) {
    ap_app *app = user;
    /* A forced-dark application does not follow the system. */
    if (app->opts->dark)
        return;
    app->dark = scheme != OPTICS_WINDOW_COLOR_SCHEME_PREFER_LIGHT;
    ap_apply_theme(app);
}

static void ap_set_a11y_prefs(void *user, const optics_window_a11y_prefs *prefs) {
    ap_app *app = user;
    optics_ui_set_reduced_motion(app->ui, prefs->reduced_motion);
    optics_ui_set_text_scale(app->ui, prefs->text_scale);
    /* Touch the theme only on a contrast transition, so an application's own
     * token customisations survive an unrelated preference change. */
    if (prefs->high_contrast != app->high_contrast) {
        app->high_contrast = prefs->high_contrast;
        ap_apply_theme(app);
    }
}

static void ap_paste(void *user, const char *utf8, size_t len) {
    ap_app *app = user;
    optics_ui_paste(app->ui, &(optics_ui_paste_opts){.utf8 = utf8, .len = len});
}

static void ap_drop(void *user, const char *utf8, size_t len, optics_gfx_point pos) {
    ap_app *app = user;
    optics_ui_deliver_drop(app->ui,
                           &(optics_ui_deliver_drop_opts){.payload = utf8, .len = len, .pos = pos});
}

static void ap_quiesce(void *user) {
    ap_app *app = user;
    /* The text engine's high-water scratch from a one-off huge paste can go
     * home while nothing is on screen to shape (ADR-0072). */
    optics_ui_text_compact(app->ui);
}

static uint32_t ap_damage_rects(void *user, optics_gfx_rect *rects, uint32_t capacity) {
    ap_app *app = user;
    const uint32_t n = optics_ui_damage_rects(
        app->ui, &(optics_ui_damage_opts){.rects = rects, .capacity = capacity});
#if OPTICS_DEVTOOLS_ENABLED
    /* DevTools presents the damage the host named for this frame (ADR-0195);
     * copy it now because the list is only valid until the next begin. */
    if (rects && app->devtools_active) {
        uint32_t keep = n < OPTICS_UI_DAMAGE_RECTS_CAPACITY ? n : OPTICS_UI_DAMAGE_RECTS_CAPACITY;
        if (keep > capacity)
            keep = capacity;
        memcpy(app->devtools_damage, rects, (size_t)keep * sizeof(rects[0]));
        app->devtools_damage_count = keep;
        app->devtools_damage_known = true;
    }
#endif
    return n;
}

/* optics_window_ui_snapshot is optics_ui_scene_snapshot seen from below the seam. */
static optics_gfx_result ap_snapshot_create(void *user, optics_window_ui_snapshot **out) {
    ap_app *app = user;
    optics_ui_scene_snapshot *snapshot = nullptr;
    const optics_gfx_result r = optics_ui_snapshot_create(app->ui, &snapshot);
    *out = (optics_window_ui_snapshot *)snapshot;
    return r;
}

static optics_gfx_result ap_snapshot_submit(const optics_window_ui_snapshot *snapshot,
                                            optics_gfx_canvas *canvas) {
    return optics_ui_snapshot_submit((const optics_ui_scene_snapshot *)snapshot, canvas);
}

static optics_gfx_result ap_snapshot_activate(void *user, optics_window_ui_snapshot *snapshot) {
    ap_app *app = user;
    return optics_ui_snapshot_activate(app->ui, (optics_ui_scene_snapshot *)snapshot);
}

static optics_window_ui_snapshot *ap_snapshot_retain(optics_window_ui_snapshot *snapshot) {
    return (optics_window_ui_snapshot *)optics_ui_snapshot_retain(
        (optics_ui_scene_snapshot *)snapshot);
}

static void ap_snapshot_release(optics_window_ui_snapshot *snapshot) {
    optics_ui_snapshot_release((optics_ui_scene_snapshot *)snapshot);
}

typedef struct ap_walk {
    optics_window_a11y_visit_fn visit;
    void *user;
} ap_walk;

static void ap_a11y_visit(const optics_ui_semantics *s, optics_gfx_rect bounds, optics_ui_id id,
                          optics_ui_id parent, void *user) {
    const ap_walk *walk = user;
    const optics_window_semantics sem = {.role = (optics_window_role)s->role,
                                         .name = s->name,
                                         .value = s->value,
                                         .description = s->description,
                                         .flags = s->flags};
    walk->visit(&sem, bounds, id, parent, walk->user);
}

static void ap_a11y_walk(void *user, optics_window_a11y_visit_fn visit, void *visit_user) {
    ap_app *app = user;
    ap_walk walk = {.visit = visit, .user = visit_user};
    optics_ui_accessibility_walk(app->ui, ap_a11y_visit, &walk);
}

static void ap_a11y_activate(void *user, optics_window_node_id id) {
    ap_app *app = user;
    optics_ui_a11y_activate(app->ui, id);
}

/* Focus without activation: what a client means by "move to this element". */
static void ap_a11y_focus(void *user, optics_window_node_id id) {
    ap_app *app = user;
    optics_ui_set_focus(app->ui, id);
}

/* ------------------------------------------------------------------ */
/*  Entry point                                                        */
/* ------------------------------------------------------------------ */

optics_window_ui_host optics_app__bind(ap_app *app, const optics_app_opts *opts) {
    *app = (ap_app){.opts = opts};
#if OPTICS_DEVTOOLS_ENABLED
    if (opts) {
        switch (opts->devtools) {
        case OPTICS_APP_DEVTOOLS_ON:
            app->devtools_active = true;
            break;
        case OPTICS_APP_DEVTOOLS_ENV: {
            const char *env = getenv("OPTICS_DEVTOOLS");
            if (env && (strcmp(env, "1") == 0 || strcmp(env, "true") == 0)) {
                app->devtools_active = true;
            } else if (env && strcmp(env, "open") == 0) {
                app->devtools_active = true;
                app->devtools.open = true;
            }
            break;
        }
        case OPTICS_APP_DEVTOOLS_OFF:
        default:
            break;
        }
        if (app->devtools_active)
            app->devtools.overlays = OPTICS_UI_DEVTOOLS_OVERLAY_SELECTION;
    }
#endif
    return (optics_window_ui_host){
        .user = app,
        .start = ap_start,
        .stop = ap_stop,
        .destroy = ap_destroy,
        .frame = ap_frame,
        .set_scale = ap_set_scale,
        .set_color_scheme = ap_set_color_scheme,
        .set_a11y_prefs = ap_set_a11y_prefs,
        .paste = ap_paste,
        .drop = ap_drop,
        .quiesce = ap_quiesce,
        .damage_rects = ap_damage_rects,
        .snapshot_create = ap_snapshot_create,
        .snapshot_submit = ap_snapshot_submit,
        .snapshot_activate = ap_snapshot_activate,
        .snapshot_retain = ap_snapshot_retain,
        .snapshot_release = ap_snapshot_release,
        .a11y_walk = ap_a11y_walk,
        .a11y_activate = ap_a11y_activate,
        .a11y_focus = ap_a11y_focus,
    };
}

OPTICS_APP_API int optics_app_run(const optics_app_opts *opts) {
    if (!opts)
        return 1;

    ap_app app;
    const optics_window_ui_host host = optics_app__bind(&app, opts);
    g_active_app = &app;
    const int rc = optics_window_run(&(optics_window_opts){
        .title = opts->title,
        .app_id = opts->app_id,
        .width = opts->width,
        .height = opts->height,
        .dark = opts->dark,
        .ui = &host,
        .log_raw = opts->log_raw,
        .no_clear = opts->no_clear,
        .client_side_decorations = opts->client_side_decorations,
        .on_event = opts->on_event,
        .record = opts->record,
        .prepare = opts->prepare,
        .user = opts->user,
    });
    g_active_app = nullptr;
    return rc;
}

OPTICS_APP_API void optics_app_quit(void) {
    optics_window_close();
}

OPTICS_APP_API void optics_app_request_frame(void) {
    optics_window_request_animation_frame();
}

OPTICS_APP_API int optics_app_post(optics_app_main_fn fn, void *user) {
    return optics_window_post_to_main_thread(fn, user);
}

OPTICS_APP_API bool optics_app_get_geometry(int32_t *out_width, int32_t *out_height) {
    return optics_window_get_geometry(out_width, out_height);
}

OPTICS_APP_API bool optics_app_prefers_dark(void) {
    if (g_active_app)
        return g_active_app->dark;
    return optics_window_system_prefers_dark();
}

OPTICS_APP_API void optics_app_toggle_devtools(void) {
#if OPTICS_DEVTOOLS_ENABLED
    if (g_active_app && g_active_app->devtools_active) {
        g_active_app->devtools.open = !g_active_app->devtools.open;
        if (!g_active_app->devtools.open)
            g_active_app->devtools.picking = false;
        optics_window_request_animation_frame();
    }
#endif
}

/* ------------------------------------------------------------------ */
/*  Headless application session                                       */
/* ------------------------------------------------------------------ */

struct optics_app_headless {
    optics_app_opts opts;
    ap_app app;
    optics_window_ui_host host;
    optics_window_headless *window;
};

static optics_window_event_disposition ap_headless_on_event(optics_window_event *ev, void *user) {
    optics_app_headless *s = user;
    if (!s || !s->opts.on_event)
        return OPTICS_WINDOW_EVENT_PASS;
    ap_app *prev = g_active_app;
    g_active_app = &s->app;
    optics_window_event_disposition disp = s->opts.on_event(ev, s->opts.user);
    g_active_app = prev;
    return disp;
}

static void ap_headless_record(optics_gfx_encoder *enc, float scale, void *user) {
    optics_app_headless *s = user;
    if (!s || !s->opts.record)
        return;
    ap_app *prev = g_active_app;
    g_active_app = &s->app;
    s->opts.record(enc, scale, s->opts.user);
    g_active_app = prev;
}

static void ap_headless_prepare(optics_gfx_frame *frame, optics_gfx_canvas *canvas,
                                optics_gfx_device *device, float scale, void *user) {
    optics_app_headless *s = user;
    if (!s || !s->opts.prepare)
        return;
    ap_app *prev = g_active_app;
    g_active_app = &s->app;
    s->opts.prepare(frame, canvas, device, scale, s->opts.user);
    g_active_app = prev;
}

OPTICS_APP_API optics_gfx_result optics_app_headless_create(const optics_app_headless_opts *opts,
                                                            optics_app_headless **out) {
    if (!opts || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;

    optics_app_headless *s = calloc(1u, sizeof *s);
    if (!s)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;

    s->opts = opts->app;
    s->host = optics_app__bind(&s->app, &s->opts);

    optics_window_headless_desc wdesc = {
        .width = s->opts.width,
        .height = s->opts.height,
        .scale = opts->scale,
        .dark = s->opts.dark,
        .gpu = opts->gpu,
        .no_clear = s->opts.no_clear,
        .ui = &s->host,
        .on_event = s->opts.on_event ? ap_headless_on_event : nullptr,
        .record = s->opts.record ? ap_headless_record : nullptr,
        .prepare = s->opts.prepare ? ap_headless_prepare : nullptr,
        .user = s,
    };

    ap_app *prev = g_active_app;
    g_active_app = &s->app;
    optics_gfx_result res = optics_window_headless_create(&wdesc, &s->window);
    g_active_app = prev;
    if (res != OPTICS_GFX_OK) {
        free(s);
        return res;
    }

    *out = s;
    return OPTICS_GFX_OK;
}

OPTICS_APP_API void optics_app_headless_destroy(optics_app_headless *s) {
    if (!s)
        return;
    ap_app *prev = g_active_app;
    g_active_app = &s->app;
    optics_window_headless_destroy(s->window);
    g_active_app = prev;
    free(s);
}

OPTICS_APP_API optics_gfx_result optics_app_headless_step(optics_app_headless *s,
                                                          float dt_seconds) {
    if (!s || !s->window)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    ap_app *prev = g_active_app;
    g_active_app = &s->app;
    optics_gfx_result res = optics_window_headless_step(s->window, dt_seconds);
    g_active_app = prev;
    return res;
}

OPTICS_APP_API optics_window_headless *optics_app_headless_window(optics_app_headless *s) {
    return s ? s->window : nullptr;
}
