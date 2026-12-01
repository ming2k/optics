/*
 * ui/inspector.h — the runtime developer inspector (ADR-0189).
 *
 * An in-process instrument built from ordinary ui widgets: it lays out, draws
 * and damages through the same engine it measures. It is headless by design —
 * ui has no windowing dependency — the host decides when it is visible (the
 * app shell binds F12) and feeds it measurements it already owns.
 *
 * The inspector is one ABS node in OPTICS_UI_BAND_NOTIFY, docked to the right
 * edge. While `*open` is false the call costs one F12 key check.
 */

#ifndef OPTICS_UI_INSPECTOR_H
#define OPTICS_UI_INSPECTOR_H

#include <optics/ui.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Host measurements. Every field is optional: 0 means "unknown" and the
 * inspector renders it as "n/a". It never invents a number. */
typedef struct optics_ui_inspector_metrics {
    uint32_t struct_size;   /* zero-init; the callee reads this size only */
    float cpu_frame_ms;     /* previous build + layout, host-measured; 0 = unknown */
    float gpu_frame_ms;     /* last completed frame, 0 = unknown */
    uint32_t draw_commands; /* last presented frame, 0 = unknown */
    uint32_t passes;        /* last presented frame, 0 = unknown */
    size_t bytes_resident;  /* host allocator attribution, 0 = unknown */
    uint32_t text_glyphs;   /* atlas glyph count, 0 = unknown */
    /* The damage set the host named for the frame it is presenting (the
     * result of optics_ui_damage_rects from the previous end). Optional; the
     * Damage panel lists it and the Frame panel counts it. */
    const optics_gfx_rect *damage;
    uint32_t damage_count;
} optics_ui_inspector_metrics;

typedef enum optics_ui_inspector_panel : uint32_t {
    OPTICS_UI_INSPECTOR_TREE = 0,
    OPTICS_UI_INSPECTOR_LAYOUT,
    OPTICS_UI_INSPECTOR_DAMAGE,
    OPTICS_UI_INSPECTOR_A11Y,
    OPTICS_UI_INSPECTOR_FRAME,
    OPTICS_UI_INSPECTOR_PANEL_COUNT,
} optics_ui_inspector_panel;

#define OPTICS_UI_INSPECTOR_MAX_ROWS 48

typedef struct optics_ui_inspector_opts {
    const char *id;         /* identity seed; nullptr = "inspector" */
    bool *open;             /* required, in-out: F12 on the press edge toggles */
    optics_ui_id *selected; /* in-out: selected node id (0 = none) */
    bool *picking;          /* in-out: element picker armed; the next primary
                             * press selects what it hit and disarms */
    optics_ui_inspector_metrics metrics;
    optics_ui_inspector_panel *panel; /* in-out, optional (default TREE) */
    float width;                      /* 0 = 380 logical px */
} optics_ui_inspector_opts;

/* Build the inspector for this frame. Returns true while it is visible (i.e.
 * after this call `*open` is true), so a host can reserve space if it wants
 * to. Must be called inside optics_ui_begin/optics_ui_end, after the
 * application's own build. */
OPTICS_UI_NODISCARD OPTICS_UI_API bool optics_ui_inspector(optics_ui *ui,
                                                           const optics_ui_inspector_opts *opts);

#ifdef __cplusplus
}
#endif

#endif /* OPTICS_UI_INSPECTOR_H */
