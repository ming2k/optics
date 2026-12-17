/* layout.c — the single text-layout path: itemise -> shape -> position into a
 * placed-glyph list, consumed by measure, draw and caret mapping so all three
 * agree on geometry.
 *
 * Phase 1 keeps the legacy grid (shape at round(size_px), rasterise at
 * round(size_px*scale)) and integer-snaps each glyph at draw time; subpixel
 * positioning replaces the snapping in a later phase. */

#include "text_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/*  Shaping                                                            */
/* ------------------------------------------------------------------ */

static void shape_run(optics_text_ctx *t, const text_run *run) {
    hb_buffer_reset(t->hb_buf);
    hb_buffer_add_utf8(t->hb_buf, run->text, (int)run->len, 0, (int)run->len);
    /* Direction and script come from BiDi/itemisation, not a guess, so mixed
     * and RTL text shapes and orders correctly. */
    hb_buffer_set_direction(t->hb_buf, run->rtl ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
    if (run->script != HB_SCRIPT_INVALID && run->script != HB_SCRIPT_UNKNOWN)
        hb_buffer_set_script(t->hb_buf, run->script);
    hb_buffer_set_language(
        t->hb_buf, t->language != HB_LANGUAGE_INVALID ? t->language : hb_language_get_default());
    txt_face *f = &t->slots[run->slot_idx].faces[run->face_idx];
    hb_shape(f->hb_font, t->hb_buf, nullptr, 0);
}

/* ------------------------------------------------------------------ */
/*  Inter-script auto-space                                            */
/* ------------------------------------------------------------------ */

/* Whitespace a user might type between a CJK and a Latin run. When one
 * already sits at a script boundary the auto-space is suppressed — the
 * typed space already provides the visual breath, and we must not double
 * it. Covers ASCII whitespace, NBSP, and the ideographic space (U+3000)
 * a CJK IME commonly emits. */
static inline bool txt_boundary_is_separator(uint32_t cp) {
    return cp == 0x20 || (cp >= 0x09 && cp <= 0x0d) /* \t \n \v \f \r */
           || cp == 0xa0                            /* NO-BREAK SPACE */
           || cp == 0x3000;                         /* IDEOGRAPHIC SPACE */
}

/* A thin (~1/4 em) gap inserted at a boundary between a CJK and a non-CJK
 * run so "你好hello" renders with a visible breath instead of glued glyphs.
 * Standard CJK typography — CSS `text-autospace`, ctex/xeCJK — treats this
 * as the default.
 *
 * Because the gap is added to the layout pen (no glyph, no source cluster),
 * measure / draw / caret / selection all see it consistently: the empty
 * quarter-em simply falls between the runs' glyphs.
 *
 * Returns the gap in EM units (caller scales by size_px), or 0 when:
 *   - the two runs are not on opposite sides of the CJK line, or
 *   - a separator space already sits at the boundary (no doubling). */
#define TXT_INTERSCRIPT_GAP_EM 0.25f
static float txt_run_autospace_em(const text_run *prev, const text_run *cur) {
    if (!prev || !cur || prev->len == 0 || cur->len == 0)
        return 0.0f;
    if (txt_script_is_cjk(prev->script) == txt_script_is_cjk(cur->script))
        return 0.0f;

    /* Last codepoint of the previous run: back up to its lead byte. */
    uint32_t cp = 0;
    size_t off = prev->len;
    while (off > 0) {
        --off;
        if (((unsigned char)prev->text[off] & 0xc0) != 0x80)
            break;
    }
    txt_utf8_decode(prev->text + off, prev->len - off, &cp);
    if (txt_boundary_is_separator(cp))
        return 0.0f;

    /* First codepoint of the current run. */
    txt_utf8_decode(cur->text, cur->len, &cp);
    if (txt_boundary_is_separator(cp))
        return 0.0f;

    return TXT_INTERSCRIPT_GAP_EM;
}

/* CJK full-width bracket compression (≈ JLREQ "prefixed/postfixed" glyph
 * classes). An opening bracket carries its ink in the *trailing* half of
 * its em-box (the leading half is empty); a closing bracket the reverse.
 * The trimmable empty half therefore sits on the *outer* side of a
 * bracket pair — ahead of an opening bracket, behind a closing one.
 * Compression trims that empty ½-em half when a neighbour is present, so
 * brackets attach to their content instead of leaving a half-em gap — the
 * most visible piece of "pro" CJK typography.
 *
 * (Stop punctuation 。，、… is intentionally not compressed here: its ink
 * is corner-placed in a font-dependent way, so trimming a fixed half
 * requires a per-glyph policy that belongs in a later pass, not the
 * shape-time advance trim these helpers drive.) */
static inline bool txt_is_opening_bracket(uint32_t cp) {
    return cp == 0x3008 || cp == 0x300A || cp == 0x300C || cp == 0x300E || cp == 0x3010 ||
           cp == 0x3014 || cp == 0x3016 || cp == 0x301A || cp == 0x301D || cp == 0xFF08 ||
           cp == 0xFF3B || cp == 0xFF5B || cp == 0xFF5F;
}

static inline bool txt_is_closing_bracket(uint32_t cp) {
    return cp == 0x3009 || cp == 0x300B || cp == 0x300D || cp == 0x300F || cp == 0x3011 ||
           cp == 0x3015 || cp == 0x3017 || cp == 0x301B || cp == 0x301E || cp == 0xFF09 ||
           cp == 0xFF3D || cp == 0xFF5D || cp == 0xFF60;
}

/* ------------------------------------------------------------------ */
/*  Placed-glyph buffer                                                */
/* ------------------------------------------------------------------ */

static bool layout_reserve(optics_text_ctx *t, int need) {
    if (need <= t->layout_cap)
        return true;
    int cap = t->layout_cap ? t->layout_cap * 2 : 64;
    if (cap < need)
        cap = need;
    txt_placed_glyph *p = txt_realloc(t, t->layout_buf, (size_t)t->layout_cap * sizeof *p,
                                      (size_t)cap * sizeof *p, "layout");
    if (!p)
        return false;
    t->layout_buf = p;
    t->layout_cap = cap;
    return true;
}

/* ------------------------------------------------------------------ */
/*  Layout cache (open-addressing hash table)                          */
/* ------------------------------------------------------------------ */

/* Initial and hard-ceiling table capacities (powers of two). With the
 * 0.5 load-factor trigger the table holds up to 512 strings before the
 * first grow and 2048 at the ceiling — a settings page or table easily
 * exceeds the old fixed 32-slot LRU, whose hit rate collapsed to 0 and
 * forced a full re-shape of every visible string on every frame. */
#define TXT_LAYOUT_CACHE_INIT 1024
#define TXT_LAYOUT_CACHE_MAX 4096

/* Load factor at which an insert grows the table (below MAX) or evicts
 * (at MAX). Counts live + tombstone slots, as in glyph_cache: tombstones
 * inflate probe chains just like live entries. */
#define TXT_LAYOUT_LOAD_SHIFT 1 /* (live+tomb) * 2 >= cap */

/* Idle age (in layout builds) beyond which an entry is dropped by a
 * capacity-triggered sweep. A frame issues roughly two builds per visible
 * string (measure + draw), so this is a generous "not seen in the last
 * few frames" window that still lets a retired page's strings age out
 * instead of pinning the table until an LRU churn evicts them one by
 * one. Sweeping in a pass avoids the re-shape spike of a full clear. */
#define TXT_LAYOUT_SWEEP_AGE 16384

/* FNV-1a over the string bytes, then the scalar key fields folded in by
 * bit pattern (floats are compared by exact equality in the key, so
 * their bits are what must be hashed). */
static uint32_t layout_hash(const char *utf8, size_t len, float size_px, float weight, bool italic,
                            optics_text_family family, float scale, uint32_t lang_gen) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= (unsigned char)utf8[i];
        h *= 16777619u;
    }
    uint32_t bits[5];
    bits[0] = (uint32_t)len;
    memcpy(&bits[1], &size_px, sizeof bits[1]);
    memcpy(&bits[2], &weight, sizeof bits[2]);
    memcpy(&bits[3], &scale, sizeof bits[3]);
    bits[4] = lang_gen;
    for (int i = 0; i < 5; i++) {
        h ^= bits[i];
        h *= 16777619u;
    }
    h ^= ((uint32_t)family << 1) ^ (uint32_t)italic;
    h *= 16777619u;
    h ^= h >> 16;
    return h;
}

static bool layout_entry_eq(const txt_layout_entry *e, uint32_t hash, const char *utf8, size_t len,
                            float size_px, float weight, bool italic, optics_text_family family,
                            float scale, uint32_t lang_gen) {
    return e->hash == hash && e->len == len && e->size_px == size_px && e->weight == weight &&
           e->italic == italic && e->family == family && e->scale == scale &&
           e->lang_gen == lang_gen && memcmp(e->utf8, utf8, len) == 0;
}

/* Probe for a live entry matching the full key. Returns NULL on miss.
 * On hit, bumps the entry's use stamp so visible strings survive sweeps.
 * The memcmp in layout_entry_eq is reached only on a hash + scalar-field
 * match, i.e. effectively once per lookup — never a full-table scan. */
static txt_layout_entry *layout_cache_lookup(optics_text_ctx *t, uint32_t hash, const char *utf8,
                                             size_t len, float size_px, float weight, bool italic,
                                             optics_text_family family, float scale,
                                             uint32_t lang_gen) {
    if (!t->layout_entries)
        return nullptr;
    uint32_t mask = t->layout_entries_cap - 1u;
    uint32_t idx = hash & mask;
    for (uint32_t i = 0; i < t->layout_entries_cap; i++) {
        txt_layout_entry *e = &t->layout_entries[idx];
        /* Only a truly-empty slot terminates the chain; tombstones
         * (occupied && !live) are skipped. */
        if (!e->occupied)
            return nullptr;
        if (e->live &&
            layout_entry_eq(e, hash, utf8, len, size_px, weight, italic, family, scale, lang_gen)) {
            e->last_used = t->layout_cache_tick;
            return e;
        }
        idx = (idx + 1u) & mask;
    }
    return nullptr;
}

/* Free an entry's owned buffers and mark the slot dead. The key fields
 * stay behind as a tombstone so probe chains through the slot remain
 * intact until the next rehash. */
static void layout_entry_evict(optics_text_ctx *t, txt_layout_entry *e) {
    txt_free(t, e->utf8, "layout_key");
    e->utf8 = nullptr;
    txt_free(t, e->glyphs, "layout_glyphs");
    e->glyphs = nullptr;
    e->live = false;
    t->layout_entries_live--;
    t->layout_entries_tomb++;
}

/* Re-insert every live entry into a fresh, zeroed table of `new_cap`,
 * dropping all tombstones. The stored hash is reused — the strings are
 * not re-hashed. Returns true on success; on allocation failure the
 * table is left untouched. */
static bool layout_cache_rehash(optics_text_ctx *t, uint32_t new_cap) {
    txt_layout_entry *fresh = txt_alloc(t, (size_t)new_cap * sizeof *fresh, "layout_cache");
    if (!fresh)
        return false;
    uint32_t mask = new_cap - 1u;
    for (uint32_t i = 0; i < t->layout_entries_cap; i++) {
        txt_layout_entry *old = &t->layout_entries[i];
        if (!old->occupied || !old->live)
            continue;
        uint32_t idx = old->hash & mask;
        while (fresh[idx].occupied)
            idx = (idx + 1u) & mask;
        fresh[idx] = *old;
        fresh[idx].occupied = true;
    }
    txt_free(t, t->layout_entries, "layout_cache");
    t->layout_entries = fresh;
    t->layout_entries_cap = new_cap;
    t->layout_entries_tomb = 0;
    return true;
}

/* Capacity-triggered eviction at the table ceiling: first drop every
 * entry idle longer than TXT_LAYOUT_SWEEP_AGE (one pass, no per-frame
 * spike), then — if the working set genuinely exceeds the ceiling and
 * nothing was idle — batch-evict the oldest quarter of live entries and
 * rehash to collapse tombstones so subsequent misses insert in O(1)
 * instead of scanning the whole table on every single miss. */
static void layout_cache_make_room(optics_text_ctx *t) {
    uint32_t swept = 0;
    uint32_t oldest = UINT32_MAX;
    uint32_t newest = 0;
    for (uint32_t i = 0; i < t->layout_entries_cap; i++) {
        txt_layout_entry *e = &t->layout_entries[i];
        if (!e->occupied || !e->live)
            continue;
        if (t->layout_cache_tick - e->last_used > TXT_LAYOUT_SWEEP_AGE) {
            layout_entry_evict(t, e);
            swept++;
        } else {
            if (e->last_used < oldest)
                oldest = e->last_used;
            if (e->last_used > newest)
                newest = e->last_used;
        }
    }
    if (swept == 0 && t->layout_entries_live > 0) {
        uint32_t target = t->layout_entries_live / 4u;
        if (target == 0)
            target = 1u;
        uint32_t span = newest > oldest ? (newest - oldest) : 0u;
        uint32_t cutoff = oldest + span / 4u;
        for (uint32_t i = 0; i < t->layout_entries_cap && swept < target; i++) {
            txt_layout_entry *e = &t->layout_entries[i];
            if (e->occupied && e->live && e->last_used <= cutoff) {
                layout_entry_evict(t, e);
                swept++;
            }
        }
        /* If all timestamps clustered above cutoff, finish the quota by slot. */
        for (uint32_t i = 0; i < t->layout_entries_cap && swept < target; i++) {
            txt_layout_entry *e = &t->layout_entries[i];
            if (e->occupied && e->live) {
                layout_entry_evict(t, e);
                swept++;
            }
        }
    }
    if (swept > 0 || t->layout_entries_tomb > 0) {
        /* Collapse tombstones so `live + tomb` drops below the load ceiling. */
        (void)layout_cache_rehash(t, t->layout_entries_cap);
    }
}

/* Insert a fresh entry for the key, copying the string and the placed
 * glyphs out of the caller's scratch so they outlive this build. The
 * returned entry's layout is fully populated. Returns NULL on allocation
 * failure — the caller then proceeds uncached, as the old cache did. */
static txt_layout_entry *layout_cache_insert(optics_text_ctx *t, uint32_t hash, const char *utf8,
                                             size_t len, float size_px, float weight, bool italic,
                                             optics_text_family family, float scale,
                                             const txt_text_layout *layout) {
    /* Lazy allocation: a measure-only or never-drawn context pays nothing. */
    if (!t->layout_entries) {
        t->layout_entries =
            txt_alloc(t, (size_t)TXT_LAYOUT_CACHE_INIT * sizeof *t->layout_entries, "layout_cache");
        if (!t->layout_entries)
            return nullptr;
        t->layout_entries_cap = TXT_LAYOUT_CACHE_INIT;
    }

    /* Admission control: grow below the ceiling, evict at it. */
    uint32_t used = t->layout_entries_live + t->layout_entries_tomb;
    if ((used << TXT_LAYOUT_LOAD_SHIFT) >= t->layout_entries_cap) {
        if (t->layout_entries_cap < TXT_LAYOUT_CACHE_MAX) {
            (void)layout_cache_rehash(t, t->layout_entries_cap * 2u);
        } else {
            layout_cache_make_room(t);
        }
    }

    uint32_t mask = t->layout_entries_cap - 1u;
    uint32_t idx = hash & mask;
    for (uint32_t i = 0; i < t->layout_entries_cap; i++) {
        txt_layout_entry *e = &t->layout_entries[idx];
        if (e->occupied && e->live) {
            idx = (idx + 1u) & mask;
            continue;
        }
        /* Empty slot or reusable tombstone. */
        char *utf8_copy = txt_alloc(t, len, "layout_key");
        txt_placed_glyph *glyphs_copy =
            txt_alloc(t, (size_t)layout->count * sizeof *glyphs_copy, "layout_glyphs");
        if (!utf8_copy || !glyphs_copy) {
            txt_free(t, utf8_copy, "layout_key");
            txt_free(t, glyphs_copy, "layout_glyphs");
            return nullptr;
        }
        memcpy(utf8_copy, utf8, len);
        memcpy(glyphs_copy, layout->glyphs, (size_t)layout->count * sizeof *glyphs_copy);

        bool was_tomb = e->occupied;
        *e = (txt_layout_entry){
            .occupied = true,
            .live = true,
            .hash = hash,
            .last_used = t->layout_cache_tick,
            .utf8 = utf8_copy,
            .len = len,
            .size_px = size_px,
            .weight = weight,
            .italic = italic,
            .family = family,
            .scale = scale,
            .lang_gen = t->lang_gen,
            .layout = *layout,
            .glyphs = glyphs_copy,
        };
        e->layout.glyphs = glyphs_copy;
        t->layout_entries_live++;
        if (was_tomb)
            t->layout_entries_tomb--;
        return e;
    }
    return nullptr; /* unreachable: admission control always frees a slot */
}

void txt_layout_cache_reset(optics_text_ctx *t) {
    if (!t)
        return;
    for (uint32_t i = 0; i < t->layout_entries_cap; i++) {
        txt_layout_entry *e = &t->layout_entries[i];
        if (!e->occupied)
            continue;
        txt_free(t, e->utf8, "layout_key");
        txt_free(t, e->glyphs, "layout_glyphs");
    }
    txt_free(t, t->layout_entries, "layout_cache");
    t->layout_entries = nullptr;
    t->layout_entries_cap = 0;
    t->layout_entries_live = 0;
    t->layout_entries_tomb = 0;
    /* tick is left monotonic so post-reset entries sort after pre-reset
     * ones in sweep order. */
}

/* ------------------------------------------------------------------ */
/*  Build                                                              */
/* ------------------------------------------------------------------ */

bool txt_text_layout_build(optics_text_ctx *t, const char *utf8, size_t len, float size_px,
                           float weight, bool italic, optics_text_family family, float scale,
                           txt_text_layout *out) {
    memset(out, 0, sizeof *out);
    if (!t || !utf8 || len == 0 || size_px <= 0.0f)
        return false;
    if (scale <= 0.0f)
        scale = 1.0f;

    family = txt_resolve_family(t, family);

    /* Layout cache: hash lookup of a previously shaped string. The key is
     * a content fingerprint (string content + style + scale); a hit avoids
     * re-itemising and re-shaping a static string every frame. */
    t->layout_cache_tick++;
    uint32_t hash = layout_hash(utf8, len, size_px, weight, italic, family, scale, t->lang_gen);
    txt_layout_entry *hit = layout_cache_lookup(t, hash, utf8, len, size_px, weight, italic, family,
                                                scale, t->lang_gen);
    if (hit) {
        *out = hit->layout;
        return out->count > 0;
    }

    int slot_idx = txt_family_to_slot(family, weight, italic);
    float slot_weight = txt_tier_canonical_weight(txt_weight_tier(weight));
    if (t->slots[slot_idx].count == 0 &&
        !txt_init_slot_faces(t, slot_idx, slot_weight, italic, family))
        slot_idx = 0;
    if (t->slots[slot_idx].count == 0)
        return false;

    /* Shape and rasterise on a single grid — the device-pixel size — so glyph
     * advances and bitmaps share one coordinate system; advances are then
     * scaled back to logical px. */
    uint32_t rpx = (uint32_t)lroundf(size_px * scale);
    if (rpx == 0)
        rpx = 1;
    float inv_scale = 1.0f / scale;

    out->scale = scale;
    out->inv_scale = inv_scale;
    out->rpx = rpx;

    int n_runs = txt_itemize(t, slot_idx, utf8, len);

    float pen = 0.0f; /* logical px */
    float max_ascent = 0.0f;
    float max_descent = 0.0f;
    int count = 0;

    for (int i = 0; i < n_runs; i++) {
        const text_run *run = &t->runs_buf[i];
        /* Inter-script auto-space: nudge the pen a quarter-em right at a
         * CJK<->non-CJK boundary when no separator already covers it. The
         * gap carries no glyph or cluster, so it renders and measures as
         * empty space between the runs and caret/selection skip over it. */
        if (i > 0) {
            float gap_em = txt_run_autospace_em(&t->runs_buf[i - 1], run);
            if (gap_em > 0.0f)
                pen += gap_em * size_px;
        }
        if (!txt_ensure_face_loaded(t, run->slot_idx, run->face_idx, rpx))
            continue;
        shape_run(t, run);

        unsigned int n = 0;
        hb_glyph_info_t *info = hb_buffer_get_glyph_infos(t->hb_buf, &n);
        hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(t->hb_buf, &n);
        if (!n)
            continue;

        txt_face *f = &t->slots[run->slot_idx].faces[run->face_idx];
        float asc = size_px * f->ascent_em;
        float desc = size_px * f->descent_em;
        if (asc > max_ascent)
            max_ascent = asc;
        if (desc > max_descent)
            max_descent = desc;

        if (!layout_reserve(t, count + (int)n))
            return false;
        int face_id = encode_face_id(run->slot_idx, run->face_idx);

        for (unsigned j = 0; j < n; j++) {
            txt_placed_glyph *g = &t->layout_buf[count++];
            g->face_id = face_id;
            g->gid = info[j].codepoint;
            g->x = pen + (float)pos[j].x_offset / 64.0f * inv_scale;
            g->y_off = (float)pos[j].y_offset / 64.0f * inv_scale;
            g->advance = (float)pos[j].x_advance / 64.0f * inv_scale;
            g->cluster = (int)(run->byte_off + info[j].cluster);
            g->phase = 0; /* assigned at draw time from the real pen frac */
            g->rtl = run->rtl;
            g->subpixel = !txt_script_is_cjk(run->script);
            pen += g->advance;
        }
    }

    /* Full-width CJK bracket compression: an opening bracket's empty half
     * leads it, so when something precedes it, pull the bracket and the
     * rest of the line left by ½ em (book-kept as a reduction of the
     * previous glyph's advance, clamped so a narrow neighbour like a space
     * never goes negative); a closing bracket's empty half trails it, so
     * when something follows, trim its own advance and let the rest of the
     * line start ½ em earlier. Applied as delta shifts so each glyph's
     * HarfBuzz x_offset and the inter-script run gaps already baked into
     * g->x are preserved. Adjacent 【】 keep their mutual spacing — their
     * empty halves face outward, not each other.
     *
     * Line edges compress too (JLREQ 行頭/行末 約物 half-width setting): an
     * opening bracket at the very start of the run has no previous glyph
     * whose advance could absorb the trim, but its own ink sits in the
     * trailing half of the em-box, so shifting the glyph left by ½ em puts
     * the ink at the pen origin and every following glyph inherits the
     * shift; a closing bracket at the very end simply trims its own
     * advance — there is no following glyph to move, and the width formula
     * (last.x + last.advance) already reflects it. Without this, "（你）"
     * measured 3¼ em instead of 2 em: both of its brackets sit at an edge. */
    if (count > 1) {
        const float half = 0.5f * size_px;
        float shift = 0.0f;
        for (int k = 0; k < count; k++) {
            txt_placed_glyph *g = &t->layout_buf[k];
            g->x -= shift;
            uint32_t cp = 0;
            size_t off = (size_t)g->cluster;
            if (off < len)
                txt_utf8_decode(utf8 + off, len - off, &cp);
            if (txt_is_opening_bracket(cp)) {
                if (k > 0) {
                    float *pa = &t->layout_buf[k - 1].advance;
                    *pa = fmaxf(0.0f, *pa - half);
                }
                g->x -= half;
                shift += half;
            }
            if (txt_is_closing_bracket(cp)) {
                g->advance = fmaxf(0.0f, g->advance - half);
                shift += half;
            }
        }
        /* Width is the trailing edge of the last glyph — but only when
         * that actually trails the line. Marks without a base character
         * (e.g. U+0301 at string start) carry a negative x_offset from
         * HarfBuzz and zero advance, so last.x + last.advance can be
         * negative; the accumulated pen (which already includes every
         * real advance) is the honest width in that case. Take the max
         * of the two: the bracket recomputation wins only when it
         * extends the line, never drags it left of the pen. */
        pen -= shift;
        float trailing = t->layout_buf[count - 1].x + t->layout_buf[count - 1].advance;
        pen = fmaxf(pen, trailing);
        if (pen < 0.0f)
            pen = 0.0f;
    }

    out->glyphs = t->layout_buf;
    out->count = count;
    out->width = pen;
    out->baseline = max_ascent;
    out->height = max_ascent + max_descent;
    if (count > 0) {
        /* Populate the cache. The entry owns copies of the string and the
         * glyph list so they outlive the caller and t->layout_buf. On
         * allocation failure we simply proceed uncached. */
        txt_layout_entry *e =
            layout_cache_insert(t, hash, utf8, len, size_px, weight, italic, family, scale, out);
        if (e)
            /* Point out->glyphs at the cached buffer so it outlives this call. */
            out->glyphs = e->glyphs;
        return true;
    }
    return false;
}

/* ------------------------------------------------------------------ */
/*  Style / scale                                                      */
/* ------------------------------------------------------------------ */

#define TXT_DEFAULT_SIZE_PX 16.0f

/* Unpack a (possibly NULL) public style into the scalars the engine uses.
 * NULL or non-positive size falls back to the context default. The family is
 * resolved against the context default (DEFAULT -> sans-serif at creation). */
static void style_unpack(optics_text_ctx *t, const optics_text_style *s, float *size_px,
                         float *weight, bool *italic, optics_text_family *family) {
    *size_px = (s && s->size_px > 0.0f) ? s->size_px : TXT_DEFAULT_SIZE_PX;
    *weight = s ? s->weight : 0.0f;
    *italic = s ? s->italic : false;
    *family = txt_resolve_family(t, s ? s->family : OPTICS_TEXT_FAMILY_DEFAULT);
}

void optics_text_set_scale(optics_text_ctx *t, float scale) {
    if (!t)
        return;
    /* Scale participates in the layout cache key, so entries shaped at the
     * previous scale simply stop matching and age out via the sweep — no
     * wholesale invalidation (and no re-shape spike) on a scale change. */
    t->scale = (scale > 0.0f) ? scale : 1.0f;
}

float optics_text_scale(const optics_text_ctx *t) {
    return t ? t->scale : 1.0f;
}

optics_text_family optics_text_default_family(const optics_text_ctx *t) {
    return t ? t->default_family : OPTICS_TEXT_FAMILY_SANS;
}

void optics_text_set_default_family(optics_text_ctx *t, optics_text_family family) {
    if (!t)
        return;
    /* The cache key holds the *resolved* family, so a default change needs
     * no invalidation: lookups resolve through the new default and simply
     * miss entries cached under the old one. */
    switch (family) {
    case OPTICS_TEXT_FAMILY_SANS:
    case OPTICS_TEXT_FAMILY_SERIF:
    case OPTICS_TEXT_FAMILY_MONO:
        t->default_family = family;
        break;
    default:
        t->default_family = OPTICS_TEXT_FAMILY_SANS;
        break;
    }
}

void optics_text_set_language(optics_text_ctx *t, const char *bcp47) {
    if (!t)
        return;
    const char *want = (bcp47 && bcp47[0] != '\0') ? bcp47 : "";
    if (strcmp(t->language_tag, want) == 0)
        return;
    size_t len = strlen(want);
    if (len >= sizeof t->language_tag)
        len = sizeof t->language_tag - 1u;
    memcpy(t->language_tag, want, len);
    t->language_tag[len] = '\0';
    t->language =
        len > 0 ? hb_language_from_string(t->language_tag, (int)len) : HB_LANGUAGE_INVALID;
    /* Language participates in both layout and paragraph cache keys via
     * lang_gen, so switching language ages out stale entries without a
     * wholesale invalidation spike. */
    t->lang_gen++;
}

const char *optics_text_language(const optics_text_ctx *t) {
    if (!t || t->language_tag[0] == '\0')
        return nullptr;
    return t->language_tag;
}

/* ------------------------------------------------------------------ */
/*  Measure                                                            */
/* ------------------------------------------------------------------ */

optics_text_metrics optics_text_measure(optics_text_ctx *t, const optics_text_measure_opts *opts) {
    optics_text_metrics m = {};
    if (!t || !opts || !opts->utf8 || opts->len == 0)
        return m;
    const char *utf8 = opts->utf8;
    size_t len = opts->len;
    const optics_text_style *style = opts->style;

    float size_px, weight;
    bool italic;
    optics_text_family family;
    style_unpack(t, style, &size_px, &weight, &italic, &family);

    if (!t->has_backend)
        return txt_text_measure_mono(utf8, len, size_px, weight);

    /* Measure at the context scale — the same key draw (via the canvas
     * scale, which ui keeps in sync with glyph_set_scale) and the
     * caret/selection paths use — so a visible string is shaped once per
     * frame, not twice. Hinting makes advances non-linear in scale, so
     * sharing the entry is also the geometrically correct choice: the
     * metrics match what draw actually places. */
    float scale = (t->scale > 0.0f) ? t->scale : 1.0f;

    txt_text_layout L;
    if (!txt_text_layout_build(t, utf8, len, size_px, weight, italic, family, scale, &L))
        return m;
    m.width = L.width;
    m.height = L.height;
    m.baseline = L.baseline;
    return m;
}

/* ------------------------------------------------------------------ */
/*  Draw                                                               */
/* ------------------------------------------------------------------ */

/* Quads per optics_gfx_canvas_draw_glyph_run flush. Each flush is one draw
 * call; a typical label fits in one flush, long paragraphs take a
 * handful. Stack-resident so the hot path never allocates. */
#define TEXT_RUN_BATCH 256

/* Emit one already-shaped layout pass. Keeping the offset outside glyph
 * rasterisation means every contour sample reuses the exact same cache entry
 * and subpixel phase as the foreground; only destination vertices move. */
static optics_gfx_result draw_layout_pass(optics_text_ctx *t, optics_gfx_canvas *canvas,
                                          optics_gfx_encoder *encoder, const txt_text_layout *L,
                                          float x, float y, float offset_x, float offset_y,
                                          optics_gfx_color color) {
    optics_gfx_result result = OPTICS_GFX_OK;
    float scale = L->scale;
    float inv_scale = L->inv_scale;

    /* Baseline snaps once to an integer device row (no vertical subpixel);
     * every glyph shares it so mixed-face runs sit on one baseline. */
    float baseline_dev = roundf((y + L->baseline) * scale);

    /* Whole run batched through optics_gfx_canvas_draw_glyph_run (gfx
     * ADR-0010): one draw call per TEXT_RUN_BATCH glyphs instead of a
     * draw + push-constant update per glyph. */
    optics_gfx_glyph_quad quads[TEXT_RUN_BATCH];
    optics_gfx_glyph_run_desc run = OPTICS_GFX_GLYPH_RUN_DESC_INIT;
    /* Host path (device-less CPU canvas): tag the coverage buffer with its
     * content generation so the canvas can refuse a recorded segment whose
     * baked UVs predate a later atlas_clear (rearranged texels). */
    optics_gfx_glyph_run_host_atlas_desc host_atlas_gen = OPTICS_GFX_GLYPH_RUN_HOST_ATLAS_DESC_INIT;
    run.atlas = t->atlas_pages[t->atlas_page];
    /* Hold a reference on the batch's atlas for the duration of the walk:
     * txt_glyph_get below can trigger atlas_clear (page cap reached),
     * which optics_gfx_image_release()s every page — and release frees the
     * optics_gfx_image struct inline once the last reference drops. Without
     * this retain, the pending flush's raw run.atlas would dangle and
     * the clears-change flush would read freed memory. (Batches already
     * handed to the canvas hold their own retains via the frame's
     * foreign-image tracking; this covers the not-yet-recorded batch.) */
    optics_gfx_image *batch_atlas = run.atlas ? optics_gfx_image_retain(run.atlas) : nullptr;
    run.atlas = batch_atlas;
    if (!t->atlas_pages[t->atlas_page]) {
        /* Device-less CPU canvas (ADR-0019): feed the host R8 coverage buffer
         * straight to the CPU rasteriser instead of a GPU image. */
        run.host_coverage = t->atlas_pixels;
        run.host_atlas_w = ATLAS_W;
        run.host_atlas_h = ATLAS_H;
        host_atlas_gen.generation = t->atlas_clears;
        run.next = &host_atlas_gen;
    }
    run.quads = quads;

    uint32_t n = 0;
    uint64_t clears = t->atlas_clears;
    uint8_t run_page = 0; /* page the pending batch's UVs were minted on */
    for (int i = 0; i < L->count; i++) {
        const txt_placed_glyph *g = &L->glyphs[i];

        /* Horizontal subpixel positioning: keep the fractional pen, split it
         * into an integer device origin and a phase; the glyph is rasterised
         * with that phase baked in so spacing stays even and crisp without
         * snapping the pen (which is what made gaps jitter). */
        float pen_dev = (x + g->x) * scale;
        float origin = floorf(pen_dev);
        int phase;
        if (g->subpixel) {
            phase = (int)lroundf((pen_dev - origin) * TXT_SUBPIXEL_PHASES);
            if (phase >= TXT_SUBPIXEL_PHASES) {
                phase = 0;
                origin += 1.0f;
            }
        } else {
            /* CJK: integer-snap. One cache entry per glyph regardless of
             * pen fraction, so the working set is not multiplied by the
             * subpixel-phase count. */
            phase = 0;
        }

        /* Capture pending host texels before fetching a glyph can recycle
         * their atlas storage. Recorder capture owns the cropped coverage. */
        if (encoder && !t->atlas_pages[t->atlas_page] && n > 0) {
            run.quad_count = n;
            optics_gfx_encoder_draw_glyph_run(encoder, &run);
            result = optics_gfx_encoder_status(encoder);
            if (result != OPTICS_GFX_OK)
                goto done;
            n = 0;
        }

        glyph_entry *e = txt_glyph_get(t, g->face_id, g->gid, L->rpx, (uint8_t)phase, g->subpixel);

        /* txt_glyph_get may have triggered atlas_clear, which rearranges
         * the atlas wholesale; the quads pending in this batch carry
         * pre-clear UVs and must be flushed before post-clear blits spread
         * further. GPU path: the clear swapped the page images after
         * completing the old pages' uploads, so flush against the retired
         * images and follow the fresh page 0. Host path: texels are
         * rearranged in place, so flush immediately — at most the single
         * cell the triggering glyph just re-blitted can mis-sample for
         * this frame. */
        if (t->atlas_clears != clears) {
            clears = t->atlas_clears;
            if (n > 0) {
                run.quad_count = n;
                if (canvas)
                    optics_gfx_canvas_draw_glyph_run(canvas, &run);
                else if (encoder) {
                    optics_gfx_encoder_draw_glyph_run(encoder, &run);
                    result = optics_gfx_encoder_status(encoder);
                    if (result != OPTICS_GFX_OK)
                        goto done;
                }
                n = 0;
            }
            if (batch_atlas) {
                /* Follow the fresh page 0; swap the batch's own retain. */
                optics_gfx_image *fresh = t->atlas_pages[t->atlas_page];
                if (fresh)
                    (void)optics_gfx_image_retain(fresh);
                if (batch_atlas)
                    optics_gfx_image_release(batch_atlas);
                batch_atlas = fresh;
                run.atlas = batch_atlas;
            } else
                /* Post-clear quads carry new-era UVs: tag them with the new
                 * generation so recorded segments validate against the
                 * rearranged buffer, not its pre-clear contents. */
                host_atlas_gen.generation = t->atlas_clears;
        }
        if (!e) {
            result = OPTICS_GFX_ERROR_BACKEND_FAILURE;
            goto done;
        }
        if (e->w <= 0 || e->h <= 0)
            continue;

        const bool defer_flush = (!canvas && t->atlas_batch_depth > 0);

        /* Multi-page atlas: a batch's quads must all reference one page's
         * image, so a page change mid-run flushes the pending batch first
         * and retargets the run at the entry's page. Cache hits keep the
         * run on one page for whole spans; page changes cluster where the
         * packer rolled over. The batch retain swaps with the page. */
        if (t->atlas_pages[t->atlas_page] && e->atlas_page != run_page) {
            if (n > 0) {
                if (!defer_flush)
                    txt_atlas_flush(t);
                run.quad_count = n;
                if (canvas)
                    optics_gfx_canvas_draw_glyph_run(canvas, &run);
                else if (encoder) {
                    optics_gfx_encoder_draw_glyph_run(encoder, &run);
                    result = optics_gfx_encoder_status(encoder);
                    if (result != OPTICS_GFX_OK)
                        goto done;
                }
                n = 0;
            }
            run_page = e->atlas_page;
            optics_gfx_image *page_img = t->atlas_pages[e->atlas_page];
            if (page_img)
                (void)optics_gfx_image_retain(page_img);
            if (batch_atlas)
                optics_gfx_image_release(batch_atlas);
            batch_atlas = page_img;
            run.atlas = batch_atlas;
        }

        float dst_x_dev = origin + (float)e->left;
        float dst_y_dev = baseline_dev - roundf(g->y_off * scale) - (float)e->top;

        quads[n++] = (optics_gfx_glyph_quad){
            .sx = dst_x_dev * inv_scale + offset_x,
            .sy = dst_y_dev * inv_scale + offset_y,
            .sw = (float)e->w * inv_scale,
            .sh = (float)e->h * inv_scale,
            .ax = e->atlas_x,
            .ay = e->atlas_y,
            .aw = (uint16_t)e->w,
            .ah = (uint16_t)e->h,
            .color = color,
        };
        if (n == TEXT_RUN_BATCH) {
            if (!defer_flush)
                txt_atlas_flush(t);
            run.quad_count = n;
            if (canvas)
                optics_gfx_canvas_draw_glyph_run(canvas, &run);
            else if (encoder)
                optics_gfx_encoder_draw_glyph_run(encoder, &run);
            n = 0;
        }
    }
    if (n > 0) {
        if (canvas || t->atlas_batch_depth == 0)
            txt_atlas_flush(t);
        run.quad_count = n;
        if (canvas)
            optics_gfx_canvas_draw_glyph_run(canvas, &run);
        else if (encoder)
            optics_gfx_encoder_draw_glyph_run(encoder, &run);
    }
done:
    /* The batch's atlas retain was handed over to every flush via the
     * frame's foreign-image tracking (canvas_record_retain_image), so one
     * release here drops the walk's own reference. */
    if (batch_atlas)
        optics_gfx_image_release(batch_atlas);
    if (result == OPTICS_GFX_OK && encoder)
        result = optics_gfx_encoder_status(encoder);
    return result;
}

static optics_gfx_result text_draw_impl(optics_text_ctx *t, optics_gfx_canvas *canvas,
                                        optics_gfx_encoder *encoder, optics_gfx_arena *arena,
                                        float x, float y, const char *utf8, size_t len,
                                        const optics_text_style *style,
                                        optics_gfx_color outline_color, float outline_width) {
    (void)arena;
    /* `atlas` is NULL on a device-less CPU canvas, but the host R8 coverage
     * buffer `atlas_pixels` is still live (txt_atlas_init allocates it
     * unconditionally). The run desc routes via host_coverage then. */
    if (!t || (!canvas && !encoder) || !t->has_backend || !t->atlas_pixels || !utf8 || len == 0)
        return OPTICS_GFX_ERROR_UNSUPPORTED;

    OPTICS_GFX_PROFILE_ZONE(z_draw, "text.draw");

    float size_px, weight;
    bool italic;
    optics_text_family family;
    style_unpack(t, style, &size_px, &weight, &italic, &family);
    optics_gfx_color color = style ? style->color : 0;
    /* The canvas owns the content scale; rasterise glyphs to match it so the
     * canvas's base transform maps the logical quads onto physical pixels
     * crisply. Fall back to the context's own scale (measure-only contexts,
     * or a canvas left at the default). */
    float scale = canvas ? optics_gfx_canvas_get_scale(canvas) : t->scale;
    if (scale <= 0.0f)
        scale = (t->scale > 0.0f) ? t->scale : 1.0f;

    txt_text_layout L;
    if (!txt_text_layout_build(t, utf8, len, size_px, weight, italic, family, scale, &L))
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;

    if (outline_width > 0.0f && isfinite(outline_width) && outline_color != 0) {
        /* Eight samples form a compact, near-circular dilation of the glyph
         * coverage. Diagonals are normalised so the requested width remains
         * the contour radius instead of growing by sqrt(2). Every outline
         * pass precedes the foreground pass, including for runs longer than
         * TEXT_RUN_BATCH, so a batch boundary can never darken earlier text. */
        const float diagonal = outline_width * 0.70710678f;
        const optics_gfx_point offsets[8] = {
            {-outline_width, 0.0f}, {outline_width, 0.0f},  {0.0f, -outline_width},
            {0.0f, outline_width},  {-diagonal, -diagonal}, {diagonal, -diagonal},
            {-diagonal, diagonal},  {diagonal, diagonal},
        };
        for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]); i++) {
            optics_gfx_result result = draw_layout_pass(t, canvas, encoder, &L, x, y, offsets[i].x,
                                                        offsets[i].y, outline_color);
            if (result != OPTICS_GFX_OK) {
                OPTICS_GFX_PROFILE_ZONE_END(z_draw);
                return result;
            }
        }
    }
    optics_gfx_result ret = draw_layout_pass(t, canvas, encoder, &L, x, y, 0.0f, 0.0f, color);
    OPTICS_GFX_PROFILE_ZONE_END(z_draw);
    return ret;
}

void optics_text_draw(optics_text_ctx *t, const optics_text_draw_opts *opts) {
    if (!opts)
        return;
    text_draw_impl(t, opts->canvas, nullptr, opts->arena, opts->x, opts->y, opts->utf8, opts->len,
                   opts->style, opts->outline_color, opts->outline_width);
}

optics_gfx_result optics_text_record(optics_text_ctx *t, const optics_text_record_opts *opts) {
    optics_gfx_result result;
    if (!t || !opts || !opts->encoder || (!opts->utf8 && opts->len) || !isfinite(opts->x) ||
        !isfinite(opts->y) || !isfinite(opts->outline_width) || opts->outline_width < 0) {
        result = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    } else if (!opts->len) {
        result = optics_gfx_encoder_status(opts->encoder);
    } else {
        result = text_draw_impl(t, nullptr, opts->encoder, nullptr, opts->x, opts->y, opts->utf8,
                                opts->len, &opts->style, opts->outline_color, opts->outline_width);
    }
    if (result != OPTICS_GFX_OK && opts && opts->encoder)
        optics_gfx_encoder_fail(opts->encoder, result);
    return result;
}

/* ------------------------------------------------------------------ */
/*  Caret mapping                                                      */
/* ------------------------------------------------------------------ */

/* Visual logical-px x of the caret immediately before logical byte `byte`,
 * relative to the text origin. Uses each glyph's run direction so the caret
 * lands on the correct edge in RTL/mixed text; for pure LTR this reduces to
 * the summed advance of the preceding glyphs. */
float optics_text_x_for_byte(optics_text_ctx *t, const optics_text_x_for_byte_opts *opts) {
    if (!t || !t->has_backend || !opts || !opts->utf8 || opts->len == 0)
        return 0.0f;
    const char *utf8 = opts->utf8;
    size_t len = opts->len;
    size_t byte = opts->byte;
    const optics_text_style *style = opts->style;
    float size_px, weight;
    bool italic;
    optics_text_family family;
    style_unpack(t, style, &size_px, &weight, &italic, &family);

    txt_text_layout L;
    if (!txt_text_layout_build(t, utf8, len, size_px, weight, italic, family, t->scale, &L))
        return 0.0f;

    /* A glyph whose cluster == byte: caret sits at its leading edge
     * (LTR: left, RTL: right). */
    for (int i = 0; i < L.count; i++) {
        const txt_placed_glyph *g = &L.glyphs[i];
        if ((size_t)g->cluster == byte)
            return g->rtl ? g->x + g->advance : g->x;
    }

    /* Otherwise (end of text, or inside a multi-byte cluster): trailing edge
     * of the nearest preceding glyph in logical order. */
    const txt_placed_glyph *best = nullptr;
    for (int i = 0; i < L.count; i++) {
        const txt_placed_glyph *g = &L.glyphs[i];
        if ((size_t)g->cluster < byte && (!best || g->cluster > best->cluster))
            best = g;
    }
    if (best)
        return best->rtl ? best->x : best->x + best->advance;
    return 0.0f;
}

/* Visual rectangles covering the logical byte range [lo, hi). Glyphs are in
 * visual order with a monotonic pen, so contiguous selected glyphs merge into
 * one rect and a direction flip (an unselected glyph appearing between two
 * selected ones in visual order) naturally splits into separate rects. */
int optics_text_selection_rects(optics_text_ctx *t, const optics_text_selection_rects_opts *opts) {
    if (!t || !t->has_backend || !opts || !opts->utf8 || opts->len == 0 || opts->lo >= opts->hi ||
        opts->max <= 0)
        return 0;
    const char *utf8 = opts->utf8;
    size_t len = opts->len;
    size_t lo = opts->lo;
    size_t hi = opts->hi;
    const optics_text_style *style = opts->style;
    optics_text_xrange *out = opts->out;
    int max = opts->max;
    float size_px, weight;
    bool italic;
    optics_text_family family;
    style_unpack(t, style, &size_px, &weight, &italic, &family);

    txt_text_layout L;
    if (!txt_text_layout_build(t, utf8, len, size_px, weight, italic, family, t->scale, &L))
        return 0;

    int n = 0;
    bool active = false;
    float x0 = 0.0f, x1 = 0.0f;

    for (int i = 0; i < L.count; i++) {
        const txt_placed_glyph *g = &L.glyphs[i];
        bool sel = (size_t)g->cluster >= lo && (size_t)g->cluster < hi;
        if (sel) {
            /* Marks without a base carry a negative HarfBuzz x_offset, so
             * a zero-advance mark can sit left of the running pen. Extend
             * the running rect on both sides instead of assuming visual
             * monotonicity — the union of ordered glyph spans is itself
             * an ordered span, and anything else renders as a backwards
             * highlight. */
            float gx0 = g->x;
            float gx1 = g->x + g->advance;
            if (gx1 < gx0) {
                float tmp = gx0;
                gx0 = gx1;
                gx1 = tmp;
            }
            if (!active) {
                x0 = gx0;
                x1 = gx1;
                active = true;
            } else {
                if (gx0 < x0)
                    x0 = gx0;
                if (gx1 > x1)
                    x1 = gx1;
            }
        } else if (active) {
            if (n < max)
                out[n++] = (optics_text_xrange){x0, x1};
            active = false;
        }
    }
    if (active && n < max)
        out[n++] = (optics_text_xrange){x0, x1};
    return n;
}

/* Caret "stops" are the leading edge of each glyph (BiDi-correct) plus the
 * trailing edge of the logically-last glyph. Visual movement walks these stops
 * ordered by x. */
size_t optics_text_visual_move(optics_text_ctx *t, const optics_text_visual_move_opts *opts) {
    if (!t || !t->has_backend || !opts || !opts->utf8 || opts->len == 0)
        return opts ? opts->byte : 0;
    const char *utf8 = opts->utf8;
    size_t len = opts->len;
    size_t byte = opts->byte;
    bool forward = opts->forward;
    const optics_text_style *style = opts->style;
    float size_px, weight;
    bool italic;
    optics_text_family family;
    style_unpack(t, style, &size_px, &weight, &italic, &family);

    txt_text_layout L;
    if (!txt_text_layout_build(t, utf8, len, size_px, weight, italic, family, t->scale, &L) ||
        L.count == 0)
        return byte;

    /* Current caret x (leading edge of `byte`). */
    float cur_x = optics_text_x_for_byte(
        t, &(optics_text_x_for_byte_opts){.utf8 = utf8, .len = len, .byte = byte, .style = style});

    /* Trailing stop: end of the logically-last char. */
    const txt_placed_glyph *last = &L.glyphs[0];
    for (int i = 1; i < L.count; i++)
        if (L.glyphs[i].cluster > last->cluster)
            last = &L.glyphs[i];
    size_t end_byte = len;
    float end_x = last->rtl ? last->x : last->x + last->advance;

    /* Pick the neighbouring stop in x on the requested side. */
    size_t best_byte = byte;
    float best_x = forward ? 1e30f : -1e30f;
    bool found = false;

    for (int i = 0; i <= L.count; i++) {
        size_t b;
        float x;
        if (i < L.count) {
            const txt_placed_glyph *g = &L.glyphs[i];
            b = (size_t)g->cluster;
            x = g->rtl ? g->x + g->advance : g->x;
        } else {
            b = end_byte;
            x = end_x;
        }
        if (forward) {
            if (x > cur_x + 0.01f && x < best_x) {
                best_x = x;
                best_byte = b;
                found = true;
            }
        } else {
            if (x < cur_x - 0.01f && x > best_x) {
                best_x = x;
                best_byte = b;
                found = true;
            }
        }
    }
    return found ? best_byte : byte;
}

/* Source byte offset of the caret nearest local x (relative to text origin). */
size_t optics_text_byte_for_x(optics_text_ctx *t, const optics_text_byte_for_x_opts *opts) {
    if (!t || !t->has_backend || !opts || !opts->utf8 || opts->len == 0)
        return 0;
    const char *utf8 = opts->utf8;
    size_t len = opts->len;
    float local_x = opts->local_x;
    const optics_text_style *style = opts->style;
    float size_px, weight;
    bool italic;
    optics_text_family family;
    style_unpack(t, style, &size_px, &weight, &italic, &family);

    txt_text_layout L;
    if (!txt_text_layout_build(t, utf8, len, size_px, weight, italic, family, t->scale, &L))
        return 0;

    float pen = 0.0f;
    for (int i = 0; i < L.count; i++) {
        if (local_x < pen + L.glyphs[i].advance * 0.5f)
            return (size_t)L.glyphs[i].cluster;
        pen += L.glyphs[i].advance;
    }
    return len;
}

/* ------------------------------------------------------------------ */
/*  Memory reclamation                                                 */
/* ------------------------------------------------------------------ */

void optics_text_compact(optics_text_ctx *t) {
    /* layout_buf and runs_buf follow a high-water policy: they grow to fit
     * the largest input ever seen and stay that size until destroy. For a
     * one-off megabyte paste followed by ordinary typing, that wastes the
     * peak allocation indefinitely. glyph_compact releases the scratch
     * buffers and the layout cache (entries + hash table) back to empty;
     * the next measure/draw/caret call reallocates to whatever size it
     * actually needs. Cheap to call every frame, intended for the host's
     * idle path. */
    if (!t)
        return;
    txt_clear_hinted_outlines(t);
    txt_free(t, t->layout_buf, "layout");
    t->layout_buf = nullptr;
    t->layout_cap = 0;
    txt_free(t, t->runs_buf, "run_buf");
    t->runs_buf = nullptr;
    txt_free(t, t->run_levels_buf, "run_levels_buf");
    t->run_levels_buf = nullptr;
    t->runs_cap = 0;
    txt_itemize_release_scratch(t);
    txt_layout_cache_reset(t);
    txt_paragraph_release_all(t);
}
