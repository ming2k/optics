/* Cursor density and storage validation. All wl_shm sizes, strides and offsets
 * must fit a signed 32-bit protocol argument, even on a 64-bit client. */
#ifndef OPTICS_WINDOW_CURSOR_IMAGE_H
#define OPTICS_WINDOW_CURSOR_IMAGE_H

#include <optics/window/cursor.h>

[[nodiscard]] static inline int32_t
optics_window_cursor_image_bytes(const optics_window_cursor_image_opts *opts) {
    if (!opts || !opts->count || opts->count > OPTICS_WINDOW_CURSOR_MAX_SCALE ||
        opts->hotspot_x >= opts->width || opts->hotspot_y >= opts->height)
        return 0;
    const uint64_t pixels = (uint64_t)opts->width * opts->height;
    if (pixels > INT32_MAX / 4)
        return 0;
    uint64_t total = 0;
    for (uint32_t i = 0; i < opts->count; i++) {
        const uint64_t bytes = pixels * 4 * (i + 1) * (i + 1);
        if (!opts->variants[i] || opts->byte_counts[i] != bytes)
            return 0;
        total += bytes;
    }
    return total <= INT32_MAX ? (int32_t)total : 0;
}

/* At fractional scale let the compositor downsample the next larger image. */
[[nodiscard]] static inline uint32_t optics_window_cursor_density(uint32_t count, float scale) {
    uint32_t density = 1;
    while (density < count && (float)density < scale)
        density++;
    return density;
}

#endif
