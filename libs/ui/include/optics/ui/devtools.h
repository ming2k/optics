/*
 * ui/devtools.h — runtime in-process DevTools (ADR-0195).
 *
 * An in-process instrument built from ordinary ui widgets: it lays out, draws
 * and damages through the same engine it measures. It is headless by design —
 * ui has no windowing dependency and binds NO toggle shortcut. The host decides
 * when `state->open` flips (liboptics_app binds Ctrl+Shift+I on Linux/Windows
 * and Cmd+Option+I on macOS) and feeds host-owned metrics.
 *
 * Compile-time gating (ADR-0195): controlled by OPTICS_DEVTOOLS_ENABLED (set
 * by Meson's `-Ddevtools=auto|enabled|disabled` option; auto = enabled in debug
 * builds, disabled in release builds). When disabled, every entrypoint resolves
 * to a zero-cost inline no-op so release binaries carry zero DevTools code.
 *
 * Visual overlays (selection box/paint-rect, layout bounds, damage rects) are
 * painted outside the UI node tree — either baked into the immutable snapshot
 * display list after optics_ui_end or drawn via optics_ui_devtools_paint_overlay
 * — so they add zero UI nodes and perturb zero UI damage.
 */

#ifndef OPTICS_UI_DEVTOOLS_H
#define OPTICS_UI_DEVTOOLS_H

#include <optics/gfx/canvas.h>
#include <optics/ui.h>

#ifndef OPTICS_DEVTOOLS_ENABLED
#define OPTICS_DEVTOOLS_ENABLED 0
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef enum optics_ui_devtools_panel : uint32_t {
    OPTICS_UI_DEVTOOLS_ELEMENTS = 0,
    OPTICS_UI_DEVTOOLS_RENDERING,
    OPTICS_UI_DEVTOOLS_FRAME,
    OPTICS_UI_DEVTOOLS_INPUT_A11Y,
    OPTICS_UI_DEVTOOLS_PANEL_COUNT,
} optics_ui_devtools_panel;

/* Docking placement (ADR-0195). RIGHT and BOTTOM reserve viewport space on
 * the application root so DevTools never occludes the UI; OVERLAY floats over
 * the right edge with a drop shadow to preserve exact application dimensions. */
typedef enum optics_ui_devtools_dock : uint32_t {
    OPTICS_UI_DEVTOOLS_DOCK_RIGHT = 0,
    OPTICS_UI_DEVTOOLS_DOCK_BOTTOM = 1,
    OPTICS_UI_DEVTOOLS_DOCK_OVERLAY = 2,
    OPTICS_UI_DEVTOOLS_DOCK_COUNT,
} optics_ui_devtools_dock;

typedef enum optics_ui_devtools_overlay_flags : uint32_t {
    OPTICS_UI_DEVTOOLS_OVERLAY_NONE = 0,
    OPTICS_UI_DEVTOOLS_OVERLAY_SELECTION = 1u << 0,
    OPTICS_UI_DEVTOOLS_OVERLAY_LAYOUT_BOUNDS = 1u << 1,
    OPTICS_UI_DEVTOOLS_OVERLAY_DAMAGE = 1u << 2,
} optics_ui_devtools_overlay_flags;

#define OPTICS_UI_DEVTOOLS_MAX_ROWS 128 /* Elements tree rows shown per frame */
#define OPTICS_UI_DEVTOOLS_MAX_COLLAPSED 32
#define OPTICS_UI_DEVTOOLS_HISTORY_LEN 32
#define OPTICS_UI_DEVTOOLS_KEY_TRACE_LEN 8
#define OPTICS_UI_DEVTOOLS_ANNOUNCE_LEN 4
#define OPTICS_UI_DEVTOOLS_ANNOUNCE_TEXT_MAX 96

typedef struct optics_ui_devtools_key_trace {
    int key;
    uint32_t mods;
    uint64_t generation;
    bool repeat;
} optics_ui_devtools_key_trace;

typedef struct optics_ui_devtools_announce_entry {
    optics_ui_announcement_priority priority;
    char text[OPTICS_UI_DEVTOOLS_ANNOUNCE_TEXT_MAX];
} optics_ui_devtools_announce_entry;

/* Caller-owned value state. Zero-initialize with `{}`; upgrading DevTools
 * fields never requires changing call sites. */
typedef struct optics_ui_devtools_state {
    bool open;
    bool picking;
    optics_ui_id selected;
    optics_ui_devtools_panel panel;
    optics_ui_devtools_dock dock;
    float dock_size; /* logical px; 0 = default (420 right/overlay, 280 bottom) */
    bool resizing;
    float resize_start_cursor;
    float resize_start_size;
    uint32_t overlays;    /* bitmask of optics_ui_devtools_overlay_flags */
    float split_size;     /* Elements tree pane extent in logical px; 0 = default */
    optics_ui_id root_id; /* internal: DevTools subtree root id */

    /* Elements tree nodes the user collapsed (everything else is expanded).
     * When full, the oldest entry is forgotten (that node re-expands). */
    optics_ui_id collapsed[OPTICS_UI_DEVTOOLS_MAX_COLLAPSED];
    uint32_t collapsed_count;

    /* Rolling CPU frame-time history (ms) for the Frame panel. */
    float cpu_history[OPTICS_UI_DEVTOOLS_HISTORY_LEN];
    uint32_t cpu_history_head;
    uint32_t cpu_history_count;

    /* Recent key-press trace for the Input & A11y panel. */
    optics_ui_devtools_key_trace key_trace[OPTICS_UI_DEVTOOLS_KEY_TRACE_LEN];
    uint32_t key_trace_head;
    uint32_t key_trace_count;

    /* Recent live-region announcements drained by the host (ADR-0191/0195). */
    optics_ui_devtools_announce_entry announcements[OPTICS_UI_DEVTOOLS_ANNOUNCE_LEN];
    uint32_t announce_head;
    uint32_t announce_count;

    /* Last-frame damage snapshot for zero-damage visual overlay painting. */
    optics_gfx_rect last_damage[OPTICS_UI_DAMAGE_RECTS_CAPACITY];
    uint32_t last_damage_count;
} optics_ui_devtools_state;

/* Host-supplied measurements. Every field is optional: 0 means "unknown" and
 * DevTools renders it as "n/a". It never invents a number. */
typedef struct optics_ui_devtools_metrics {
    uint32_t struct_size;    /* set to sizeof(optics_ui_devtools_metrics) */
    float cpu_frame_ms;      /* previous build + layout, host-measured; 0 = unknown */
    float gpu_frame_ms;      /* last completed frame, 0 = unknown */
    uint32_t draw_commands;  /* last presented frame, 0 = unknown */
    uint32_t passes;         /* last presented frame, 0 = unknown */
    size_t bytes_resident;   /* host allocator attribution, 0 = unknown */
    uint32_t frame_allocs;   /* steady-state heap allocs this frame */
    bool frame_allocs_known; /* true when host instruments steady-state allocs */
    /* The damage set the host named for the frame it is presenting (the
     * result of optics_ui_damage_rects from the previous end). Optional. */
    const optics_gfx_rect *damage;
    uint32_t damage_count;
} optics_ui_devtools_metrics;

#define OPTICS_UI_DEVTOOLS_METRICS_INIT                                                            \
    (optics_ui_devtools_metrics) {                                                                 \
        .struct_size = (uint32_t)sizeof(optics_ui_devtools_metrics)                                \
    }

typedef struct optics_ui_devtools_opts {
    const char *id;                            /* identity seed; nullptr = "devtools" */
    optics_ui_devtools_state *state;           /* required, caller-owned */
    const optics_ui_devtools_metrics *metrics; /* optional */
    float width; /* 0 = 400 logical px (clamped on narrow viewports) */
} optics_ui_devtools_opts;

#if OPTICS_DEVTOOLS_ENABLED

/* Build the DevTools drawer for this frame. Returns true while `state->open`
 * is true. Never checks or consumes any toggle shortcut. Must be called inside
 * optics_ui_begin/optics_ui_end, after the application's own build. */
OPTICS_UI_NODISCARD OPTICS_UI_API bool optics_ui_devtools(optics_ui *ui,
                                                          const optics_ui_devtools_opts *opts);

/* Paint enabled visual overlays (selection box vs paint rect, layout bounds,
 * damage rects) directly onto `canvas`, outside the UI node tree and without
 * perturbing UI damage. Snapshot-based hosts (including liboptics_app) get
 * these overlays automatically inside optics_ui_snapshot_submit; custom hosts
 * submitting directly to a canvas may call this after UI replay. */
OPTICS_UI_API void optics_ui_devtools_paint_overlay(const optics_ui *ui,
                                                    const optics_ui_devtools_state *state,
                                                    optics_gfx_canvas *canvas);

/* Record a drained live-region announcement into `state`'s bounded history ring
 * so the Input & A11y panel can display recent announcements even after the
 * host drains optics_ui_take_announcement. */
OPTICS_UI_API void optics_ui_devtools_record_announcement(optics_ui_devtools_state *state,
                                                          const char *text,
                                                          optics_ui_announcement_priority priority);

#else

OPTICS_UI_NODISCARD static inline bool optics_ui_devtools(optics_ui *ui,
                                                          const optics_ui_devtools_opts *opts) {
    (void)ui;
    (void)opts;
    return false;
}

static inline void optics_ui_devtools_paint_overlay(const optics_ui *ui,
                                                    const optics_ui_devtools_state *state,
                                                    optics_gfx_canvas *canvas) {
    (void)ui;
    (void)state;
    (void)canvas;
}

static inline void
optics_ui_devtools_record_announcement(optics_ui_devtools_state *state, const char *text,
                                       optics_ui_announcement_priority priority) {
    (void)state;
    (void)text;
    (void)priority;
}

#endif /* OPTICS_DEVTOOLS_ENABLED */

#ifdef __cplusplus
}
#endif

#endif /* OPTICS_UI_DEVTOOLS_H */
