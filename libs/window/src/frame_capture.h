/* frame_capture.h — developer frame capture for windowed backends.
 *
 * Wired into all windowed backends (Wayland, Win32, Cocoa). When
 * `OPTICS_WINDOW_CAPTURE=<path>` is set before the loop starts, presented
 * frames are read back and written to `<path>` as a binary PPM (P6, RGB8,
 * top-left origin). The file is replaced atomically (write to `<path>.tmp`,
 * then replace), so a viewer never observes a torn image. Captures are
 * throttled to one per `OPTICS_WINDOW_CAPTURE_INTERVAL_MS` (default 250,
 * floored at 1) because each one waits for the GPU copy; with the variable
 * unset both entry points are a single cached branch.
 *
 * This exists so agents and CI can verify rendered output on compositors that
 * refuse screen-capture protocols. It writes a trivial uncompressed raster and
 * parses nothing, so it stays inside the core purity boundary (ADR-0174).
 */

#ifndef OPTICS_WINDOW_FRAME_CAPTURE_H
#define OPTICS_WINDOW_FRAME_CAPTURE_H

#include <optics/gfx.h>
#include <stdint.h>

/* One armed capture: the exact surface region whose pixels the armed frame's
 * readback will hold. A zeroed job means "not armed" — call sites pass the
 * same value to optics_window__capture_write and it writes nothing. */
typedef struct optics_window__capture_job {
    uint32_t width;
    uint32_t height;
} optics_window__capture_job;

/* Arm one capture of `surface`'s next submitted frame. Call after the frame's
 * drawing is recorded and before optics_gfx_frame_submit; on return `*out` is
 * either the region to collect or zero. Arms nothing when capture is
 * disabled, the throttle window has not elapsed, the surface has no extent,
 * or the readback request fails. */
void optics_window__capture_arm(optics_gfx_surface *surface, optics_gfx_frame *frame,
                                optics_window__capture_job *out);

/* Collect an armed capture and write it as a PPM. Call after the frame was
 * submitted and presented; `job` is what optics_window__capture_arm returned.
 * A zeroed job, a missing surface, or a readback that no longer matches the
 * armed region is a no-op, never a partial file. */
void optics_window__capture_write(optics_gfx_surface *surface,
                                  const optics_window__capture_job *job);

#endif /* OPTICS_WINDOW_FRAME_CAPTURE_H */
