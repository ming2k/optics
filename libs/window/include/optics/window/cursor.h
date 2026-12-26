/* Pointer appearance for the active window. All calls are confined to the
 * thread driving optics_window_run. No active native run means no change. */
#ifndef OPTICS_WINDOW_CURSOR_H
#define OPTICS_WINDOW_CURSOR_H

#include <stddef.h>
#include <stdint.h>

/* OPTICS_WINDOW_API lives in <optics/window/loop.h>. Every declaring window header includes
 * it so each header is self-contained: including any single one, alone,
 * must compile (a header that only works when another header happened to
 * be included first is a latent consumer break). */
#include <optics/window/loop.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ================================================================== */
/*  Cursor enum                                                       */
/* ================================================================== */

/* DEFAULT follows the last UI hint, falling back to the arrow. HIDDEN
 * affects only pointer appearance. Hit testing and motion continue. */
typedef enum : uint32_t {
    OPTICS_WINDOW_CURSOR_DEFAULT = 0, /* arrow                                    */
    OPTICS_WINDOW_CURSOR_TEXT,        /* I-beam — over text the user can edit    */
    OPTICS_WINDOW_CURSOR_POINTER,     /* pointing hand — over clickable elements */
    OPTICS_WINDOW_CURSOR_BUSY,        /* hourglass / spinner — app is working     */
    OPTICS_WINDOW_CURSOR_CROSSHAIR,   /* precise selection (e.g. image crop)     */
    OPTICS_WINDOW_CURSOR_NOT_ALLOWED, /* forbidden action                         */
    OPTICS_WINDOW_CURSOR_RESIZE_EW,   /* horizontal resize                        */
    OPTICS_WINDOW_CURSOR_RESIZE_NS,   /* vertical resize                          */
    OPTICS_WINDOW_CURSOR_GRAB,        /* open hand — grabbable / draggable surface */
    OPTICS_WINDOW_CURSOR_GRABBING,    /* closed hand — actively dragging          */
    OPTICS_WINDOW_CURSOR_RESIZE_NWSE,
    OPTICS_WINDOW_CURSOR_RESIZE_NESW,
    OPTICS_WINDOW_CURSOR_MOVE,
    OPTICS_WINDOW_CURSOR_COPY,
    OPTICS_WINDOW_CURSOR_ZOOM_IN,
    OPTICS_WINDOW_CURSOR_ZOOM_OUT,
    OPTICS_WINDOW_CURSOR_HIDDEN,
} optics_window_cursor;

/* Pin a semantic cursor or pass DEFAULT to follow the hovered widget.
 * Call on the thread that drives optics_window_run. */
OPTICS_WINDOW_API void optics_window_set_cursor(optics_window_cursor cursor);

#define OPTICS_WINDOW_CURSOR_MAX_SCALE 4

/* Dimensions and hotspot are in logical pixels. Supply 1 to 4 consecutive
 * variants starting at 1x. Element i contains width*(i+1) by height*(i+1)
 * tightly packed pixels, premultiplied ARGB8888 in little-endian byte order
 * (B, G, R, A). Set byte_counts[i] to the exact length of variants[i]. */
typedef struct optics_window_cursor_image_opts {
    uint32_t width, height;
    uint32_t hotspot_x, hotspot_y;
    uint32_t count;
    const uint8_t *variants[OPTICS_WINDOW_CURSOR_MAX_SCALE];
    size_t byte_counts[OPTICS_WINDOW_CURSOR_MAX_SCALE];
} optics_window_cursor_image_opts;

/* Replace the image for one shape (including DEFAULT, excluding HIDDEN)
 * without pinning it. Pass nullptr to restore the platform image. The
 * window copies all bytes before return. Invalid input, resource failure
 * or no active native run returns false and preserves the previous image. */
[[nodiscard]] OPTICS_WINDOW_API bool
optics_window_set_cursor_image(optics_window_cursor cursor,
                               const optics_window_cursor_image_opts *opts);

/* Tool IDs expire on release or run teardown. Zero is invalid. */
typedef uint64_t optics_window_cursor_id;

/* Copy an independent tool image in the format above. Returns zero on failure. */
[[nodiscard]] OPTICS_WINDOW_API optics_window_cursor_id
optics_window_cursor_create(const optics_window_cursor_image_opts *opts);

/* Pin a tool until another selection or set_cursor call. Returns false for
 * an unknown ID and leaves the current selection unchanged. */
[[nodiscard]] OPTICS_WINDOW_API bool optics_window_set_custom_cursor(optics_window_cursor_id id);

/* Free a tool and resume UI hints immediately if it was selected.
 * Expired IDs are harmless. */
OPTICS_WINDOW_API void optics_window_cursor_release(optics_window_cursor_id id);

#ifdef __cplusplus
}
#endif

#endif /* OPTICS_WINDOW_CURSOR_H */
