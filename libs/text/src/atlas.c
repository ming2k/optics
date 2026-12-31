/* Shelf-packed glyph coverage. The glyph cache owns lookups and eviction.
 * The atlas owns the current staging pixels and all published GPU pages. */
#include "text_internal.h"

#include <string.h>

static void release_pages(optics_text_ctx *t) {
    for (uint8_t p = 0; p < t->atlas_page_count; ++p) {
        optics_gfx_image_release(t->atlas_pages[p]);
        t->atlas_pages[p] = nullptr;
    }
    t->atlas_page_count = 0;
    t->atlas_page = 0;
}

/* Submit the outgoing page before reusing staging at (0,0) (ADR-0179).
 * At the page limit, allocate the replacement before retiring anything.
 * Recorded runs keep their own references to the old images (ADR-0193). */
optics_gfx_result txt_atlas_advance_page(optics_text_ctx *t) {
    optics_gfx_result result = txt_atlas_flush(t);
    if (result != OPTICS_GFX_OK)
        return result;

    optics_gfx_image *fresh = nullptr;
    if (t->dev) {
        const optics_gfx_image_desc desc = {
            .type = OPTICS_GFX_TYPE_IMAGE_DESC,
            .width = ATLAS_W,
            .height = ATLAS_H,
            .format = OPTICS_GFX_FORMAT_R8_UNORM,
            .usage = OPTICS_GFX_IMAGE_USAGE_APPEND_ONLY,
        };
        result = optics_gfx_image_create(t->dev, &desc, &fresh);
        if (result != OPTICS_GFX_OK)
            return result;
    }

    if (!t->dev || t->atlas_page_count == TXT_ATLAS_MAX_PAGES) {
        release_pages(t);
        glyph_cache_clear(t->cache);
        t->atlas_clears++;
    }
    if (fresh) {
        t->atlas_page = t->atlas_page_count++;
        t->atlas_pages[t->atlas_page] = fresh;
    }
    t->atlas_cursor_x = 0;
    t->atlas_cursor_y = 0;
    t->atlas_row_height = 0;
    return OPTICS_GFX_OK;
}

bool txt_atlas_init(optics_text_ctx *t) {
    t->atlas_pixels = txt_alloc(t, (size_t)ATLAS_W * ATLAS_H, "atlas");
    if (!t->atlas_pixels)
        return false;
    if (t->dev && txt_atlas_advance_page(t) != OPTICS_GFX_OK)
        txt_logf(t, OPTICS_GFX_LOG_WARN, "atlas allocation failed; will retry on draw");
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
    release_pages(t);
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

    uint32_t cx = t->atlas_cursor_x;
    uint32_t cy = t->atlas_cursor_y;
    uint32_t rh = t->atlas_row_height;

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

    t->atlas_cursor_x = cx;
    t->atlas_cursor_y = cy;
    t->atlas_row_height = rh;
    return true;
}

/* The public image upload accepts strided rows. Keep dirty pixels pending
 * for retry until the backend has accepted the upload. */
optics_gfx_result txt_atlas_flush(optics_text_ctx *t) {
    if (!t->atlas_dirty)
        return OPTICS_GFX_OK;
    const uint32_t x = t->atlas_dirty_x0, y = t->atlas_dirty_y0;
    const uint32_t w = t->atlas_dirty_x1 - x, h = t->atlas_dirty_y1 - y;
    const optics_gfx_image_update_region_opts opts = {
        .x = x,
        .y = y,
        .width = w,
        .height = h,
        .data = t->atlas_pixels + (size_t)y * ATLAS_W + x,
        .row_bytes = ATLAS_W,
        .bytes = (size_t)(h - 1) * ATLAS_W + w,
    };
    optics_gfx_result result = optics_gfx_image_update_region(t->atlas_pages[t->atlas_page], &opts);
    if (result == OPTICS_GFX_OK) {
        t->atlas_uploads++;
        t->atlas_dirty = false;
    }
    return result;
}

static void blit_glyph(optics_text_ctx *t, glyph_entry *e, const FT_Bitmap *bitmap, unsigned bits) {
    const uint32_t gw = bitmap->width;
    const uint32_t gh = bitmap->rows;
    for (uint32_t row = 0; row < gh; row++) {
        uint8_t *dst = t->atlas_pixels + (size_t)(e->atlas_y + row) * ATLAS_W + e->atlas_x;
        const uint8_t *src = txt_bitmap_row(bitmap, row);
        if (bits == 8)
            memcpy(dst, src, gw);
        else
            for (unsigned x = 0; x < gw; x++)
                dst[x] = txt_bitmap_coverage(src, x, bits);
        memset(dst + gw, 0, ATLAS_PAD);
    }
    uint8_t *bottom = t->atlas_pixels + (size_t)(e->atlas_y + gh) * ATLAS_W + e->atlas_x;
    memset(bottom, 0, gw + ATLAS_PAD);

    if (!t->dev)
        return;
    const uint16_t x1 = (uint16_t)(e->atlas_x + gw + ATLAS_PAD);
    const uint16_t y1 = (uint16_t)(e->atlas_y + gh + ATLAS_PAD);
    if (!t->atlas_dirty || e->atlas_x < t->atlas_dirty_x0)
        t->atlas_dirty_x0 = e->atlas_x;
    if (!t->atlas_dirty || e->atlas_y < t->atlas_dirty_y0)
        t->atlas_dirty_y0 = e->atlas_y;
    if (!t->atlas_dirty || x1 > t->atlas_dirty_x1)
        t->atlas_dirty_x1 = x1;
    if (!t->atlas_dirty || y1 > t->atlas_dirty_y1)
        t->atlas_dirty_y1 = y1;
    t->atlas_dirty = true;
}

bool optics_text_has_pending_uploads(const optics_text_ctx *t) {
    return t && t->atlas_dirty;
}

optics_gfx_result optics_text_flush_atlas(optics_text_ctx *t,
                                          const optics_text_flush_atlas_opts *opts) {
    if (!t || !opts)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_result result = txt_atlas_flush(t);
    if (result != OPTICS_GFX_OK)
        return result;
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
        return txt_atlas_flush(t);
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
                                   glyph_entry *probe, bool *page_full) {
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

    uint16_t ax, ay;
    if (!atlas_alloc(t, gw, gh, &ax, &ay)) {
        /* A glyph that cannot fit even an empty page must not evict it. */
        *page_full = gw + ATLAS_PAD <= ATLAS_W && gh + ATLAS_PAD <= ATLAS_H;
        return nullptr;
    }
    glyph_entry *e = glyph_cache_put(t->cache, face_id, gid, rpx, phase);
    if (!e)
        return nullptr;
    e->w = gw;
    e->h = gh;
    e->left = left;
    e->top = top;
    e->atlas_page = t->atlas_page;

    e->atlas_x = ax;
    e->atlas_y = ay;
    if (gw && gh) {
        bitmap_ink(e, bitmap, bits);
        blit_glyph(t, e, bitmap, bits);
    }
    return e;
}

static glyph_entry *rasterize_glyph(optics_text_ctx *t, int face_id, uint32_t gid, uint32_t rpx,
                                    uint8_t phase, bool subpixel, glyph_entry *probe,
                                    bool *page_full) {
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
                                                 coverage->left, coverage->top, probe, page_full);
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
                            probe, page_full);
done:
    if (temporary) {
        (void)FT_Activate_Size(previous);
        FT_Done_Size(temporary);
    }
    return result;
}

glyph_entry *txt_glyph_rasterize(optics_text_ctx *t, int face_id, uint32_t gid, uint32_t rpx,
                                 uint8_t phase, bool subpixel, bool *page_full) {
    *page_full = false;
    return rasterize_glyph(t, face_id, gid, rpx, phase, subpixel, nullptr, page_full);
}

bool txt_glyph_ink(optics_text_ctx *t, int face_id, uint32_t gid, uint32_t rpx, uint8_t phase,
                   bool subpixel, int *left, int *right) {
    const glyph_entry *e = glyph_cache_peek(t->cache, face_id, gid, rpx, phase);
    glyph_entry probe = {};
    if (!e)
        e = rasterize_glyph(t, face_id, gid, rpx, phase, subpixel, &probe, nullptr);
    if (!e || e->ink_first == e->ink_end)
        return false;
    *left = e->left + e->ink_first;
    *right = e->left + e->ink_end;
    return true;
}
