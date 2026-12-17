/* text_internal.h — shared state for the FreeType/HarfBuzz text
 * backend, split across face.c (face loading + lifecycle; discovery is
 * delegated to the txt_platform_font.h platform layer), atlas.c
 * (packed R8 coverage atlas + rect allocation + subpixel rasterisation +
 * full-texture reclaim), glyph_cache.c (open-addressing glyph hash table
 * with bounded LRU eviction), itemize.c (BiDi + script + face run
 * itemisation) and layout.c (shaping + subpixel positioning + the public
 * measure/draw/caret entry points).
 *
 * Only compiled when OPTICS_TEXT_HAVE_FTHB is defined. */

#ifndef OPTICS_GFX_TEXT_INTERNAL_H
#define OPTICS_GFX_TEXT_INTERNAL_H

#include <optics/gfx/observe.h>
#include <optics/gfx/profile.h>
#include <optics/text.h>

#include <optics/gfx/vulkan.h>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H
#include FT_MULTIPLE_MASTERS_H
#include FT_OUTLINE_H
#include FT_SIZES_H
#include FT_TRUETYPE_TABLES_H

#include <fribidi.h> /* fribidi.pc exports -I<prefix>/include/fribidi */

#include <hb-ft.h>
#include <hb.h>

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "glyph_cache.h"
#include "txt_platform_font.h"

/* ------------------------------------------------------------------ */
/*  Diagnostics                                                        */
/*                                                                    */
/*  Route text-module messages through the device logger when the     */
/*  context has one (so a consumer's optics_gfx_log_fn receives them via    */
/*  optics_gfx_device_log), else fall back to stderr. The logger path       */
/*  carries "glyph" as the category; the stderr fallback tags     */
/*  the line the same way so measure-only contexts (no device)        */
/*  still produce identifiable output. Callers pass a format with     */
/*  no trailing newline — the helper adds one for stderr and lets     */
/*  the device logger terminate the line.                             */
/* ------------------------------------------------------------------ */
void txt_logf(optics_text_ctx *t, optics_gfx_log_level level, const char *fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 3, 4)))
#endif
    ;

/* ------------------------------------------------------------------ */
/*  Tunables                                                           */
/* ------------------------------------------------------------------ */

/* ---- Glyph cache + atlas capacity (coupled sizing) -----------------
 *
 * The cache and the R8 atlas must be sized together: the cache caps how
 * many (face,gid,rpx,phase) tuples we track, the atlas caps how many
 * pixel rects fit. Whichever is smaller is the real ceiling.
 *
 *   ATLAS 4096x4096 = 16M px. At a typical CJK UI glyph (~45x45 + pad)
 *   that is ~7800 rects; at Latin ~24x24, ~28000.
 *
 *   OPTICS_TEXT_HASH_CAP is the hash TABLE size. With LOAD_FACTOR_SHIFT 1 (0.5)
 *   in glyph_cache.c the effective live-entry ceiling is CAP/2 = 8192.
 *   That number must cover the working set.
 *
 * A long CJK session touches ~3500 common Han chars. Naively that is
 * 3500 x TXT_SUBPIXEL_PHASES(4) = 14000 > 8192, which permanently
 * saturates the cache (steady-state eviction; each evicted glyph is
 * re-rasterised via FreeType on its next appearance). The fix is NOT to
 * balloon both caps (memory + an ever-moving wall) but to stop
 * multiplying CJK by 4: txt_script_is_cjk() snaps ideographs to a single
 * phase, bringing the set back to ~3500, comfortably under 8192 with the
 * atlas to spare. Latin and other sparse scripts keep full subpixel
 * positioning.
 */
#define ATLAS_W 4096
#define ATLAS_H 4096
#define ATLAS_PAD 1 /* transparent gutter between glyphs */
/* Multi-page atlas ceiling. When the shelf packer exhausts a page the
 * allocator first opens a fresh page (a new R8 image with its own cursor
 * and dirty box) instead of clearing the atlas wholesale; a working set
 * that transiently exceeds one page therefore keeps every cached glyph
 * alive instead of forcing the next frame to re-rasterise everything
 * visible. The ceiling bounds device memory (pages x 16 MiB); reaching it
 * falls back to the legacy O(1) full reclaim. The CPU (device-less)
 * canvas keeps the single shared host buffer, so paging applies to the
 * GPU path only. */
#define TXT_ATLAS_MAX_PAGES 4
#define TXT_ATLAS_ALL_PAGES 0xFF /* sentinel: flush every page */
#define OPTICS_TEXT_HASH_CAP 16384
#define OPTICS_TEXT_HASH_INIT 256
#define TXT_STYLE_SLOTS 10 /* 5 CSS weight tiers (400/300/500/600/700) x 2 italic */
#define OPTICS_GFX_TEXT_NUM_FAMILIES                                                               \
    (3 + (int)OPTICS_TEXT_MAX_CUSTOM_FAMILIES) /* sans, serif, mono + custom families (ADR-0208)   \
                                                */
#define MAX_FACES_PER_SLOT 8                   /* primary chain from the platform family query */
#define MAX_TOTAL_FACES 24                     /* hard cap: primary + lazy charset patches */
/* Initial run scratch capacity (stack-free heap buffer in glyph_ctx). The
 * run list grows on demand, so this only sets the high-water line before
 * the first realloc. Picked to cover typical mixed-script paragraphs
 * without any allocation; pathological 1000-run input just grows. */
#define TXT_RUNS_INIT 64
/* Byte-length above which txt_itemize refuses to allocate working buffers.
 * 1 GiB covers any realistic UI text; beyond it the per-codepoint working
 * set (cps + bos + bidi types/levels ≈ 13 B/byte) starts to threaten the
 * process rather than the layout, and callers should chunk the input. */
#define TXT_MAX_INPUT_BYTES (1u << 30)
#define TXT_SUBPIXEL_PHASES 4 /* horizontal subpixel positions */

/* Only small hinted outlines used at fractional positions are retained.
 * Together these caps bound the FreeType-owned point and contour arrays. */
#define TXT_OUTLINE_SLOTS 128
#define TXT_OUTLINE_MAX_POINTS 256
typedef struct txt_hinted_outline {
    FT_Glyph glyph;
    int face_id;
    uint32_t gid;
    uint32_t rpx;
} txt_hinted_outline;

/* ------------------------------------------------------------------ */
/*  Types                                                              */
/* ------------------------------------------------------------------ */

/* Number of recent pixel sizes retained per face as explicit FT_Size
 * objects. UI text interleaves sizes within one family (clock, titles,
 * labels, tooltips); without retained sizes every interleaved glyph paid
 * an FT_Set_Pixel_Sizes resize (which invalidates hb-ft's caches too).
 * 3 covers body + heading + caption on screen at once. */
#define TXT_FACE_SIZE_LRU 3

typedef struct txt_face {
    FT_Face face;
    hb_font_t *hb_font;
    char *path;
    const uint8_t *mem_bytes; /* non-owning view into txt_custom_face.bytes when memory-backed */
    size_t mem_size;
    txtp_charset *charset; /* platform coverage set; NULL = query FT_Get_Char_Index */
    /* Platform face index, passed straight to FT_New_Face. Selects the TTC
     * member; under fontconfig it additionally encodes the chosen variable-
     * font named instance in the high bits (e.g. Regular = 0x40000, Medium
     * = 0x50000). Passing 0 here would load the default instance regardless
     * of the weight we asked for, so weight changes never reached variable
     * CJK faces. */
    FT_Long index;
    uint32_t face_px;
    /* Retained sizes (LRU, most recent first): mixed-size UI text switches
     * sizes per glyph span; activating a retained FT_Size is far cheaper
     * than re-issuing FT_Set_Pixel_Sizes (which also rebuilds hb-ft's
     * scale caches through hb_ft_font_changed). Each size owns its own
     * hb_font because hb-ft bakes the ppem into the font object. Entries
     * with size_px == 0 are unused slots. */
    uint32_t size_px[TXT_FACE_SIZE_LRU];
    FT_Size sizes[TXT_FACE_SIZE_LRU];
    hb_font_t *size_fonts[TXT_FACE_SIZE_LRU];
    float units_per_em;
    float ascent_em;
    float descent_em;
    bool valid;
} txt_face;

typedef struct txt_face_slot {
    /* Primary chain (platform ranked family query, up to
     * MAX_FACES_PER_SLOT) followed by lazily-loaded charset patch faces,
     * capped at MAX_TOTAL_FACES total. Heap-grown because patch faces are
     * discovered at itemize time when a codepoint is not covered by
     * any primary face — e.g. CJK Extension-B, whose only installed
     * fonts rank outside the top-8 family sort and so would otherwise
     * render as .notdef (tofu). See txt_load_patch_face. */
    txt_face *faces;
    int count;
    int cap;
    optics_text_family family; /* slot's family, for charset patch queries */
    float weight;              /* slot's CSS weight, for charset patch queries */
    bool italic;               /* slot's italic flag, for charset patch queries */
} txt_face_slot;

/* One cached glyph image. Defined in glyph_cache.h — included above.
 * Keyed by (face_id, gid, rpx, phase): the same outline at a different
 * horizontal subpixel phase is a distinct entry so fractional pen
 * positions stay crisp without snapping. */

/* A run of text that is uniform in direction + script + font face, in the
 * order it should be laid out left-to-right (visual order). */
typedef struct text_run {
    const char *text; /* points into the caller's utf8 */
    size_t byte_off;  /* offset of text[0] within the source string */
    size_t len;
    int slot_idx;
    int face_idx;
    bool rtl;
    hb_script_t script;
} text_run;

/* One positioned glyph in logical pixels, produced by layout and consumed by
 * measure / draw / caret. x is the unsnapped pen origin relative to the text
 * start; cluster is the source byte offset for caret mapping.
 *
 * `subpixel` is false for CJK ideographic scripts: their dense strokes gain
 * nothing from horizontal subpixel positioning at UI sizes, but each phase
 * is a distinct cache entry (xTXT_SUBPIXEL_PHASES). Snapping CJK to one
 * phase keeps long sessions under the glyph-cache cap. */
typedef struct txt_placed_glyph {
    int face_id;
    uint32_t gid;
    float x;       /* logical px, fractional, from text origin (visual) */
    float y_off;   /* logical px vertical offset */
    float advance; /* logical px */
    int cluster;   /* byte offset into source utf8 */
    uint8_t phase; /* horizontal subpixel phase 0..PHASES-1 */
    bool rtl;      /* glyph's run direction (for caret edges) */
    bool subpixel; /* false => snap to integer x (CJK: 1 phase not 4) */
} txt_placed_glyph;

typedef struct txt_text_layout {
    txt_placed_glyph *glyphs;
    int count;
    uint32_t rpx; /* device-px raster size */
    float scale;
    float inv_scale;
    float width;    /* logical px */
    float height;   /* logical px */
    float baseline; /* logical px, from top */
} txt_text_layout;

/* One cached shaped string. Keyed by (utf8 content, size_px, weight, italic,
 * family, scale); `hash` is the precomputed content fingerprint so lookups
 * only memcmp on a full scalar+hash match (effectively never). Scale stays
 * in the key because hinting makes advances non-linear in scale — a layout
 * shaped at scale 1 is not interchangeable with one shaped at scale 2.
 *
 * Slot lifecycle mirrors glyph_cache (occupied/live tri-state): evictions
 * leave tombstones so probe chains stay intact; the table rehashes to
 * collapse them.
 *
 * `utf8` and `glyphs` are owned copies, allocated at insert and freed when
 * the entry is evicted or the table is reset. layout.glyphs always points
 * at `glyphs`. */
typedef struct txt_layout_entry {
    bool occupied;
    bool live;
    uint32_t hash;      /* content fingerprint, cheap reject before memcmp */
    uint32_t last_used; /* LRU/sweep tick                                 */
    char *utf8;         /* owned copy of the source string                */
    size_t len;
    float size_px;
    float weight;
    bool italic;
    optics_text_family family; /* resolved (never DEFAULT) */
    float scale;
    uint32_t lang_gen;        /* shaping language generation */
    txt_text_layout layout;   /* layout.glyphs points at `glyphs` */
    txt_placed_glyph *glyphs; /* owned placed-glyph copy          */
} txt_layout_entry;

typedef struct txt_custom_face {
    uint8_t *bytes;
    size_t size;
    FT_Long index;
    float weight;
    float min_weight; /* variable-font wght axis min (== weight for static faces) */
    float max_weight; /* variable-font wght axis max (== weight for static faces) */
    bool italic;
} txt_custom_face;

typedef struct txt_custom_family {
    txt_custom_face *faces;
    size_t face_count;
    optics_text_family fallback; /* SANS, SERIF, or MONO */
} txt_custom_family;

struct optics_text_ctx {
    atomic_uint ref_count;
    float scale;      /* device-pixel raster scale (glyph_set_scale) */
    bool has_backend; /* false => degraded to monospace metrics only     */

    optics_gfx_device *dev;
    FT_Library ft;
    hb_buffer_t *hb_buf;
    /* [family * TXT_STYLE_SLOTS + style_slot]. The DEFAULT family is
     * resolved to default_family before indexing, so it never appears here. */
    txt_face_slot slots[OPTICS_GFX_TEXT_NUM_FAMILIES * TXT_STYLE_SLOTS];
    txt_custom_family custom_families[OPTICS_TEXT_MAX_CUSTOM_FAMILIES];
    uint32_t custom_family_count;
    optics_text_family default_family; /* family used by OPTICS_TEXT_FAMILY_DEFAULT */
    hb_language_t language;            /* HB_LANGUAGE_INVALID => hb_language_get_default() */
    uint32_t lang_gen;                 /* bumped when `language` changes (cache key) */
    char language_tag[32];             /* NUL-terminated BCP-47 tag, "" when default */

    /* Glyph hash table + LRU eviction policy. The cache owns "which
     * (face, gid, rpx, phase) tuples do we know"; atlas owns "where do
     * their pixels live". The previous inline (cache + cache_cap +
     * cache_count) trio is what made the bookkeeping bug possible:
     * dead entries were invalidated in atlas.c without decrementing
     * the count, so the table reported permanent saturation. */
    glyph_cache *cache;
    txt_hinted_outline outlines[TXT_OUTLINE_SLOTS];

    /* Multi-page GPU atlas. Page 0 is created lazily on first use exactly
     * as the single image was; pages 1..n appear only when page n-1 is
     * full and the cap allows another. The host coverage buffer
     * (`atlas_pixels`) is shared by all pages: only one page's dirty box is
     * ever pending at a time because the rasteriser always blits into the
     * current page. */
    optics_gfx_image *atlas_pages[TXT_ATLAS_MAX_PAGES];
    uint8_t atlas_page_count; /* pages in use; 0 until first allocation */
    uint8_t atlas_page;       /* current packing page index */
    uint32_t atlas_page_cursor_x[TXT_ATLAS_MAX_PAGES];
    uint32_t atlas_page_cursor_y[TXT_ATLAS_MAX_PAGES];
    uint32_t atlas_page_row_height[TXT_ATLAS_MAX_PAGES];
    /* Per-page dirty boxes (exclusive max); TXT_ATLAS_ALL_PAGES flushes
     * them all. Only the current page accumulates new marks. */
    bool atlas_page_dirty[TXT_ATLAS_MAX_PAGES];
    uint16_t atlas_page_dirty_x0[TXT_ATLAS_MAX_PAGES];
    uint16_t atlas_page_dirty_y0[TXT_ATLAS_MAX_PAGES];
    uint16_t atlas_page_dirty_x1[TXT_ATLAS_MAX_PAGES];
    uint16_t atlas_page_dirty_y1[TXT_ATLAS_MAX_PAGES];
    uint8_t *atlas_pixels;
    /* Count of atlas_clear() calls (full-texture reclaims). Climbs when
     * the working set exceeds every page; each clear forces the next
     * frame to re-rasterise every visible glyph. Exposed via
     * glyph_get_stats for long-session diagnostics. */
    uint64_t atlas_clears;
    uint64_t atlas_uploads;     /* GPU region uploads issued (ADR-0193) */
    uint32_t atlas_batch_depth; /* >0: defer per-run encoder flushes until end_batch */

    /* Multi-frame epoch ring tracking (ADR-0092) */
    uint64_t current_atlas_epoch;
    uint64_t frame_atlas_epoch[OPTICS_GFX_MAX_FRAMES_IN_FLIGHT];

    optics_gfx_sampler *nearest_sampler;

    /* Reused per-call scratch for the placed-glyph list (grows, never per
     * call alloc). Not reentrant — the UI runs single-threaded. */
    txt_placed_glyph *layout_buf;
    /* Tight-row staging for non-full-width atlas uploads (see
     * atlas_upload_rect): retained so the hot flush path does not pay a
     * malloc/free pair per flush. Not reentrant, same contract as
     * layout_buf. */
    uint8_t *atlas_upload_scratch;
    size_t atlas_upload_scratch_cap;
    int layout_cap;

    /* Reused per-call scratch for the itemised run list + BiDi levels.
     * Grows on demand to fit the largest input ever seen; freed on
     * shutdown or via glyph_compact. Holds up to INT_MAX runs in
     * principle — TXT_RUNS_INIT is just the first allocation.
     *
     * run_levels_buf is int8_t to avoid pulling <fribidi.h> into this
     * header; FriBidiLevel is `signed char` so the two are binary
     * compatible and itemize.c casts at the FriBidi call seam. */
    text_run *runs_buf;
    int8_t *run_levels_buf;
    int runs_cap;

    /* Itemizer codepoint scratch (itemize.c): the four per-call arrays
     * — codepoints, byte offsets, bidi types, embedding levels — used
     * to be malloc/free per call past a 256-codepoint stack fallback,
     * with an 8-branch manual cleanup at every early exit. They now
     * share the same high-water policy as runs_buf: grow to the
     * largest text ever itemised, reuse thereafter, release on
     * shutdown or glyph_compact. Not reentrant, same contract. */
    FriBidiChar *cp_buf;     /* codepoints + sentinel slot           */
    uint32_t *bo_buf;        /* per-codepoint source byte offsets    */
    FriBidiCharType *bt_buf; /* bidi type per codepoint              */
    FriBidiLevel *lv_buf;    /* embedding level per codepoint        */
    int cp_cap;              /* entries in each of the four buffers  */

    /* Layout cache: an open-addressing hash table of recently shaped
     * strings (see layout.c). Avoids rebuilding the glyph list on every
     * frame for static UI elements. The key is a content fingerprint
     * (string content + style + scale). The table is allocated lazily on
     * the first insert and grows up to TXT_LAYOUT_CACHE_MAX, after which
     * idle entries are swept / the LRU entry is evicted. */
    txt_layout_entry *layout_entries;
    uint32_t layout_entries_cap;  /* power of two; 0 = not yet allocated */
    uint32_t layout_entries_live; /* slots holding a valid entry          */
    uint32_t layout_entries_tomb; /* occupied-but-evicted slots           */
    uint32_t layout_cache_tick;   /* bumped once per layout build         */

    /* Paragraph layout scratch & cache (ADR-0186, paragraph.c). High-water
     * scratch avoids per-call allocation; the cache keeps steady-state UI
     * frames allocation-free (tests/ui/test_zero_alloc.c). */
    uint32_t *para_cp_buf;
    uint32_t *para_bo_buf;
    uint8_t *para_lb_buf;
    uint32_t *para_bt_buf; /* FriBidiCharType per codepoint (spanned layouts) */
    int8_t *para_lv_buf;   /* FriBidiLevel per codepoint (spanned layouts)    */
    int para_cp_cap;
    optics_text_line *para_line_buf;
    uint32_t para_line_cap;
    optics_text_line_run *para_run_buf;
    uint32_t para_run_cap;
    void *para_span_buf; /* resolved spans, owned by paragraph.c   */
    uint32_t para_span_cap;
    void *para_piece_buf; /* one line's runs before reordering      */
    uint32_t para_piece_cap;
    void *para_cache; /* opaque to non-paragraph TUs; owned by paragraph.c */
};

/* ------------------------------------------------------------------ */
/*  Scope accounting (ADR-0129)                                       */
/*                                                                    */
/*  glyph has no allocation funnel: seventeen call sites across six   */
/*  TUs reach libc directly, and FreeType/HarfBuzz/fontconfig allocate*/
/*  behind their own APIs where no chokepoint exists at all. Rather   */
/*  than wrap every site (which cannot cover the third-party ones),   */
/*  the ledger counts the *resources* the context owns: its own       */
/*  lifetime (one row) plus the atlas pages it mints, which are the   */
/*  only glyph-held GPU objects. A glyph-sector leak is therefore     */
/*  attributable to the context or to a specific atlas page even      */
/*  though the individual mallocs are invisible.                      */
/*                                                                    */
/*  Uses the device ledger when the context has one (a measure-only   */
/*  glyph_ctx has none, and counting is device-scoped by definition). */
/*                                                                    */
/*  The counted unit is the context itself, not its atlas pages: the  */
/*  pages ARE gfx images and are already rows in OPTICS_GFX_SCOPE_DEVICE.  */
/*  Counting them twice would make a single leak look like two and    */
/*  teach readers to distrust the totals. */
/* ------------------------------------------------------------------ */

/* Allocation funnels for glyph internals (ADR-0135).
 *
 * Every glyph-owned buffer goes through these so the consumer's allocator is
 * honoured and the memory is attributed to text/core. `t->dev` may be NULL for
 * a measure-only context, where libc is the only answer.
 *
 * `kind` names the buffer class so a leak report says which one: "atlas",
 * "run_buf", "bidi_buf", "layout_cache", "scratch". */
static inline void *txt_alloc(optics_text_ctx *t, size_t bytes, const char *kind) {
    if (!t || !t->dev)
        return calloc(1, bytes);
    void *p = nullptr;
    if (optics_gfx_device_alloc(t->dev,
                                &(optics_gfx_device_alloc_opts){
                                    .type = OPTICS_GFX_TYPE_DEVICE_ALLOC_OPTS,
                                    .bytes = bytes,
                                    .owner = "text/core",
                                    .kind = kind,
                                    .scope = OPTICS_GFX_SCOPE_CONTEXT,
                                },
                                &p) != OPTICS_GFX_OK)
        return nullptr;
    return p;
}

static inline void txt_free(optics_text_ctx *t, void *p, const char *kind) {
    if (!p)
        return;
    if (!t || !t->dev) {
        free(p);
        return;
    }
    optics_gfx_device_free(t->dev, &(optics_gfx_device_free_opts){
                                       .type = OPTICS_GFX_TYPE_DEVICE_FREE_OPTS,
                                       .ptr = p,
                                       .owner = "text/core",
                                       .kind = kind,
                                       .scope = OPTICS_GFX_SCOPE_CONTEXT,
                                   });
}

/* Growth without realloc: allocate, copy the common prefix, free the old. The
 * ledger therefore sees a balanced pair rather than a silent pointer swap
 * (ADR-0135 deleted optics_gfx_allocator.realloc for exactly this reason). */
static inline void *txt_realloc(optics_text_ctx *t, void *old, size_t old_bytes, size_t new_bytes,
                                const char *kind) {
    void *fresh = txt_alloc(t, new_bytes, kind);
    if (!fresh)
        return nullptr;
    if (old) {
        memcpy(fresh, old, old_bytes < new_bytes ? old_bytes : new_bytes);
        txt_free(t, old, kind);
    }
    return fresh;
}

static inline void txt_observe_acquire(optics_text_ctx *t, const char *kind, uint64_t bytes) {
    if (t && t->dev)
        OPTICS_GFX_OBSERVE_ACQUIRE(t->dev, OPTICS_GFX_SCOPE_CONTEXT, OPTICS_GFX_LIFETIME_CONTEXT,
                                   kind, "text/core", bytes, OPTICS_GFX_SITE_NONE);
}

static inline void txt_observe_release(optics_text_ctx *t, const char *kind, uint64_t bytes) {
    if (t && t->dev)
        OPTICS_GFX_OBSERVE_RELEASE(t->dev, OPTICS_GFX_SCOPE_CONTEXT, kind, "text/core", bytes);
}

/* ------------------------------------------------------------------ */
/*  Small shared helpers                                               */
/* ------------------------------------------------------------------ */

/* CJK ideographic scripts. Their glyphs are stroke-dense, so at UI sizes a
 * horizontal subpixel shift is visually negligible — but it still costs a
 * distinct cache entry per phase (xTXT_SUBPIXEL_PHASES). Snapping these to
 * one phase collapses the CJK working set (~3500 chars) back under the
 * cache's effective ceiling. Latin/Cyrillic/Greek etc. keep full subpixel
 * positioning where it actually matters. */
static inline bool txt_script_is_cjk(hb_script_t sc) {
    return sc == HB_SCRIPT_HAN || sc == HB_SCRIPT_HIRAGANA || sc == HB_SCRIPT_KATAKANA ||
           sc == HB_SCRIPT_HANGUL || sc == HB_SCRIPT_BOPOMOFO;
}

static inline int encode_face_id(int slot_idx, int face_idx) {
    return (slot_idx << 8) | face_idx;
}

/* Decode one UTF-8 scalar from a buffer of `remaining` bytes; returns bytes
 * consumed (>=1), 0xFFFD on error. The remaining-length parameter is what
 * makes this safe for raw (ptr,len) callers whose final codepoint may be
 * truncated — without it the multibyte branches would read p[1..3] past the
 * end of the buffer and could segfault at a page boundary. */
static inline int txt_utf8_decode(const char *p, size_t remaining, uint32_t *out_cp) {
    unsigned char c = (unsigned char)*p;
    if ((c & 0x80) == 0) {
        *out_cp = c;
        return 1;
    }
    if ((c & 0xe0) == 0xc0) {
        if (remaining >= 2 && (p[1] & 0xc0) == 0x80) {
            *out_cp = ((c & 0x1f) << 6) | (p[1] & 0x3f);
            return 2;
        }
    } else if ((c & 0xf0) == 0xe0) {
        if (remaining >= 3 && (p[1] & 0xc0) == 0x80 && (p[2] & 0xc0) == 0x80) {
            *out_cp = ((c & 0x0f) << 12) | ((p[1] & 0x3f) << 6) | (p[2] & 0x3f);
            return 3;
        }
    } else if ((c & 0xf8) == 0xf0) {
        if (remaining >= 4 && (p[1] & 0xc0) == 0x80 && (p[2] & 0xc0) == 0x80 &&
            (p[3] & 0xc0) == 0x80) {
            *out_cp =
                ((c & 0x07) << 18) | ((p[1] & 0x3f) << 12) | ((p[2] & 0x3f) << 6) | (p[3] & 0x3f);
            return 4;
        }
    }
    *out_cp = 0xFFFD;
    return 1;
}

/* 5 CSS weight tiers x 2 italic = 10 style slots per family:
 *   0=regular(400), 1=light(300), 2=medium(500), 3=semibold(600), 4=bold(700),
 *   5..9 = italic counterparts.
 * Keeping Regular(400) at index 0 preserves slot 0 as the eager sans-regular
 * baseline in txt_engine_init. */
static inline int txt_weight_tier(float weight) {
    if (weight <= 0.0f)
        return 0; /* default -> Regular (400) */
    if (weight < 350.0f)
        return 1; /* Thin / ExtraLight / Light -> Light (300) */
    if (weight < 450.0f)
        return 0; /* Regular (400) */
    if (weight < 550.0f)
        return 2; /* Medium (500) */
    if (weight < 650.0f)
        return 3; /* SemiBold (600) */
    return 4;     /* Bold / ExtraBold / Black -> Bold (700) */
}

static inline float txt_tier_canonical_weight(int tier) {
    static const float weights[5] = {400.0f, 300.0f, 500.0f, 600.0f, 700.0f};
    return (tier >= 0 && tier < 5) ? weights[tier] : 400.0f;
}

static inline int txt_style_to_slot(float weight, bool italic) {
    return txt_weight_tier(weight) + (italic ? 5 : 0);
}

/* Map a resolved (non-DEFAULT) family to a 0-based family index for slot
 * indexing. Callers must resolve DEFAULT to a concrete family first. */
static inline int txt_family_index(optics_text_family fam) {
    int i = (int)fam - 1; /* SANS=1 -> 0, SERIF=2 -> 1, MONO=3 -> 2 */
    if (i < 0 || i >= OPTICS_GFX_TEXT_NUM_FAMILIES)
        i = 0; /* SANS fallback */
    return i;
}

/* Combined slot index for a resolved family + weight + italic. */
static inline int txt_family_to_slot(optics_text_family fam, float weight, bool italic) {
    return txt_family_index(fam) * TXT_STYLE_SLOTS + txt_style_to_slot(weight, italic);
}

static inline bool txt_is_valid_family(const optics_text_ctx *t, optics_text_family fam) {
    if (fam == OPTICS_TEXT_FAMILY_SANS || fam == OPTICS_TEXT_FAMILY_SERIF ||
        fam == OPTICS_TEXT_FAMILY_MONO)
        return true;
    if (t && (uint32_t)fam >= OPTICS_TEXT_FAMILY_CUSTOM_BASE &&
        (uint32_t)fam < OPTICS_TEXT_FAMILY_CUSTOM_BASE + t->custom_family_count)
        return true;
    return false;
}

/* Resolve a (possibly DEFAULT) family against the context's configured
 * default. DEFAULT and any unregistered/out-of-range value fall back to the
 * context default. */
static inline optics_text_family txt_resolve_family(optics_text_ctx *t, optics_text_family fam) {
    if (txt_is_valid_family(t, fam))
        return fam;
    return t ? t->default_family : OPTICS_TEXT_FAMILY_SANS;
}

/* Resize a face and keep its HarfBuzz font in sync. hb-ft caches the FT
 * ppem/scale, so without hb_ft_font_changed() shaped advances would stay
 * frozen at the size the hb_font was created with — making text spacing
 * independent of point size. With it, advances come back in 26.6 px at the
 * new size (advance/64 == pixels).
 *
 * Size LRU: mixed-size UI text (clock / title / labels in one family)
 * interleaves sizes per glyph span. A retained FT_Size is activated
 * instead of re-resizing; each retained size keeps its own hb_font
 * because hb-ft bakes ppem into the font object. Only a genuinely new
 * size pays the FT_Set_Pixel_Sizes + hb_ft_font_changed cost, and the
 * least-recently-used retained size is recycled. */
static inline bool txt_face_set_px(txt_face *f, uint32_t px) {
    if (f->face_px == px)
        return true;

    /* LRU hit: activate the retained size and its pre-synced hb_font. */
    for (int i = 0; i < TXT_FACE_SIZE_LRU; i++) {
        if (f->size_px[i] == px && f->sizes[i]) {
            if (FT_Activate_Size(f->sizes[i]) != 0)
                return false;
            /* Move the hit to the front (slot 0 = most recent). */
            uint32_t sp = f->size_px[i];
            FT_Size sz = f->sizes[i];
            hb_font_t *hb = f->size_fonts[i];
            for (int j = i; j > 0; j--) {
                f->size_px[j] = f->size_px[j - 1];
                f->sizes[j] = f->sizes[j - 1];
                f->size_fonts[j] = f->size_fonts[j - 1];
            }
            f->size_px[0] = sp;
            f->sizes[0] = sz;
            f->size_fonts[0] = hb;
            f->face_px = px;
            f->hb_font = hb;
            return true;
        }
    }

    /* Miss: configure a fresh FT_Size without touching the active retained
     * size. FT_Set_Pixel_Sizes always mutates face->size; calling it before
     * FT_New_Size would silently rewrite the current LRU entry while leaving
     * its size_px key and hb_font unchanged. A later hit would then shape at
     * the keyed size but rasterise at the rewritten size. */
    FT_Size previous = f->face->size;
    FT_Size sz = nullptr;
    if (FT_New_Size(f->face, &sz) != 0 || !sz)
        return false;
    if (FT_Activate_Size(sz) != 0) {
        FT_Done_Size(sz);
        return false;
    }
    if (FT_Set_Pixel_Sizes(f->face, 0, px) != 0) {
        (void)FT_Activate_Size(previous);
        FT_Done_Size(sz);
        return false;
    }

    hb_font_t *hb = hb_ft_font_create_referenced(f->face);
    if (!hb) {
        (void)FT_Activate_Size(previous);
        FT_Done_Size(sz);
        return false;
    }

    /* Shift the LRU right, evicting the tail. The LRU slots are the sole
     * owners of the retained hb_fonts (f->hb_font aliases slot 0). */
    int tail = TXT_FACE_SIZE_LRU - 1;
    if (f->size_fonts[tail])
        hb_font_destroy(f->size_fonts[tail]);
    if (f->sizes[tail])
        FT_Done_Size(f->sizes[tail]);
    for (int j = tail; j > 0; j--) {
        f->size_px[j] = f->size_px[j - 1];
        f->sizes[j] = f->sizes[j - 1];
        f->size_fonts[j] = f->size_fonts[j - 1];
    }
    f->size_px[0] = px;
    f->sizes[0] = sz;
    f->size_fonts[0] = hb;
    f->hb_font = hb;
    f->face_px = px;
    return true;
}

/* ------------------------------------------------------------------ */
/*  Inter-TU API                                                       */
/* ------------------------------------------------------------------ */

/* face.c */
bool txt_init_slot_faces(optics_text_ctx *t, int slot_idx, float weight, bool italic,
                         optics_text_family family);
bool txt_ensure_face_loaded(optics_text_ctx *t, int slot_idx, int face_idx, uint32_t req_px);
int txt_find_face_for_char(optics_text_ctx *t, int slot_idx, uint32_t cp);

/* atlas.c */
bool txt_atlas_init(optics_text_ctx *t);
void txt_atlas_destroy(optics_text_ctx *t);
void txt_clear_hinted_outlines(optics_text_ctx *t);
glyph_entry *txt_glyph_get(optics_text_ctx *t, int face_id, uint32_t gid, uint32_t rpx,
                           uint8_t phase, bool subpixel);
/* Mark a region of the CPU-side atlas pixels as modified (cache-miss
 * blit path). The region is uploaded to the GPU atlas image in one
 * batch by txt_atlas_flush(), avoiding a per-glyph GPU submit. */
void txt_atlas_mark_dirty(optics_text_ctx *t, uint16_t x, uint16_t y, uint16_t w, uint16_t h);
/* Upload the dirty bounding box to the GPU atlas image in a single
 * optics_gfx_image_update_region call, then clear the dirty box. No-op if
 * nothing is dirty. Called by glyph_draw before each
 * optics_gfx_canvas_draw_glyph_run so quads never sample un-uploaded texels. */
void txt_atlas_flush(optics_text_ctx *t);

/* itemize.c — grows t->runs_buf / t->run_levels_buf to fit, fills them in
 * visual (left-to-right) order and returns the run count. Returns 0 on
 * allocation failure or empty input (runs_buf may be untouched). `len`
 * bounds the source string (no NUL assumption). There is no MAX_RUNS cap —
 * the buffers grow with the input. */
int txt_itemize(optics_text_ctx *t, int slot_idx, const char *utf8, size_t len);

/* Release the itemizer codepoint scratch (shutdown + glyph_compact).
 * Idempotent; part of the one high-water reclamation surface shared by
 * runs_buf/layout_buf (see glyph_compact). */
void txt_itemize_release_scratch(optics_text_ctx *t);

/* layout.c — builds the placed-glyph list into t->layout_buf. `len` bounds
 * the source string. `family` is resolved to a concrete family by the caller
 * (never DEFAULT). */
bool txt_text_layout_build(optics_text_ctx *t, const char *utf8, size_t len, float size_px,
                           float weight, bool italic, optics_text_family family, float scale,
                           txt_text_layout *out);

/* layout.c — release every layout-cache entry's owned buffers and the hash
 * table itself. Null-safe on a zeroed context; the table is reallocated
 * lazily on the next insert. */
void txt_layout_cache_reset(optics_text_ctx *t);

/* paragraph.c — release paragraph scratch buffers and paragraph cache
 * (shutdown + optics_text_compact). Null-safe and idempotent. */
void txt_paragraph_release_all(optics_text_ctx *t);

/* paragraph.c — fills the paragraph half of `optics_text_stats`. Reported so
 * a host can prove its steady-state frame is cache-stable: a frame that
 * bumps `paragraph_misses` re-shaped (and re-allocated) text it already laid
 * out, which is a regression of the zero-allocation frame contract. */
void txt_paragraph_stats(const optics_text_ctx *t, optics_text_stats *out);

/* face.c — engine lifecycle. txt_engine_init returns NULL if FreeType/
 * Fontconfig init or font discovery fails; the public glyph_create then
 * degrades to a measure-only monospace context. txt_engine_shutdown is
 * null-safe and frees `t` itself (works on a zeroed degraded context too). */
optics_text_ctx *txt_engine_init(optics_gfx_device *dev);
void txt_engine_shutdown(optics_text_ctx *t);

/* mono_stub.c — monospace fallback metrics (always available). */
optics_text_metrics txt_text_measure_mono(const char *utf8, size_t len, float size_px,
                                          float weight);

#endif /* OPTICS_GFX_TEXT_INTERNAL_H */
