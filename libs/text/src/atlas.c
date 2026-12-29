/* atlas.c — packed R8 coverage atlas, shelf rect allocation, subpixel
 * rasterisation, and the public glyph fetch glue.
 *
 * Responsibility split (see glyph_cache.h):
 *
 *   glyph_cache.c — owns the open-addressing hash table + LRU policy.
 *                   Decides "which glyphs do we know?"
 *   atlas.c (here)— owns the R8 texture, shelf packer, FreeType
 *                   rasterisation, and the full-texture reclaim that
 *                   runs when the packer exhausts the atlas image.
 *                   Decides "where do this glyph's pixels live?"
 *
 * The fetch entry point `txt_glyph_get()` populates the atlas through
 * hash lookup → raster on miss → put into cache → allocate atlas
 * rect → blit + upload. Allocation failure triggers a full atlas reset
 * that repacks every still-live entry into a fresh texture; entries
 * that no longer fit are dropped via `glyph_cache_invalidate()` so the
 * cache's live count stays consistent with what's actually on the
 * texture. This is the fix for the long-running "candidates lag after
 * a while" regression: previously the dead-entry count was never
 * decremented, the table falsely reported saturation, and every
 * `glyph_cache_put()` returned NULL — forcing a FreeType raster on
 * every visible glyph on every frame.
 */

#include "text_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/*  Lifecycle                                                          */
/* ------------------------------------------------------------------ */

/* Create page `page` (its own R8 image) and make it current. Returns
 * false on allocation failure with no state changed. Page 0 carries the
 * initial_data upload; later pages start empty (their texels arrive via
 * the dirty-box path as glyphs are blitted). */
static bool atlas_page_create(optics_text_ctx *t, uint8_t page) {
    optics_gfx_image_desc d = {
        .type = OPTICS_GFX_TYPE_IMAGE_DESC,
        .width = ATLAS_W,
        .height = ATLAS_H,
        .format = OPTICS_GFX_FORMAT_R8_UNORM,
        .initial_data = (page == 0) ? t->atlas_pixels : nullptr,
        /* Monotonic shelf-packed atlas pages never overwrite already-published
         * glyph cells; atlas_clear retires old pages and allocates a fresh one
         * (ADR-0193). */
        .usage = OPTICS_GFX_IMAGE_USAGE_APPEND_ONLY,
    };
    optics_gfx_image *img = nullptr;
    if (optics_gfx_image_create(t->dev, &d, &img) != OPTICS_GFX_OK || !img) {
        txt_logf(t, OPTICS_GFX_LOG_ERROR, "atlas page %u create failed", (unsigned)page);
        return false;
    }
    t->atlas_pages[page] = img;
    if (page >= t->atlas_page_count)
        t->atlas_page_count = (uint8_t)(page + 1);
    t->atlas_page = page;
    t->atlas_page_cursor_x[page] = 0;
    t->atlas_page_cursor_y[page] = 0;
    t->atlas_page_row_height[page] = 0;
    t->atlas_page_dirty[page] = false;
    return true;
}

bool txt_atlas_init(optics_text_ctx *t) {
    t->atlas_pixels = txt_alloc(t, (size_t)ATLAS_W * ATLAS_H, "atlas");
    if (!t->atlas_pixels)
        return false;

    memset(t->atlas_pages, 0, sizeof(t->atlas_pages));
    t->atlas_page_count = 0;
    t->atlas_page = 0;
    if (t->dev && !atlas_page_create(t, 0)) {
        /* Measure-only degradation: no GPU pages; the host buffer still
         * serves the CPU canvas path. */
        t->atlas_page_count = 0;
    }
    return true;
}

void txt_clear_hinted_outlines(optics_text_ctx *t) {
    for (size_t i = 0; i < TXT_OUTLINE_SLOTS; ++i) {
        if (t->outlines[i].glyph) {
            FT_Done_Glyph(t->outlines[i].glyph);
            t->outlines[i].glyph = nullptr;
        }
    }
}

void txt_atlas_destroy(optics_text_ctx *t) {
    txt_clear_hinted_outlines(t);
    for (uint8_t p = 0; p < TXT_ATLAS_MAX_PAGES; p++) {
        if (t->atlas_pages[p]) {
            optics_gfx_image_release(t->atlas_pages[p]);
            t->atlas_pages[p] = nullptr;
        }
    }
    t->atlas_page_count = 0;
    t->atlas_page = 0;
    txt_free(t, t->atlas_pixels, "atlas");
    t->atlas_pixels = nullptr;
}

/* ------------------------------------------------------------------ */
/*  Shelf allocation                                                   */
/* ------------------------------------------------------------------ */

/* Reserve a w x h cell plus a 1px gutter on the right/bottom on the
 * current page. */
static bool atlas_alloc(optics_text_ctx *t, int w, int h, uint16_t *out_x, uint16_t *out_y) {
    if (w <= 0 || h <= 0) {
        *out_x = 0;
        *out_y = 0;
        return true;
    }

    uint32_t aw = (uint32_t)w + ATLAS_PAD;
    uint32_t ah = (uint32_t)h + ATLAS_PAD;
    if (aw > ATLAS_W || ah > ATLAS_H)
        return false;

    uint8_t page = t->atlas_page;
    uint32_t cx = t->atlas_page_cursor_x[page];
    uint32_t cy = t->atlas_page_cursor_y[page];
    uint32_t rh = t->atlas_page_row_height[page];

    if (cx + aw > ATLAS_W) {
        cx = 0;
        cy += rh;
        rh = 0;
    }

    if (cy + ah > ATLAS_H)
        return false;

    *out_x = (uint16_t)cx;
    *out_y = (uint16_t)cy;
    cx += aw;
    if (ah > rh)
        rh = ah;

    t->atlas_page_cursor_x[page] = cx;
    t->atlas_page_cursor_y[page] = cy;
    t->atlas_page_row_height[page] = rh;
    return true;
}

/* The current page is full. Open the next page when the cap allows;
 * otherwise report failure so the caller performs the legacy full
 * reclaim. Returns true when a fresh page became current. */
static bool atlas_advance_page(optics_text_ctx *t) {
    if (t->atlas_page_count >= TXT_ATLAS_MAX_PAGES)
        return false;
    /* GPU path only: the CPU canvas samples the single shared host
     * buffer, so extra pages have nothing to upload into. */
    if (!t->dev)
        return false;
    /* Flush the outgoing page before reusing the shared CPU staging buffer
     * `t->atlas_pixels`: the new page packs starting at (0, 0), so any
     * unflushed dirty rect on the previous page would otherwise be overwritten
     * with the new page's glyphs before upload. */
    txt_atlas_flush(t);
    return atlas_page_create(t, t->atlas_page_count);
}

static void atlas_upload_rect(optics_text_ctx *t, uint8_t page, uint32_t x, uint32_t y, uint32_t w,
                              uint32_t h) {
    optics_gfx_image *img = (page < TXT_ATLAS_MAX_PAGES) ? t->atlas_pages[page] : nullptr;
    if (!img || !t->dev)
        return;

    size_t row_bytes = (size_t)w;
    size_t upload_bytes = row_bytes * h;

    if (row_bytes == (size_t)ATLAS_W && x == 0) {
        if (optics_gfx_image_update_region(img,
                                           &(optics_gfx_image_update_region_opts){
                                               .x = x,
                                               .y = y,
                                               .width = w,
                                               .height = h,
                                               .data = t->atlas_pixels + (size_t)y * ATLAS_W + x,
                                               .bytes = upload_bytes,
                                           }) == OPTICS_GFX_OK) {
            t->atlas_uploads++;
        }
    } else {
        /* Tight-row staging. This sits on the hottest text path (every
         * atlas flush whose dirty box is narrower than the full texture),
         * so the scratch buffer is retained on the context and reused
         * across flushes rather than paying malloc/free per flush. */
        if (!t->atlas_upload_scratch || t->atlas_upload_scratch_cap < upload_bytes) {
            txt_free(t, t->atlas_upload_scratch, "atlas_scratch");
            t->atlas_upload_scratch = txt_alloc(t, upload_bytes, "atlas_scratch");
            if (!t->atlas_upload_scratch) {
                t->atlas_upload_scratch_cap = 0;
                return;
            }
            t->atlas_upload_scratch_cap = upload_bytes;
        }
        uint8_t *tmp = t->atlas_upload_scratch;
        for (uint32_t row = 0; row < h; row++) {
            memcpy(tmp + row * row_bytes, t->atlas_pixels + (size_t)(y + row) * ATLAS_W + x,
                   row_bytes);
        }
        if (optics_gfx_image_update_region(img, &(optics_gfx_image_update_region_opts){
                                                    .x = x,
                                                    .y = y,
                                                    .width = w,
                                                    .height = h,
                                                    .data = tmp,
                                                    .bytes = upload_bytes,
                                                }) == OPTICS_GFX_OK) {
            t->atlas_uploads++;
        }
    }
}

/* ------------------------------------------------------------------ */
/*  Rasterisation                                                      */
/* ------------------------------------------------------------------ */

static void blit_glyph(optics_text_ctx *t, glyph_entry *e, const FT_Bitmap *bitmap, unsigned bits) {
    const uint32_t gw = bitmap->width;
    const uint32_t gh = bitmap->rows;
    const bool pad_x = (uint32_t)e->atlas_x + gw < ATLAS_W;
    const bool pad_y = (uint32_t)e->atlas_y + gh < ATLAS_H;
    for (uint32_t row = 0; row < gh; row++) {
        uint8_t *dst = t->atlas_pixels + (size_t)(e->atlas_y + row) * ATLAS_W + e->atlas_x;
        const uint8_t *src = txt_bitmap_row(bitmap, row);
        if (bits == 8)
            memcpy(dst, src, gw);
        else
            for (unsigned x = 0; x < gw; x++)
                dst[x] = txt_bitmap_coverage(src, x, bits);
        if (pad_x)
            dst[gw] = 0; /* clear 1px right gutter so adjacent pages/reclaims never bleed */
    }
    if (pad_y) {
        uint8_t *bottom = t->atlas_pixels + (size_t)(e->atlas_y + gh) * ATLAS_W + e->atlas_x;
        memset(bottom, 0, gw + (pad_x ? 1u : 0u));
    }
}

/* ------------------------------------------------------------------ */
/*  Atlas clear (O(1) full reclaim)                                    */
/* ------------------------------------------------------------------ */

/* Clear the atlas when the shelf packer exhausts the texture.
 *
 * The previous implementation (atlas_reset) re-rasterised every live
 * cache entry via FreeType and re-packed them into a fresh texture.
 * With ~4000+ CJK glyphs at HiDPI scale that cost 40-55 ms per reset,
 * and because a full atlas leaves no room even after repacking, every
 * additional new glyph triggered another reset — 10 resets per frame,
 * ~470 ms total, watchdog kill.
 *
 * This O(1) clear simply resets the pack cursor and invalidates every
 * cache entry. The cost shifts from "re-rasterise N cached glyphs now"
 * to "re-rasterise ~40 visible glyphs on the next frame" — a 100×
 * reduction at typical cache sizes.
 *
 * Invalidation channel: texels are rearranged freely from here on, so
 * anything that baked old atlas UVs must keep sampling the OLD contents.
 * That is two audiences:
 *   - quads already emitted this frame (their draw batches sit in a
 *     command buffer, or in a canvas display-list segment, carrying the
 *     old image's bindless handle), and
 *   - the CPU-side dirty box, which still names regions of the old image.
 * The clear therefore (a) flushes any pending dirty box to the old image
 * so every quad emitted so far sees complete texels, (b) swaps the page image
 * for a fresh GPU image, and (c) releases the old one — optics_gfx_image_release
 * parks it on the device retire queue (and recorded segments hold their
 * own retain), so old UVs stay self-consistent with old contents until
 * every referencing batch has retired. New allocations are rasterised +
 * blitted + flushed to the NEW image before the quads referencing them
 * are drawn; optics_text_draw detects the mid-run swap and switches images
 * at a batch boundary. atlas_pixels is not zeroed; new allocations
 * overwrite the regions they use. The CPU backend has no GPU image at
 * all — its stale-segment hazard is covered by the host-atlas generation
 * check (optics_gfx_glyph_run_host_atlas_desc). */
static void atlas_clear(optics_text_ctx *t) {
    t->atlas_clears++;
    /* Flush every page's pending dirty box first so quads already emitted
     * against any page sample finished texels (see the invalidation
     * contract below — it now spans every page). */
    txt_atlas_flush(t);

    /* The clear must invalidate every page's texels wholesale: cache
     * entries carry (page, x, y) and any page's contents may be
     * rearranged by subsequent packing. Retire every page image, then
     * recreate only page 0. optics_gfx_image_release parks each old image on
     * the device retire queue (recorded segments hold their own retain),
     * so old UVs stay self-consistent with old contents until every
     * referencing batch has retired. */
    for (uint8_t p = 0; p < t->atlas_page_count && p < TXT_ATLAS_MAX_PAGES; p++) {
        optics_gfx_image *old = t->atlas_pages[p];
        t->atlas_pages[p] = nullptr;
        /* Page 0 included: its image is recreated below, so the old one is
         * just as retired as the auxiliary pages'. Guarding this release
         * with `p > 0` leaked the 16 MiB page-0 image on every clear —
         * the dedicated VkDeviceMemory was never parked on the retire
         * queue, so long sessions with recurring glyph churn grew RSS by
         * one allocation per clear. */
        if (old)
            optics_gfx_image_release(old);
    }
    if (t->atlas_pages[0] == nullptr && t->dev) {
        optics_gfx_image_desc d = {
            .type = OPTICS_GFX_TYPE_IMAGE_DESC,
            .width = ATLAS_W,
            .height = ATLAS_H,
            .format = OPTICS_GFX_FORMAT_R8_UNORM,
            .usage = OPTICS_GFX_IMAGE_USAGE_APPEND_ONLY,
        };
        if (optics_gfx_image_create(t->dev, &d, &t->atlas_pages[0]) != OPTICS_GFX_OK) {
            /* Allocation failure: keep no atlas image and accept the
             * degraded (blank glyph) hazard rather than reusing stale
             * texels under rearranged UVs. */
            t->atlas_pages[0] = nullptr;
            txt_logf(t, OPTICS_GFX_LOG_ERROR,
                     "atlas image recreate failed; glyphs will re-rasterise");
        }
    }
    t->atlas_page_count = t->atlas_pages[0] ? 1 : 0;
    t->atlas_page = 0;
    for (uint8_t p = 0; p < TXT_ATLAS_MAX_PAGES; p++) {
        t->atlas_page_cursor_x[p] = 0;
        t->atlas_page_cursor_y[p] = 0;
        t->atlas_page_row_height[p] = 0;
        t->atlas_page_dirty[p] = false;
    }
    glyph_cache_clear(t->cache);
}

/* ------------------------------------------------------------------ */
/*  Dirty-box batched upload                                           */
/*                                                                    */
/*  Replaces the per-glyph submit-and-wait that caused one GPU        */
/*  pipeline stall per cache miss (vkQueueSubmit2 + vkWaitForFences   */
/*  inside optics_gfx_vk_upload_to_image). Cache-miss blits now expand a    */
/*  bounding box; txt_atlas_flush uploads the box in a single         */
/*  optics_gfx_image_update_region before the quads are drawn.              */
/* ------------------------------------------------------------------ */

void txt_atlas_mark_dirty(optics_text_ctx *t, uint16_t x, uint16_t y, uint16_t w, uint16_t h) {
    if (w == 0 || h == 0)
        return;
    uint16_t x1 = x + w;
    uint16_t y1 = y + h;
    uint8_t page = t->atlas_page;
    if (!t->atlas_page_dirty[page]) {
        t->atlas_page_dirty_x0[page] = x;
        t->atlas_page_dirty_y0[page] = y;
        t->atlas_page_dirty_x1[page] = x1;
        t->atlas_page_dirty_y1[page] = y1;
        t->atlas_page_dirty[page] = true;
    } else {
        if (x < t->atlas_page_dirty_x0[page])
            t->atlas_page_dirty_x0[page] = x;
        if (y < t->atlas_page_dirty_y0[page])
            t->atlas_page_dirty_y0[page] = y;
        if (x1 > t->atlas_page_dirty_x1[page])
            t->atlas_page_dirty_x1[page] = x1;
        if (y1 > t->atlas_page_dirty_y1[page])
            t->atlas_page_dirty_y1[page] = y1;
    }
}

void txt_atlas_flush(optics_text_ctx *t) {
    for (uint8_t p = 0; p < t->atlas_page_count && p < TXT_ATLAS_MAX_PAGES; p++) {
        if (!t->atlas_page_dirty[p])
            continue;
        uint32_t w = (uint32_t)t->atlas_page_dirty_x1[p] - t->atlas_page_dirty_x0[p];
        uint32_t h = (uint32_t)t->atlas_page_dirty_y1[p] - t->atlas_page_dirty_y0[p];
        atlas_upload_rect(t, p, t->atlas_page_dirty_x0[p], t->atlas_page_dirty_y0[p], w, h);
        t->atlas_page_dirty[p] = false;
    }
}

bool optics_text_has_pending_uploads(const optics_text_ctx *t) {
    if (!t)
        return false;
    for (uint8_t p = 0; p < t->atlas_page_count && p < TXT_ATLAS_MAX_PAGES; p++) {
        if (t->atlas_page_dirty[p])
            return true;
    }
    return false;
}

optics_gfx_result optics_text_flush_atlas(optics_text_ctx *t,
                                          const optics_text_flush_atlas_opts *opts) {
    if (!t || !opts)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_frame *f = opts->frame;
    if (f) {
        uint32_t slot = optics_gfx_frame_index(f);
        if (slot < OPTICS_GFX_MAX_FRAMES_IN_FLIGHT) {
            t->current_atlas_epoch++;
            t->frame_atlas_epoch[slot] = t->current_atlas_epoch;
        }
    } else {
        t->current_atlas_epoch++;
    }
    txt_atlas_flush(t);
    return OPTICS_GFX_OK;
}

uint64_t optics_text_get_atlas_epoch(const optics_text_ctx *t, const optics_gfx_frame *f) {
    if (!t)
        return 0;
    if (f) {
        uint32_t slot = optics_gfx_frame_index(f);
        if (slot < OPTICS_GFX_MAX_FRAMES_IN_FLIGHT)
            return t->frame_atlas_epoch[slot];
    }
    return t->current_atlas_epoch;
}

void optics_text_begin_batch(optics_text_ctx *t) {
    if (!t)
        return;
    t->atlas_batch_depth++;
}

optics_gfx_result optics_text_end_batch(optics_text_ctx *t) {
    if (!t)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (t->atlas_batch_depth == 0)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    t->atlas_batch_depth--;
    if (t->atlas_batch_depth == 0)
        txt_atlas_flush(t);
    return OPTICS_GFX_OK;
}

/* ------------------------------------------------------------------ */
/*  Public: fetch (rasterising + caching on miss)                      */
/* ------------------------------------------------------------------ */

/* Derive tight columns from the actual raster. Outlines and bitmap boxes can
 * include empty columns, especially at fractional phases. Once a column has
 * coverage, later rows only need to check for ink outside the known range. */
static void bitmap_ink(glyph_entry *e, const FT_Bitmap *bitmap, unsigned bits) {
    unsigned first = bitmap->width, end = 0;
    for (unsigned y = 0; y < bitmap->rows && (first || end < bitmap->width); y++) {
        const uint8_t *row = txt_bitmap_row(bitmap, y);
        unsigned x = 0;
        while (x < first && !txt_bitmap_coverage(row, x, bits))
            x++;
        first = x;
        x = bitmap->width;
        while (x > end && !txt_bitmap_coverage(row, x - 1, bits))
            x--;
        end = x;
    }
    e->ink_first = first < end ? (uint16_t)first : 0;
    e->ink_end = (uint16_t)end;
}

/* A probe uses the same FreeType raster as a cache miss, but retains only
 * the ink columns and bearing on the caller's stack. */
static glyph_entry *capture_bitmap(optics_text_ctx *t, int face_id, uint32_t gid, uint32_t rpx,
                                   uint8_t phase, const FT_Bitmap *bitmap, int left, int top,
                                   glyph_entry *probe) {
    const unsigned bits = txt_bitmap_bits(bitmap);
    if (!bits)
        return nullptr; /* invalid or oversized strike; never poison the cache */
    const int gw = (int)bitmap->width;
    const int gh = (int)bitmap->rows;
    if (probe) {
        probe->left = left;
        bitmap_ink(probe, bitmap, bits);
        return probe;
    }

    glyph_entry *e = glyph_cache_put(t->cache, face_id, gid, rpx, phase);
    if (!e)
        return nullptr;
    e->w = gw;
    e->h = gh;
    e->left = left;
    e->top = top;
    e->atlas_page = t->atlas_page;

    if (gw == 0 || gh == 0) {
        e->atlas_x = 0;
        e->atlas_y = 0;
        return e;
    }

    uint16_t ax, ay;
    if (!atlas_alloc(t, gw, gh, &ax, &ay)) {
        /* Current page full. Prefer opening a fresh page (keeps every
         * cached glyph alive) over the wholesale clear; fall back to the
         * clear only at the page cap. */
        if (atlas_advance_page(t) && atlas_alloc(t, gw, gh, &ax, &ay)) {
            e->atlas_page = t->atlas_page;
        } else {
            /* Page cap reached (or new-page allocation failed): legacy
             * O(1) full reclaim. The clear invalidated the entry we just
             * put, so re-add it. */
            atlas_clear(t);
            e = glyph_cache_put(t->cache, face_id, gid, rpx, phase);
            if (!e)
                return nullptr;
            e->w = gw;
            e->h = gh;
            e->left = left;
            e->top = top;
            e->atlas_page = t->atlas_page;
            if (!atlas_alloc(t, gw, gh, &ax, &ay)) {
                glyph_cache_invalidate(t->cache, e);
                return nullptr; /* glyph larger than the entire atlas */
            }
        }
    }

    e->atlas_x = ax;
    e->atlas_y = ay;
    bitmap_ink(e, bitmap, bits);
    blit_glyph(t, e, bitmap, bits);
    uint16_t dirty_w =
        (uint16_t)((uint32_t)ax + (uint32_t)gw + ATLAS_PAD <= ATLAS_W ? (uint32_t)gw + ATLAS_PAD
                                                                      : (uint32_t)gw);
    uint16_t dirty_h =
        (uint16_t)((uint32_t)ay + (uint32_t)gh + ATLAS_PAD <= ATLAS_H ? (uint32_t)gh + ATLAS_PAD
                                                                      : (uint32_t)gh);
    txt_atlas_mark_dirty(t, ax, ay, dirty_w, dirty_h);
    return e;
}

static glyph_entry *rasterize_glyph(optics_text_ctx *t, int face_id, uint32_t gid, uint32_t rpx,
                                    uint8_t phase, bool subpixel, glyph_entry *probe) {
    int slot_idx = face_id >> 8;
    int face_idx = face_id & 0xFF;
    if (slot_idx < 0 || slot_idx >= OPTICS_GFX_TEXT_NUM_FAMILIES * TXT_STYLE_SLOTS)
        return nullptr;
    txt_face_slot *slot = &t->slots[slot_idx];
    if (face_idx < 0 || face_idx >= slot->count)
        return nullptr;
    txt_face *f = &slot->faces[face_idx];
    if (!f->valid)
        return nullptr;

    /* Hinting is independent of the horizontal origin. Keep the hinted
     * outline before translating the slot, so a new phase can rasterise its
     * own coverage without running the font program again. */
    txt_hinted_outline *entry = &t->outlines[glyph_hash(face_id, gid, rpx, 0) % TXT_OUTLINE_SLOTS];
    FT_Vector origin = {.x = (FT_Pos)phase * 64 / TXT_SUBPIXEL_PHASES};
    if (subpixel && entry->glyph && entry->face_id == face_id && entry->gid == gid &&
        entry->rpx == rpx) {
        FT_Glyph image = entry->glyph;
        if (FT_Glyph_To_Bitmap(&image, FT_RENDER_MODE_NORMAL, &origin, false) == 0) {
            FT_BitmapGlyph coverage = (FT_BitmapGlyph)image;
            glyph_entry *result = capture_bitmap(t, face_id, gid, rpx, phase, &coverage->bitmap,
                                                 coverage->left, coverage->top, probe);
            FT_Done_Glyph(image);
            return result;
        }
    }

    /* A layout cache hit can leave the face at another size. Probing ink
     * must not promote or evict one of its retained HarfBuzz/FreeType sizes. */
    glyph_entry *result = nullptr;
    FT_Size previous = f->face->size;
    FT_Size temporary = nullptr;
    if (probe && f->face_px != rpx) {
        if (FT_New_Size(f->face, &temporary) != 0)
            return nullptr;
        if (FT_Activate_Size(temporary) != 0 || FT_Set_Pixel_Sizes(f->face, 0, rpx) != 0)
            goto done;
    } else if (f->face_px != rpx && !txt_face_set_px(f, rpx)) {
        return nullptr;
    }
    if (FT_Load_Glyph(f->face, gid, FT_LOAD_DEFAULT) != 0)
        goto done;
    FT_GlyphSlot g = f->face->glyph;
    if (g->format == FT_GLYPH_FORMAT_OUTLINE) {
        if (!probe && subpixel && g->outline.n_points > 0 &&
            g->outline.n_points <= TXT_OUTLINE_MAX_POINTS) {
            FT_Glyph outline = nullptr;
            if (FT_Get_Glyph(g, &outline) == 0) {
                if (entry->glyph)
                    FT_Done_Glyph(entry->glyph);
                *entry = (txt_hinted_outline){
                    .glyph = outline, .face_id = face_id, .gid = gid, .rpx = rpx};
            }
        }
        if (phase)
            FT_Outline_Translate(&g->outline, origin.x, 0);
    }
    if (FT_Render_Glyph(g, FT_RENDER_MODE_NORMAL) != 0)
        goto done;
    result = capture_bitmap(t, face_id, gid, rpx, phase, &g->bitmap, g->bitmap_left, g->bitmap_top,
                            probe);
done:
    if (temporary) {
        (void)FT_Activate_Size(previous);
        FT_Done_Size(temporary);
    }
    return result;
}

glyph_entry *txt_glyph_get(optics_text_ctx *t, int face_id, uint32_t gid, uint32_t rpx,
                           uint8_t phase, bool subpixel) {
    glyph_entry *hit = glyph_cache_lookup(t->cache, face_id, gid, rpx, phase);
    return hit ? hit : rasterize_glyph(t, face_id, gid, rpx, phase, subpixel, nullptr);
}

bool txt_glyph_ink(optics_text_ctx *t, int face_id, uint32_t gid, uint32_t rpx, uint8_t phase,
                   bool subpixel, int *left, int *right) {
    const glyph_entry *e = glyph_cache_peek(t->cache, face_id, gid, rpx, phase);
    glyph_entry probe = {};
    if (!e)
        e = rasterize_glyph(t, face_id, gid, rpx, phase, subpixel, &probe);
    if (!e || e->ink_first == e->ink_end)
        return false;
    *left = e->left + e->ink_first;
    *right = e->left + e->ink_end;
    return true;
}
