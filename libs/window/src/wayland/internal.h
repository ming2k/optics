/* Private state shared by the Wayland protocol handlers and frame loop. */
#ifndef OPTICS_WINDOW_WAYLAND_INTERNAL_H
#define OPTICS_WINDOW_WAYLAND_INTERNAL_H

#include "a11y/a11y_internal.h"
#include "a11y/a11y_prefs_internal.h"
#include "input/platform_input.h"
#include "input/platform_keymap.h"
#include "input/platform_text.h"
#include "platform_internal.h"
#include "platform_wakeup.h"
#include "theme_watch_internal.h"
#include "wayland/tablet.h"

#include <optics/window/a11y.h>
#include <optics/window/cursor.h>
#include <optics/window/dnd.h>
#include <optics/window/state.h>
#include <optics/window/theme.h>

#include <optics/gfx.h>

#include "primary-selection-unstable-v1-client-protocol.h"
#include "tablet-unstable-v2-client-protocol.h"
#include "text-input-unstable-v3-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-foreign-unstable-v2-client-protocol.h"
#include "xdg-shell-client-protocol.h"
#include <wayland-client.h>
#include <xkbcommon/xkbcommon-compose.h>
#include <xkbcommon/xkbcommon.h>

#include "cursor-shape-v1-client-protocol.h"
#include "fd_observe.h"
#include "fractional-scale-v1-client-protocol.h"
#include "frame/display_pacer.h"
#include "frame/frame_mailbox.h"
#include "frame/surface_geometry.h"
#include "input/cursor_internal.h"
#include "presentation-time-client-protocol.h"
#include "ui_host.h"
#include "viewporter-client-protocol.h"
#include "wayland/pace_trace.h"
#include "xdg-activation-v1-client-protocol.h"
#include <linux/input-event-codes.h> /* BTN_LEFT / BTN_RIGHT / BTN_MIDDLE — Linux-only, this file only */
#include <sched.h>
#include <semaphore.h>
#include <sys/resource.h>

#include <ctype.h>
#include <errno.h>
#include <locale.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

/* focus.c maps Tab from this portable keycode (ADR-0029). */
#define WP_KEY_TAB 258

/* ------------------------------------------------------------------ */
/*  Platform state                                                     */
/* ------------------------------------------------------------------ */

/* A cursor role belongs to a single device. Tablet surfaces cannot be
 * reassigned to another tool, even after proximity_out. */
typedef struct wp_cursor_target {
    struct wl_surface *cursor_surface;
    optics_gfx_point position; /* last coordinates from this device */
    struct wp_cursor_shape_device_v1 *device;
    struct zwp_tablet_tool_v2 *tool;
    uint32_t serial;
    int32_t scale;
    bool focused;
} wp_cursor_target;

/* One wl_output binding so we can read its scale. */
#define WP_MAX_OUTPUTS 8
enum : uint32_t { WP_MAX_PENDING_PRESENTATION_FEEDBACK = 16 };
typedef struct wp_output {
    struct wl_output *wl;
    uint32_t name; /* registry global name (for global_remove) */
    int scale;     /* output integer scale (1, 2, 3 …) */
    bool entered;  /* surface currently on this output */
} wp_output;

/* MIME types advertised by a data/primary-selection offer. Offers announce
 * their types via offer events BEFORE the selection/enter event binds them,
 * so types accumulate into a `pending` slot first and move into the matching
 * bound slot when the offer is bound. This is what real MIME negotiation
 * (paste / drop) keys off. The `offer` member is an identity cookie only —
 * it holds a wl_data_offer or a zwp_primary_selection_offer_v1 and is only
 * ever compared, never dereferenced through this struct. */
struct wp_offer_mimes {
    struct wl_data_offer *offer;
    bool uri_list;           /* text/uri-list                */
    bool text_utf8;          /* text/plain;charset=utf-8     */
    bool text_plain;         /* text/plain                   */
    bool gnome_copied_files; /* x-special/gnome-copied-files */
};

typedef struct wp_ime_state {
    struct zwp_text_input_manager_v3 *manager;
    struct zwp_text_input_v3 *input;
    struct wl_surface *surface;

    /* Per-widget IM ownership: the text input is enabled exactly while the
     * window has keyboard focus AND a ui text widget is focused
     * (re-evaluated once per frame after optics_ui_end — see wp_ime_update).
     * `surr` is the last surrounding text reported to the compositor, so
     * set_surrounding_text goes out only on content/cursor changes. */
    bool active;
    char *surr;
    size_t surr_len;
    uint32_t surr_cursor;
    int32_t cursor_x, cursor_y, cursor_w, cursor_h;
    bool cursor_valid;

    /* Pending IME state (double-buffered by text-input-v3 done event).
     * commit is sized like optics_window_input.text_utf8: a full-sentence IME
     * conversion must survive staging before the boundary-aware append
     * clips it into the per-frame accumulator. */
    struct {
        char commit[OPTICS_WINDOW_TEXT_MAX];
        char preedit[OPTICS_WINDOW_PREEDIT_MAX];
        int32_t preedit_cursor_begin;
        int32_t preedit_cursor_end;
        uint32_t delete_before;
        uint32_t delete_after;
        bool has_commit;
        bool has_preedit;
        bool has_delete;
    } pending;
} wp_ime_state;

/* Only xdg_surface.configure publishes a batch. Role state persists until
 * replaced, while a requested size belongs to one configure. */
typedef struct wp_pending_configure {
    optics_window_state state;
    optics_window_frame_hints hints;
    int width, height;
    int bounds_w, bounds_h;
} wp_pending_configure;

/* The host may consume a press before it reaches the UI accumulator.
 * Keep the native grab independent of the folded button state. */
typedef enum wp_button_source : uint8_t {
    WP_SOURCE_NONE,
    WP_SOURCE_POINTER,
    WP_SOURCE_TOUCH,
    WP_SOURCE_TABLET,
} wp_button_source;

typedef struct wp_platform {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct xdg_wm_base *wm_base;
    struct xdg_activation_v1 *activation;
    uint32_t activation_name;
    struct wl_seat *seat;
    uint32_t seat_name; /* registry global name (for global_remove) */
    struct zxdg_decoration_manager_v1 *deco_mgr;

    struct wl_data_device_manager *data_device_mgr;
    struct wl_data_device *data_device;
    struct wl_data_offer *selection_offer; /* current clipboard offer */
    struct wl_data_offer *dnd_offer;       /* current drag offer         */
    struct wl_data_offer *dnd_job_offer;   /* offer owned by an in-flight
                                              async drop read (item: the
                                              read runs on a helper thread;
                                              finish+destroy on delivery)  */
    struct wl_data_source *copy_source;    /* our outgoing selection  */
    char *copy_buf;                        /* text we currently advertise for copy     */
    size_t copy_len;
    uint32_t menu_serial;
    bool menu_press;          /* scoped to synchronous secondary button dispatch */
    uint32_t last_serial;     /* most recent input serial (set_selection) */
    bool dnd_inside;          /* drag currently over our surface           */
    optics_gfx_point dnd_pos; /* last reported drag position (surface px)  */

    /* Drag-and-drop source state (ADR-0086) */
    struct wl_data_source *drag_source;
    optics_window_dnd_source drag_info;
    char *drag_text_buf;
    size_t drag_text_len;
    bool drag_active;

    /* Primary selection (zwp_primary_selection_unstable_v1): the X11-style
     * middle-click clipboard. clip_set_text mirrors the copy onto it; a
     * middle-button press requests its text and pastes it (async, like the
     * clipboard paste path). */
    struct zwp_primary_selection_device_manager_v1 *primsel_mgr;
    struct zwp_primary_selection_device_v1 *primsel_device;
    struct zwp_primary_selection_offer_v1 *primsel_offer;
    struct zwp_primary_selection_source_v1 *primsel_source;
    struct wp_offer_mimes primsel_pending_mimes, primsel_offer_mimes;

    struct wp_offer_mimes pending_offer_mimes, selection_offer_mimes, dnd_offer_mimes;

    /* Pointer + keyboard + touch (touch is optional). */
    struct wl_pointer *pointer;
    wp_scroll_frame scroll_frame;
    struct wl_keyboard *keyboard;
    struct wl_touch *touch;
    wp_button_source held_by[OPTICS_WINDOW_BUTTON_COUNT];
    uint32_t press_serial;   /* primary pointer or touch press only */
    int32_t touch_active_id; /* valid only for WP_SOURCE_TOUCH */

    struct wl_surface *surface;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *toplevel;
    struct zxdg_toplevel_decoration_v1 *deco;

    /* xdg-foreign-unstable-v2: exports a stable handle naming this window,
     * passed to portal dialogs (linux/file_dialog_portal.c) as parent_window so
     * the picker stays modal to us. */
    struct zxdg_exporter_v2 *foreign_exporter;
    struct zxdg_exported_v2 *foreign_exported;
    char foreign_handle[80]; /* empty until the compositor answers */

    struct wp_cursor_shape_manager_v1 *cursor_shape_mgr;
    uint32_t cursor_shm_name;
    struct wl_shm *cursor_shm;
    struct wl_cursor_theme *cursor_themes[OPTICS_WINDOW_CURSOR_MAX_SCALE];
    wp_cursor_target mouse, pen;
    struct xkb_context *xkb_ctx;
    struct xkb_keymap *xkb_keymap;
    struct xkb_state *xkb_state;
    /* Keep the press-time id through layout and Num Lock changes. */
    int key_ids[KEY_CNT];
    bool enter_keys_pending;

    /* Dead-key composition (xkbcommon-compose): fed each non-repeat key
     * press; a completed sequence replaces the key's own UTF-8 text. NULL
     * when no compose table exists for the locale (dead keys then fall
     * through as ordinary keysyms). */
    struct xkb_compose_table *compose_table;
    struct xkb_compose_state *compose_state;

    /* Client-side key repeat, driven by the compositor's repeat_info: a
     * timerfd in wp_pump_events' poll set fires after `repeat_delay` ms and
     * then every 1000/`repeat_rate` ms while `rep_key` is held. rate 0 (or
     * no repeat_info ever received, e.g. wl_keyboard < v4) disables repeat.
     * Cancelled on key release, kb_leave, a new key press, or a modifier
     * change. */
    int repeat_fd;
    int32_t repeat_rate;  /* chars/sec, 0 = disabled */
    int32_t repeat_delay; /* ms before the first repeat */
    uint32_t rep_key;     /* evdev keycode being repeated */
    int rep_ui_key;       /* its resolved ui key id (0 = unmappable) */
    bool rep_active;      /* timer armed */

    bool kb_focused;
    wp_ime_state ime;

    wp_output outputs[WP_MAX_OUTPUTS];
    int n_outputs;
    float scale; /* active logical -> device pixel scale (>= 1.0, fractional when viewporter active)
                  */
    float pending_scale; /* latest preferred scale from fractional-scale or outputs */
    bool has_fractional_scale;

    struct wp_fractional_scale_manager_v1 *fractional_scale_mgr;
    struct wp_fractional_scale_v1 *fractional_scale_obj;
    struct wp_viewporter *viewporter;
    struct wp_viewport *viewport;
    /* Surface geometry (buffer scale / viewport destination / opaque region)
     * staged on the wl_surface and awaiting a commit, and the geometry of the
     * buffer last committed. Touched only under surface_mutex by whichever
     * thread presents, and only immediately before a present (ADR-0178). */
    optics_window_surface_geometry geometry_pending;
    optics_window_surface_geometry geometry_committed;
    bool has_geometry_pending;
    bool has_geometry_committed;

    int width, height; /* surface size in *logical* pixels      */
    optics_window_state state;
    optics_window_frame_hints hints;
    wp_pending_configure pending;
    optics_window_frame_configure configure; /* event thread only */
    _Atomic(uint64_t) resize_generation;     /* obsolete packets before GPU acquisition */
    /* Present thread (or inline equivalent), under surface_mutex if threaded. */
    uint64_t acked_generation;
    uint64_t required_paint_generation; /* highest configure needing a new buffer */
    bool ack_pending_commit;
    int normal_w, normal_h; /* floating size for a compositor-delegated restore */
    bool running;
    bool configure_needs_paint;      /* includes a full repaint after suspension */
    bool configure_needs_build;      /* state/hint configure awaiting a build pass */
    bool resized;                    /* size or scale changed -> resize swap  */
    bool animation_frame_requested;  /* host asked for active-rate follow-up */
    int64_t wake_deadline_ns;        /* earliest host-scheduled wake deadline; 0 = none */
    bool record_static;              /* host declared this frame's canvas content static */
    bool frame_skip_render;          /* host asked to skip rendering but keep the active cadence */
    const optics_window_ui_host *ui; /* live UI host; null before start / after teardown */
    optics_window_ui_frame ui_frame; /* report of the most recent UI frame   */

    /* Live colour-scheme watching + accessibility bridge: optional, fail-soft. */
    bool theme_watching;
    bool a11y_prefs_watching;
    bool a11y_running;
    int a11y_fd;

    /* Cross-thread wakeup seam (platform_wakeup.h): an eventfd in the
     * wp_pump_events poll set. The colour-scheme watcher's pump thread posts
     * through it; the loop drains the queue on this thread. */
    int wakeup_fd;

    /* --- Display pacing (ADR-0122) ---------------------------------------
     * Presentation is paced by the display, not by a client timer. Two
     * compositor signals drive the loop:
     *
     *   wl_surface.frame        — the grant to draw the next frame. Requested
     *                             before each commit; the callback is what the
     *                             frame loop waits for instead of sleeping on
     *                             a hardcoded 60 Hz period.
     *   wp_presentation_feedback— the compositor's own report of when the
     *                             frame reached the display (latency / dropped
     *                             frames) and the real refresh interval, which
     *                             is how 120/144 Hz is learned rather than
     *                             assumed.
     *
     * `refresh_ns` stays 0 until one of those two sources reports a value;
     * the pacer then falls back to its "refresh rate not learned yet" period
     * rather than a hardcoded 60 Hz target. */
    struct wp_presentation *presentation;
    struct wp_presentation_feedback *pending_feedback[WP_MAX_PENDING_PRESENTATION_FEEDBACK];
    uint32_t next_feedback_slot;
    int64_t presentation_clock_id;
    wp_pace_trace *pace_trace;    /* main-thread writes */
    struct wl_callback *frame_cb; /* outstanding wl_surface.frame, or NULL  */
    bool frame_cb_pending;        /* requested, not yet fired              */
    int64_t frame_cb_deadline_ns; /* main-thread watchdog on the request */
    uint64_t pulse_token;         /* main thread: token of the newest frame_cb (monotonic) */
    _Atomic(uint64_t) pulse_committed_token; /* presenter: newest token committed */
    _Atomic(uint64_t) pulse_aborted_token;   /* presenter: token a failed present stranded */
    bool frame_cb_fired;                     /* fired this iteration                  */
    int64_t frame_cb_time_ns;                /* compositor timestamp of that callback */
    int64_t refresh_ns;                      /* learned display period; 0 = unknown   */

    /* Decoupled dual-thread presentation engine (ADR-0124) */
    optics_window_frame_mailbox mailbox;
    pthread_t present_thread;
    pthread_mutex_t surface_mutex;
    bool has_surface_mutex;
    sem_t present_sem;
    _Atomic(bool) presenter_running;
    _Atomic(bool) presenter_retry;
    _Atomic(optics_gfx_result) presenter_error;
    bool has_presenter_thread;

    optics_window_accum acc;
} wp_platform;

/* The platform published for the context-free public APIs (window/window.h,
 * window/cursor.h, window/dnd.h); null outside optics_window_run. Defined in
 * wayland/run.c. */
extern thread_local wp_platform *g_active_pl;

[[nodiscard]] bool wp_toplevel_init(wp_platform *pl, bool client_side_decorations);
void wp_toplevel_destroy(wp_platform *pl);
void wp_ack_frame(wp_platform *pl, optics_window_frame_configure configure);
[[nodiscard]] bool wp_ack_compatible_locked(wp_platform *pl,
                                            optics_window_frame_configure configure);
[[nodiscard]] static inline bool wp_frame_obsolete(const wp_platform *pl,
                                                   optics_window_frame_configure configure) {
    return configure.generation <
           atomic_load_explicit(&pl->resize_generation, memory_order_acquire);
}

/* Display, seat and text input */
void wp_wakeup_kick(void *user);
[[nodiscard]] bool wp_bind_globals(wp_platform *pl);
[[nodiscard]] bool wp_create_window(wp_platform *pl, const optics_window_opts *cfg);
bool wp_pump_events(wp_platform *pl, int timeout_ms);
void wp_disconnect(wp_platform *pl);
[[nodiscard]] bool wp_init_keyboard(wp_platform *pl);
void wp_bind_seat(wp_platform *pl, uint32_t name, uint32_t version);
void wp_bind_tablet_manager(wp_platform *pl, uint32_t name, uint32_t version);
void wp_seat_removed(wp_platform *pl);
void wp_seat_release(struct wl_seat *seat);
void wp_seat_shutdown(wp_platform *pl);
void wp_drain_repeats(wp_platform *pl);
void wp_ime_attach(wp_platform *pl);
void wp_ime_lost_focus(wp_platform *pl);
void wp_ime_drain(wp_platform *pl, optics_window_input *in);
void wp_ime_update(wp_platform *pl);
void wp_ime_detach(wp_platform *pl);

/* Frame grants, presentation and worker lifetime */
enum : uint32_t { WP_FRAME_CALLBACK_TIMEOUT_MS = 200 };

typedef struct wp_present_context {
    wp_platform *pl;
    optics_gfx_device *device;
    optics_gfx_surface *surface;
    optics_gfx_canvas *canvas;
    const optics_window_opts *cfg;
    wp_pace_trace *trace;
} wp_present_context;

void wp_presenter_start(wp_present_context *ctx);
[[nodiscard]] bool wp_presenter_stop(wp_platform *pl);
optics_gfx_result wp_present_frame(wp_platform *pl, optics_gfx_surface *surface,
                                   optics_gfx_frame *frame, optics_window_surface_geometry want,
                                   optics_window_frame_configure configure,
                                   wp_present_times *times);
void wp_commit_without_buffer(wp_platform *pl);
void wp_request_pulse(wp_platform *pl);
void wp_cancel_pulse(wp_platform *pl);
void wp_arm_paint_pulse(wp_platform *pl, bool *pulse_from_paint);
void wp_trace_present(wp_pace_trace *trace, uint64_t token, int64_t start, int64_t acquired,
                      int64_t recorded, int64_t submitted, optics_gfx_result result,
                      int64_t host_record_ns, wp_present_times times);
void wp_presenter_on_present_aborted(wp_platform *pl);

/* ---- wayland/cursor.c --------------------------------------------- */

void wp_cursor_begin(void);
/* A null tool identifies the mouse. Only cursor.c assigns surface roles. */
void wp_cursor_focus(void *user, struct zwp_tablet_tool_v2 *tool, uint32_t serial, bool focused);
void wp_cursor_reset(wp_cursor_target *target);
void wp_cursor_rescale(wp_platform *pl);
void wp_cursor_drop_shm(wp_platform *pl);
void wp_cursor_cleanup(wp_platform *pl);

/* ---- wayland/data.c ----------------------------------------------- */

/* Create the seat's data devices once both the manager and the seat exist. */
void wp_data_cleanup(wp_platform *pl);
void wp_maybe_create_data_device(wp_platform *pl);
void wp_maybe_create_primsel_device(wp_platform *pl);

/* Paste the primary selection (middle click) through the async read path. */
void wp_primsel_paste(wp_platform *pl);

/* optics_window_ui_services: clipboard and drag source for the UI layer. `user` is the
 * wp_platform. A text request is answered later through optics_window_ui_host.paste. */
void wp_clip_set_text(const char *utf8, size_t len, void *user);
void wp_clip_request_text(void *user);
int wp_start_drag(const char *text, size_t len, uint32_t actions, void *user);

#endif /* OPTICS_WINDOW_WAYLAND_INTERNAL_H */
