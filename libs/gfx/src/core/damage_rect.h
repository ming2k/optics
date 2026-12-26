#ifndef OPTICS_GFX_CORE_DAMAGE_RECT_H
#define OPTICS_GFX_CORE_DAMAGE_RECT_H

#include <optics/gfx/core.h>

/* Bounded damage-rect contract shared by every layer of the damage pipeline.
 * One frame can name at most this many disjoint device-pixel rectangles; a frame
 * that needs more degrades to one rectangle covering the whole extent, never to a
 * truncated list (ADR-0149 decision 3). Sized to the producer (ui reports at
 * most OPTICS_UI_DAMAGE_RECTS_CAPACITY = 64 regions). */
#define OPTICS_GFX_FRAME_DAMAGE_CAPACITY OPTICS_GFX_DAMAGE_CAPACITY

/* Integer rectangle in physical pixels. Backend-neutral (the Vulkan backend
 * converts it to VkRect2D or VkImageCopy offsets/extents). */
typedef struct optics_gfx_recti {
    int32_t x, y;
    uint32_t w, h;
} optics_gfx_recti;

/* Insert integer rectangle `r` into `out[0..*count)` by subtracting every
 * existing rectangle so the output set is strictly pairwise-disjoint. Returns
 * false if the disjoint decomposition cannot fit in `capacity`. */
static inline bool optics_gfx_append_disjoint_recti(optics_gfx_recti *out, uint32_t *count,
                                                    uint32_t capacity, optics_gfx_recti r) {
    if (!out || capacity == 0 || r.w == 0 || r.h == 0)
        return false;

    enum : uint32_t { WORKLIST_CAP = OPTICS_GFX_FRAME_DAMAGE_CAPACITY * 4u };
    optics_gfx_recti pending[WORKLIST_CAP];
    optics_gfx_recti next[WORKLIST_CAP];
    pending[0] = r;
    uint32_t pending_count = 1;

    const uint32_t existing_count = *count;
    for (uint32_t i = 0; i < existing_count && pending_count > 0; i++) {
        const optics_gfx_recti e = out[i];
        const int32_t ex0 = e.x;
        const int32_t ey0 = e.y;
        const int32_t ex1 = e.x + (int32_t)e.w;
        const int32_t ey1 = e.y + (int32_t)e.h;

        uint32_t next_count = 0;
        for (uint32_t p = 0; p < pending_count; p++) {
            const optics_gfx_recti c = pending[p];
            const int32_t cx0 = c.x;
            const int32_t cy0 = c.y;
            const int32_t cx1 = c.x + (int32_t)c.w;
            const int32_t cy1 = c.y + (int32_t)c.h;

            const int32_t ix0 = cx0 > ex0 ? cx0 : ex0;
            const int32_t iy0 = cy0 > ey0 ? cy0 : ey0;
            const int32_t ix1 = cx1 < ex1 ? cx1 : ex1;
            const int32_t iy1 = cy1 < ey1 ? cy1 : ey1;

            if (!(ix0 < ix1 && iy0 < iy1)) {
                if (next_count >= WORKLIST_CAP)
                    return false;
                next[next_count++] = c;
                continue;
            }
            if (cy0 < iy0) {
                if (next_count >= WORKLIST_CAP)
                    return false;
                next[next_count++] =
                    (optics_gfx_recti){cx0, cy0, (uint32_t)(cx1 - cx0), (uint32_t)(iy0 - cy0)};
            }
            if (iy1 < cy1) {
                if (next_count >= WORKLIST_CAP)
                    return false;
                next[next_count++] =
                    (optics_gfx_recti){cx0, iy1, (uint32_t)(cx1 - cx0), (uint32_t)(cy1 - iy1)};
            }
            if (cx0 < ix0) {
                if (next_count >= WORKLIST_CAP)
                    return false;
                next[next_count++] =
                    (optics_gfx_recti){cx0, iy0, (uint32_t)(ix0 - cx0), (uint32_t)(iy1 - iy0)};
            }
            if (ix1 < cx1) {
                if (next_count >= WORKLIST_CAP)
                    return false;
                next[next_count++] =
                    (optics_gfx_recti){ix1, iy0, (uint32_t)(cx1 - ix1), (uint32_t)(iy1 - iy0)};
            }
        }
        for (uint32_t p = 0; p < next_count; p++)
            pending[p] = next[p];
        pending_count = next_count;
    }

    if (pending_count == 0)
        return true;
    if (*count + pending_count > capacity)
        return false;
    for (uint32_t p = 0; p < pending_count; p++)
        out[(*count)++] = pending[p];
    return true;
}

#endif /* OPTICS_GFX_CORE_DAMAGE_RECT_H */
