/*
 * window/headless.h — portable, deterministic headless window session.
 *
 * Drives the exact same optics_window_ui_host, pre-fold event seam (ADR-0107),
 * host display-list recording (ADR-0127), damage ledger (ADR-0205), and
 * presentation pipeline as a native backend, without requiring a display
 * server, compositor, or OS window.
 *
 * Compiles identically on Linux, macOS, Windows, and backend-less builds.
 * Supports two rendering modes:
 *   - CPU canvas (gpu = false, default): zero Vulkan dependency, deterministic
 *     in-memory RGBA8 pixel readback.
 *   - Vulkan offscreen surface (gpu = true): real headless Vulkan device and
 *     offscreen surface with damage-tracked frames and RGBA8 readback.
 */
#ifndef OPTICS_WINDOW_HEADLESS_H
#define OPTICS_WINDOW_HEADLESS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <optics/gfx/core.h>
#include <optics/window/a11y.h>
#include <optics/window/event.h>
#include <optics/window/host.h>
#include <optics/window/loop.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct optics_window_headless optics_window_headless;

typedef struct optics_window_headless_desc {
    int32_t width;                    /* initial logical width (0 = 800)                */
    int32_t height;                   /* initial logical height (0 = 600)               */
    float scale;                      /* device-pixel ratio (<= 0 = 1.0)                */
    bool dark;                        /* initial colour scheme                          */
    bool gpu;                         /* false = CPU canvas; true = Vulkan offscreen    */
    bool no_clear;                    /* skip canvas clear (preserves prepare pass)     */
    const optics_window_ui_host *ui;  /* optional UI layer (window/host.h)              */
    optics_window_event_fn on_event;  /* optional pre-fold event seam (ADR-0107)        */
    optics_window_start_fn start;     /* optional resource setup before first frame     */
    optics_window_stop_fn stop;       /* optional resource teardown before GPU teardown */
    optics_window_record_fn record;   /* optional host canvas recorder                  */
    optics_window_prepare_fn prepare; /* optional pre-canvas GPU pass (gpu = true)     */
    void *user;                       /* opaque pointer forwarded to callbacks          */
} optics_window_headless_desc;

/* Create and start a headless window session.
 * Runs ui->start (if any) and desc->start (if any) before returning.
 * Returns OPTICS_GFX_OK on success. */
[[nodiscard]] OPTICS_WINDOW_API optics_gfx_result optics_window_headless_create(
    const optics_window_headless_desc *desc, optics_window_headless **out);

/* Stop and destroy a headless window session in strict dependency order
 * (desc->stop -> ui->stop -> GPU idle -> ui->destroy -> gfx teardown).
 * Safe to call with nullptr. */
OPTICS_WINDOW_API void optics_window_headless_destroy(optics_window_headless *session);

/* Inject one platform-neutral event through the pre-fold event seam (ADR-0107)
 * and fold surviving payloads into the next frame's optics_window_input.
 * Returns true if the event survived `on_event`, false if dropped or invalid. */
OPTICS_WINDOW_API bool optics_window_headless_push_event(optics_window_headless *session,
                                                         const optics_window_event *ev);

/* Advance the session by one deterministic frame of `dt_seconds` (<= 0 uses
 * 1/60 s): folds queued input, builds the UI frame, records host content,
 * submits onto the CPU or Vulkan offscreen canvas, and activates the snapshot.
 * Returns OPTICS_GFX_OK on success. */
[[nodiscard]] OPTICS_WINDOW_API optics_gfx_result
optics_window_headless_step(optics_window_headless *session, float dt_seconds);

/* Query the current physical pixel dimensions of the backing canvas/surface. */
OPTICS_WINDOW_API bool optics_window_headless_pixel_size(const optics_window_headless *session,
                                                         uint32_t *out_width, uint32_t *out_height);

/* Copy the most recently presented frame as tightly-packed RGBA8 bytes
 * (width * height * 4 bytes) into `out_rgba`. */
[[nodiscard]] OPTICS_WINDOW_API optics_gfx_result optics_window_headless_read_pixels(
    const optics_window_headless *session, uint8_t *out_rgba, size_t byte_cap);

/* True once CLOSE was delivered or optics_window_close() / optics_app_quit()
 * was called during a step. */
[[nodiscard]] OPTICS_WINDOW_API bool
optics_window_headless_is_closed(const optics_window_headless *session);

/* Number of frames stepped so far. */
[[nodiscard]] OPTICS_WINDOW_API uint64_t
optics_window_headless_frame_count(const optics_window_headless *session);

/* True when the most recent step produced a presented frame (false when
 * skipped via optics_window_record_mark_static or skip_render). */
[[nodiscard]] OPTICS_WINDOW_API bool
optics_window_headless_last_presented(const optics_window_headless *session);

/* Walk the activated UI snapshot's semantic/accessibility tree. */
OPTICS_WINDOW_API void optics_window_headless_a11y_walk(const optics_window_headless *session,
                                                        optics_window_a11y_visit_fn visit,
                                                        void *visit_user);

/* Activate one semantic node (same verb as assistive technology). */
OPTICS_WINDOW_API void optics_window_headless_a11y_activate(optics_window_headless *session,
                                                            optics_window_node_id id);

/* Move keyboard focus to one semantic node without activating it. */
OPTICS_WINDOW_API void optics_window_headless_a11y_focus(optics_window_headless *session,
                                                         optics_window_node_id id);

#ifdef __cplusplus
}
#endif

#endif /* OPTICS_WINDOW_HEADLESS_H */
