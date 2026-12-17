/* paragraph.c — UAX#14 paragraph layout, per-line BiDi & caret mapping (ADR-0186).
 *
 * One line-breaking authority inside liboptics_text. Steady-state calls hit
 * the per-context paragraph cache and perform zero heap allocations; cold
 * calls reuse high-water scratch buffers released by optics_text_compact()
 * and txt_engine_shutdown().
 *
 * The cache is a bounded open-addressing table with an intrusive LRU ring —
 * the same shape as glyph_cache — so lookup, insert and eviction are all
 * O(1). Capacity is the load-bearing detail: every label re-requests the same
 * (string, style, wrap width) tuple on every frame, so a table smaller than
 * one frame's working set does not merely miss, it re-shapes and re-allocates
 * the same entries forever. That is the most expensive text path in the
 * engine and the only allocation site that can land inside a steady-state
 * frame, which is exactly what tests/ui/test_zero_alloc.c forbids. The floor
 * below is therefore the working set of a dense desktop UI (a library table
 * plus a sidebar plus a queue drawer), not "a reasonable number of strings".
 */

#include "text_internal.h"
#include "uax14.h"

#include <math.h>
#include <string.h>

/* Working-set floor and ceiling, in cached layouts. INIT covers a simple
 * shell (a few hundred distinct labels); MAX covers a dense professional UI
 * at 4K with a wide table, a long sidebar and an open drawer, while keeping
 * the table's own footprint ~1 MiB of entry headers on the coldest path.
 * Live entries are held at half of `cap`, so MAX caps the working set at
 * 2048 layouts — past that the LRU tail is recycled rather than growing. */
#define TXT_PARA_CACHE_INIT 512u
#define TXT_PARA_CACHE_MAX 4096u
#define TXT_PARA_CP_INIT 256
#define TXT_PARA_LINES_INIT 16

/* Sentinel slot index for the intrusive LRU ring (no real index collides:
 * cap <= TXT_PARA_CACHE_MAX). */
#define PARA_LRU_NONE UINT32_MAX

/* Slot lifecycle (tri-state, as in glyph_cache): an empty slot terminates a
 * probe chain, a tombstone continues it and may be reused by a later insert.
 * Collapsing the two into one flag silently breaks probe chains on eviction:
 * entries past the tombstone become unreachable while still occupying
 * memory. */
typedef struct txt_para_span_key {
    size_t byte_end;
    float size_px;
    float weight;
    bool italic;
    optics_text_family family;
} txt_para_span_key;

/* A span resolved against the paragraph style, with its vertical metrics. */
typedef struct txt_span_rt {
    size_t b0, b1;
    optics_text_style st;
    float font_h; /* "Ag" line height */
    float base;   /* "Ag" baseline from the top */
} txt_span_rt;

/* One stretch of a spanned line before visual reordering. */
typedef struct txt_piece {
    size_t b0, b1;
    uint32_t span;
    int8_t level;
    uint32_t gaps_before; /* justification gaps preceding it in the line */
    float width;
} txt_piece;

typedef struct txt_para_entry {
    bool occupied;
    bool live;
    uint32_t hash;
    char *utf8;
    size_t len;
    float size_px;
    float weight;
    bool italic;
    optics_text_family family;
    float scale;
    uint32_t lang_gen;
    float max_width;
    float line_height;
    float line_gap;
    optics_text_align align;
    uint32_t max_lines;
    optics_text_overflow overflow;
    /* Layout-relevant span fields as given (colour is paint, not layout). */
    struct txt_para_span_key *spans;
    uint32_t span_count;

    optics_text_line *lines;
    uint32_t line_count;
    optics_text_line_run *runs;
    uint32_t run_count;
    float width;
    float height;
    bool truncated;

    uint32_t lru_prev, lru_next; /* slot indices; PARA_LRU_NONE = end */
} txt_para_entry;

typedef struct txt_para_cache {
    txt_para_entry *slots; /* `cap` entries; allocated on first insert */
    uint32_t cap;          /* power of two; 0 until the first insert   */
    uint32_t live;         /* slots holding a valid layout             */
    uint32_t tombs;        /* occupied-but-invalidated slots           */
    uint32_t lru_head;     /* most recently used                       */
    uint32_t lru_tail;     /* next eviction victim                     */
    uint64_t hits;
    uint64_t misses;
    uint64_t evictions;
} txt_para_cache;

/* ------------------------------------------------------------------ */
/*  Scratch & cache lifecycle                                         */
/* ------------------------------------------------------------------ */

static bool para_cp_reserve(optics_text_ctx *t, int need) {
    if (need <= t->para_cp_cap)
        return true;
    int cap = t->para_cp_cap > 0 ? t->para_cp_cap : TXT_PARA_CP_INIT;
    while (cap < need) {
        if (cap > INT32_MAX / 2)
            return false;
        cap *= 2;
    }
    uint32_t *cp = txt_alloc(t, (size_t)cap * sizeof *cp, "para_cp");
    uint32_t *bo = txt_alloc(t, (size_t)cap * sizeof *bo, "para_bo");
    uint8_t *lb = txt_alloc(t, (size_t)cap * sizeof *lb, "para_lb");
    uint32_t *bt = txt_alloc(t, (size_t)cap * sizeof *bt, "para_bt");
    int8_t *lv = txt_alloc(t, (size_t)cap * sizeof *lv, "para_lv");
    if (!cp || !bo || !lb || !bt || !lv) {
        txt_free(t, cp, "para_cp");
        txt_free(t, bo, "para_bo");
        txt_free(t, lb, "para_lb");
        txt_free(t, bt, "para_bt");
        txt_free(t, lv, "para_lv");
        return false;
    }
    txt_free(t, t->para_cp_buf, "para_cp");
    txt_free(t, t->para_bo_buf, "para_bo");
    txt_free(t, t->para_lb_buf, "para_lb");
    txt_free(t, t->para_bt_buf, "para_bt");
    txt_free(t, t->para_lv_buf, "para_lv");
    t->para_cp_buf = cp;
    t->para_bo_buf = bo;
    t->para_lb_buf = lb;
    t->para_bt_buf = bt;
    t->para_lv_buf = lv;
    t->para_cp_cap = cap;
    return true;
}

static bool para_lines_reserve(optics_text_ctx *t, uint32_t need) {
    if (need <= t->para_line_cap)
        return true;
    uint32_t cap = t->para_line_cap > 0 ? t->para_line_cap : TXT_PARA_LINES_INIT;
    while (cap < need) {
        if (cap > UINT32_MAX / 2u)
            return false;
        cap *= 2u;
    }
    optics_text_line *buf = txt_realloc(t, t->para_line_buf, (size_t)t->para_line_cap * sizeof *buf,
                                        (size_t)cap * sizeof *buf, "para_lines");
    if (!buf)
        return false;
    t->para_line_buf = buf;
    t->para_line_cap = cap;
    return true;
}

static bool para_runs_reserve(optics_text_ctx *t, uint32_t need) {
    if (need <= t->para_run_cap)
        return true;
    uint32_t cap = t->para_run_cap > 0 ? t->para_run_cap : 16u;
    while (cap < need) {
        if (cap > UINT32_MAX / 2u)
            return false;
        cap *= 2u;
    }
    optics_text_line_run *buf =
        txt_realloc(t, t->para_run_buf, (size_t)t->para_run_cap * sizeof *buf,
                    (size_t)cap * sizeof *buf, "para_runs");
    if (!buf)
        return false;
    t->para_run_buf = buf;
    t->para_run_cap = cap;
    return true;
}

/* Grow a high-water scratch array of `size`-byte elements to `need`. */
static bool para_scratch_reserve(optics_text_ctx *t, void **buf, uint32_t *cap, uint32_t need,
                                 size_t size, const char *kind) {
    if (need <= *cap)
        return true;
    uint32_t c = *cap > 0 ? *cap : 8u;
    while (c < need) {
        if (c > UINT32_MAX / 2u)
            return false;
        c *= 2u;
    }
    void *fresh = txt_realloc(t, *buf, (size_t)*cap * size, (size_t)c * size, kind);
    if (!fresh)
        return false;
    *buf = fresh;
    *cap = c;
    return true;
}

/* Releases the entry's owned copies. The slot itself keeps its `occupied`
 * flag so a probe chain through it stays intact; callers decide whether the
 * slot becomes a tombstone or empty. */
static void para_payload_release(optics_text_ctx *t, txt_para_entry *e) {
    txt_free(t, e->utf8, "para_key");
    txt_free(t, e->lines, "para_val");
    txt_free(t, e->runs, "para_runs_val");
    txt_free(t, e->spans, "para_spans_key");
    e->utf8 = nullptr;
    e->lines = nullptr;
    e->runs = nullptr;
    e->spans = nullptr;
    e->span_count = 0;
    e->line_count = 0;
    e->run_count = 0;
}

static void para_entry_free(optics_text_ctx *t, txt_para_entry *e) {
    if (!e)
        return;
    para_payload_release(t, e);
    *e = (txt_para_entry){};
}

void txt_paragraph_release_all(optics_text_ctx *t) {
    if (!t)
        return;
    txt_free(t, t->para_cp_buf, "para_cp");
    txt_free(t, t->para_bo_buf, "para_bo");
    txt_free(t, t->para_lb_buf, "para_lb");
    txt_free(t, t->para_bt_buf, "para_bt");
    txt_free(t, t->para_lv_buf, "para_lv");
    t->para_cp_buf = nullptr;
    t->para_bo_buf = nullptr;
    t->para_lb_buf = nullptr;
    t->para_bt_buf = nullptr;
    t->para_lv_buf = nullptr;
    t->para_cp_cap = 0;

    txt_free(t, t->para_line_buf, "para_lines");
    t->para_line_buf = nullptr;
    t->para_line_cap = 0;

    txt_free(t, t->para_run_buf, "para_runs");
    t->para_run_buf = nullptr;
    t->para_run_cap = 0;

    txt_free(t, t->para_span_buf, "para_spans");
    t->para_span_buf = nullptr;
    t->para_span_cap = 0;
    txt_free(t, t->para_piece_buf, "para_pieces");
    t->para_piece_buf = nullptr;
    t->para_piece_cap = 0;

    if (t->para_cache) {
        txt_para_cache *pc = (txt_para_cache *)t->para_cache;
        for (uint32_t i = 0; i < pc->cap; i++)
            para_entry_free(t, &pc->slots[i]);
        txt_free(t, pc->slots, "para_cache_slots");
        txt_free(t, pc, "para_cache");
        t->para_cache = nullptr;
    }
}

void txt_paragraph_stats(const optics_text_ctx *t, optics_text_stats *out) {
    if (!t || !out || !t->para_cache)
        return;
    const txt_para_cache *pc = (const txt_para_cache *)t->para_cache;
    out->paragraph_cap = pc->cap;
    out->paragraph_live = pc->live;
    out->paragraph_hits = pc->hits;
    out->paragraph_misses = pc->misses;
    out->paragraph_evictions = pc->evictions;
}

/* ------------------------------------------------------------------ */
/*  Cache key & lookup                                                */
/* ------------------------------------------------------------------ */

static uint32_t fnv1a_bytes(uint32_t h, const void *data, size_t n) {
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

static uint32_t para_hash(const char *utf8, size_t len, const optics_text_style *st, float scale,
                          uint32_t lang_gen, const optics_text_paragraph_opts *po) {
    uint32_t h = 2166136261u;
    h = fnv1a_bytes(h, utf8, len);
    h = fnv1a_bytes(h, &st->size_px, sizeof st->size_px);
    h = fnv1a_bytes(h, &st->weight, sizeof st->weight);
    uint8_t it = st->italic ? 1u : 0u;
    h = fnv1a_bytes(h, &it, sizeof it);
    h = fnv1a_bytes(h, &st->family, sizeof st->family);
    h = fnv1a_bytes(h, &scale, sizeof scale);
    h = fnv1a_bytes(h, &lang_gen, sizeof lang_gen);
    h = fnv1a_bytes(h, &po->max_width, sizeof po->max_width);
    h = fnv1a_bytes(h, &po->line_height, sizeof po->line_height);
    h = fnv1a_bytes(h, &po->line_gap, sizeof po->line_gap);
    h = fnv1a_bytes(h, &po->align, sizeof po->align);
    h = fnv1a_bytes(h, &po->span_count, sizeof po->span_count);
    for (uint32_t i = 0; i < po->span_count; i++) {
        const optics_text_span *sp = &po->spans[i];
        uint8_t sit = sp->style.italic ? 1u : 0u;
        h = fnv1a_bytes(h, &sp->byte_end, sizeof sp->byte_end);
        h = fnv1a_bytes(h, &sp->style.size_px, sizeof sp->style.size_px);
        h = fnv1a_bytes(h, &sp->style.weight, sizeof sp->style.weight);
        h = fnv1a_bytes(h, &sit, sizeof sit);
        h = fnv1a_bytes(h, &sp->style.family, sizeof sp->style.family);
    }
    h = fnv1a_bytes(h, &po->max_lines, sizeof po->max_lines);
    h = fnv1a_bytes(h, &po->overflow, sizeof po->overflow);
    /* FNV leaves the low bits weakly mixed, and the slot index is the low
     * bits. A final avalanche (the murmur3 fmix32 shape) spreads similar
     * keys — "Track 1" .. "Track 40", the densest real corpus — over the
     * whole table instead of clustering them into one probe run. */
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return h;
}

static inline bool para_key_eq(const txt_para_entry *e, uint32_t hash, const char *utf8, size_t len,
                               const optics_text_style *st, float scale, uint32_t lang_gen,
                               const optics_text_paragraph_opts *po) {
    if (e->hash != hash || e->len != len)
        return false;
    if (e->size_px != st->size_px || e->weight != st->weight || e->italic != st->italic ||
        e->family != st->family || e->scale != scale || e->lang_gen != lang_gen ||
        e->max_width != po->max_width || e->line_height != po->line_height ||
        e->line_gap != po->line_gap || e->align != po->align || e->max_lines != po->max_lines ||
        e->overflow != po->overflow || e->span_count != po->span_count)
        return false;
    for (uint32_t i = 0; i < po->span_count; i++) {
        const optics_text_span *sp = &po->spans[i];
        const txt_para_span_key *k = &e->spans[i];
        if (k->byte_end != sp->byte_end || k->size_px != sp->style.size_px ||
            k->weight != sp->style.weight || k->italic != sp->style.italic ||
            k->family != sp->style.family)
            return false;
    }
    /* The memcmp is reached only on a full hash + scalar-field match. */
    return len == 0 || memcmp(e->utf8, utf8, len) == 0;
}

/* ------------------------------------------------------------------ */
/*  Intrusive LRU ring (slot indices)                                 */
/* ------------------------------------------------------------------ */

static void para_lru_unlink(txt_para_cache *pc, uint32_t i) {
    txt_para_entry *e = &pc->slots[i];
    if (e->lru_prev != PARA_LRU_NONE)
        pc->slots[e->lru_prev].lru_next = e->lru_next;
    else if (pc->lru_head == i)
        pc->lru_head = e->lru_next;
    if (e->lru_next != PARA_LRU_NONE)
        pc->slots[e->lru_next].lru_prev = e->lru_prev;
    else if (pc->lru_tail == i)
        pc->lru_tail = e->lru_prev;
    e->lru_prev = e->lru_next = PARA_LRU_NONE;
}

static void para_lru_push_front(txt_para_cache *pc, uint32_t i) {
    txt_para_entry *e = &pc->slots[i];
    e->lru_prev = PARA_LRU_NONE;
    e->lru_next = pc->lru_head;
    if (pc->lru_head != PARA_LRU_NONE)
        pc->slots[pc->lru_head].lru_prev = i;
    pc->lru_head = i;
    if (pc->lru_tail == PARA_LRU_NONE)
        pc->lru_tail = i;
}

static inline void para_lru_touch(txt_para_cache *pc, uint32_t i) {
    if (pc->lru_head == i)
        return; /* already MRU: the overwhelming steady-state case */
    para_lru_unlink(pc, i);
    para_lru_push_front(pc, i);
}

/* Drops a live entry. The slot stays occupied as a tombstone (a probe chain
 * must not be cut), unless `clear` also resets the slot to empty. */
static void para_slot_drop(optics_text_ctx *t, txt_para_cache *pc, uint32_t i, bool evicted) {
    txt_para_entry *e = &pc->slots[i];
    if (!e->live)
        return;
    para_lru_unlink(pc, i);
    para_payload_release(t, e);
    e->live = false;
    pc->live--;
    pc->tombs++;
    if (evicted)
        pc->evictions++;
}

/* Rebuilds the table at `new_cap` (double = grow, same = tombstone sweep),
 * preserving the LRU order of the surviving live entries. Reallocating rather
 * than swapping in place is deliberate: the rebuild is rare (once per
 * doubling, and once per cap/4 tombstones) and the ledger sees a balanced
 * alloc/free pair instead of a silent pointer shuffle (ADR-0135). */
static bool para_cache_rebuild(optics_text_ctx *t, txt_para_cache *pc, uint32_t new_cap) {
    txt_para_entry *slots = txt_alloc(t, (size_t)new_cap * sizeof *slots, "para_cache_slots");
    if (!slots)
        return false;
    const uint32_t mask = new_cap - 1u;
    uint32_t head = PARA_LRU_NONE;
    uint32_t tail = PARA_LRU_NONE;
    uint32_t live = 0;
    /* Walk from LRU to MRU so pushing each entry to the front reproduces the
     * ring with the same head (MRU) and tail (victim). */
    for (uint32_t cursor = pc->lru_tail; cursor != PARA_LRU_NONE;) {
        txt_para_entry *old = &pc->slots[cursor];
        uint32_t next = old->lru_prev;
        uint32_t idx = old->hash & mask;
        while (slots[idx].occupied)
            idx = (idx + 1u) & mask;

        slots[idx] = *old;
        slots[idx].occupied = true;
        slots[idx].live = true;
        slots[idx].lru_prev = PARA_LRU_NONE;
        slots[idx].lru_next = head;
        if (head != PARA_LRU_NONE)
            slots[head].lru_prev = idx;
        else
            tail = idx; /* first pushed = oldest = tail */
        head = idx;
        live++;
        cursor = next;
    }

    txt_free(t, pc->slots, "para_cache_slots");
    pc->slots = slots;
    pc->cap = new_cap;
    pc->live = live;
    pc->tombs = 0;
    pc->lru_head = head;
    pc->lru_tail = tail;
    return true;
}

/* Allocates the cache and its table on first use. A context that never lays
 * out a paragraph pays nothing. */
static txt_para_cache *para_cache_ensure(optics_text_ctx *t) {
    if (!t->para_cache) {
        txt_para_cache *created = txt_alloc(t, sizeof *created, "para_cache");
        if (!created)
            return nullptr;
        created->lru_head = PARA_LRU_NONE;
        created->lru_tail = PARA_LRU_NONE;
        t->para_cache = created;
    }
    txt_para_cache *pc = (txt_para_cache *)t->para_cache;
    if (pc->cap == 0 && !para_cache_rebuild(t, pc, TXT_PARA_CACHE_INIT))
        return nullptr;
    return pc;
}

static txt_para_entry *para_cache_lookup(txt_para_cache *pc, uint32_t hash, const char *utf8,
                                         size_t len, const optics_text_style *st, float scale,
                                         uint32_t lang_gen, const optics_text_paragraph_opts *po) {
    if (!pc || pc->cap == 0)
        return nullptr;
    const uint32_t mask = pc->cap - 1u;
    uint32_t idx = hash & mask;
    for (uint32_t probe = 0; probe < pc->cap; probe++) {
        txt_para_entry *e = &pc->slots[idx];
        /* Only an empty slot ends the chain; tombstones are skipped. */
        if (!e->occupied)
            break;
        if (e->live && para_key_eq(e, hash, utf8, len, st, scale, lang_gen, po)) {
            pc->hits++;
            para_lru_touch(pc, idx);
            return e;
        }
        idx = (idx + 1u) & mask;
    }
    pc->misses++;
    return nullptr;
}

static void para_cache_insert(optics_text_ctx *t, uint32_t hash, const char *utf8, size_t len,
                              const optics_text_style *st, float scale,
                              const optics_text_paragraph_opts *po, const optics_text_line *lines,
                              uint32_t line_count, const optics_text_line_run *runs,
                              uint32_t run_count, float width, float height, bool truncated) {
    txt_para_cache *pc = para_cache_ensure(t);
    if (!pc)
        return;

    /* Capacity policy, in this order:
     *   1. Grow first. A frame whose working set grew (a wider window, a
     *      longer table, a drawer opening) should get a bigger table, not
     *      start recycling the entries it just inserted.
     *   2. At the ceiling, recycle the LRU tail in O(1) and hold live entries
     *      at half the table, which keeps probe chains near one comparison.
     *   3. Eviction mints tombstones instead of freeing slots, so capacity
     *      alone never yields a free slot: the table is compacted before
     *      probing once occupancy passes 3/4. */
    if ((pc->live + pc->tombs) * 2u >= pc->cap && pc->cap < TXT_PARA_CACHE_MAX) {
        const uint32_t want = pc->cap * 2u < TXT_PARA_CACHE_MAX ? pc->cap * 2u : TXT_PARA_CACHE_MAX;
        (void)para_cache_rebuild(t, pc, want);
    }
    while (pc->live >= pc->cap / 2u && pc->lru_tail != PARA_LRU_NONE)
        para_slot_drop(t, pc, pc->lru_tail, true);
    if (pc->tombs > 0 && (pc->live + pc->tombs) * 4u >= pc->cap * 3u)
        (void)para_cache_rebuild(t, pc, pc->cap);

    char *key_copy = txt_alloc(t, len > 0 ? len : 1, "para_key");
    optics_text_line *val_copy =
        line_count > 0 ? txt_alloc(t, (size_t)line_count * sizeof *val_copy, "para_val") : nullptr;
    optics_text_line_run *run_copy =
        run_count > 0 ? txt_alloc(t, (size_t)run_count * sizeof *run_copy, "para_runs_val")
                      : nullptr;
    txt_para_span_key *span_copy =
        po->span_count > 0
            ? txt_alloc(t, (size_t)po->span_count * sizeof *span_copy, "para_spans_key")
            : nullptr;
    if (!key_copy || (line_count > 0 && !val_copy) || (run_count > 0 && !run_copy) ||
        (po->span_count > 0 && !span_copy)) {
        txt_free(t, key_copy, "para_key");
        txt_free(t, val_copy, "para_val");
        txt_free(t, run_copy, "para_runs_val");
        txt_free(t, span_copy, "para_spans_key");
        return; /* uncached: the caller still gets its layout */
    }
    for (uint32_t i = 0; i < po->span_count; i++)
        span_copy[i] = (txt_para_span_key){.byte_end = po->spans[i].byte_end,
                                           .size_px = po->spans[i].style.size_px,
                                           .weight = po->spans[i].style.weight,
                                           .italic = po->spans[i].style.italic,
                                           .family = po->spans[i].style.family};
    if (len > 0)
        memcpy(key_copy, utf8, len);
    if (line_count > 0)
        memcpy(val_copy, lines, (size_t)line_count * sizeof *val_copy);
    if (run_count > 0)
        memcpy(run_copy, runs, (size_t)run_count * sizeof *run_copy);

    const uint32_t mask = pc->cap - 1u;
    uint32_t idx = hash & mask;
    uint32_t reuse = PARA_LRU_NONE;
    bool free_slot = false;
    for (uint32_t probe = 0; probe < pc->cap; probe++) {
        const txt_para_entry *e = &pc->slots[idx];
        if (!e->occupied) {
            free_slot = true;
            break;
        }
        if (!e->live && reuse == PARA_LRU_NONE)
            reuse = idx;
        idx = (idx + 1u) & mask;
    }
    if (reuse != PARA_LRU_NONE) {
        idx = reuse;
        pc->tombs--;
    } else if (!free_slot) {
        /* Unreachable while the policy above holds; dropping the entry keeps
         * a corrupt table from spinning in the probe loop. */
        txt_free(t, key_copy, "para_key");
        txt_free(t, val_copy, "para_val");
        txt_free(t, run_copy, "para_runs_val");
        txt_free(t, span_copy, "para_spans_key");
        return;
    }

    pc->slots[idx] = (txt_para_entry){
        .occupied = true,
        .live = true,
        .hash = hash,
        .utf8 = key_copy,
        .len = len,
        .size_px = st->size_px,
        .weight = st->weight,
        .italic = st->italic,
        .family = st->family,
        .scale = scale,
        .lang_gen = t->lang_gen,
        .max_width = po->max_width,
        .line_height = po->line_height,
        .line_gap = po->line_gap,
        .align = po->align,
        .spans = span_copy,
        .span_count = po->span_count,
        .max_lines = po->max_lines,
        .overflow = po->overflow,
        .lines = val_copy,
        .line_count = line_count,
        .runs = run_copy,
        .run_count = run_count,
        .width = width,
        .height = height,
        .truncated = truncated,
        .lru_prev = PARA_LRU_NONE,
        .lru_next = PARA_LRU_NONE,
    };
    pc->live++;
    para_lru_push_front(pc, idx);
}

/* ------------------------------------------------------------------ */
/*  Helpers                                                           */
/* ------------------------------------------------------------------ */

static optics_text_style resolve_style(optics_text_ctx *t, const optics_text_style *in) {
    optics_text_style st = in ? *in : (optics_text_style){};
    if (st.size_px <= 0.0f)
        st.size_px = 14.0f;
    st.family = txt_resolve_family(t, st.family);
    return st;
}

static bool is_mandatory_break_cp(uint32_t cp) {
    return cp == 0x000Au || cp == 0x000Du || cp == 0x000Bu || cp == 0x000Cu || cp == 0x0085u ||
           cp == 0x2028u || cp == 0x2029u;
}

static bool is_trimmable_space_cp(uint32_t cp) {
    return cp == 0x0020u || cp == 0x0009u || cp == 0x000Du;
}

static optics_text_metrics measure_span(optics_text_ctx *t, const char *utf8, size_t start,
                                        size_t end, const optics_text_style *st) {
    if (end <= start)
        return (optics_text_metrics){};
    return optics_text_measure(
        t, &(optics_text_measure_opts){.utf8 = utf8 + start, .len = end - start, .style = st});
}

/* A span's style over the paragraph base: zero fields inherit, italic ORs. */
static optics_text_style span_style(optics_text_ctx *t, const optics_text_style *base,
                                    const optics_text_style *span) {
    optics_text_style st = *base;
    if (span->size_px > 0.0f)
        st.size_px = span->size_px;
    if (span->weight > 0.0f)
        st.weight = span->weight;
    if (span->color)
        st.color = span->color;
    if (span->family != OPTICS_TEXT_FAMILY_DEFAULT)
        st.family = txt_resolve_family(t, span->family);
    st.italic = base->italic || span->italic;
    return st;
}

static bool utf8_boundary(const char *utf8, size_t len, size_t b) {
    return b == 0 || b >= len || ((unsigned char)utf8[b] & 0xC0u) != 0x80u;
}

/* Resolve the paragraph's spans into `t->para_span_buf` (one implicit span
 * covering everything without them) with per-span vertical metrics. */
static optics_gfx_result resolve_spans(optics_text_ctx *t, const optics_text_paragraph_opts *po,
                                       const optics_text_style *st, uint32_t *out_n) {
    const uint32_t n = po->span_count > 0 ? po->span_count : 1u;
    if (po->span_count > 0) {
        if (!po->spans || po->spans[n - 1].byte_end != po->len)
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        size_t prev = 0;
        for (uint32_t i = 0; i < n; i++) {
            const size_t end = po->spans[i].byte_end;
            if (end < prev || end > po->len || !utf8_boundary(po->utf8, po->len, end))
                return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            prev = end;
        }
    }
    if (!para_scratch_reserve(t, &t->para_span_buf, &t->para_span_cap, n, sizeof(txt_span_rt),
                              "para_spans"))
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    txt_span_rt *rs = t->para_span_buf;
    size_t b0 = 0;
    for (uint32_t i = 0; i < n; i++) {
        const size_t b1 = po->span_count > 0 ? po->spans[i].byte_end : po->len;
        const optics_text_style s =
            po->span_count > 0 ? span_style(t, st, &po->spans[i].style) : *st;
        const optics_text_metrics m = optics_text_measure(
            t, &(optics_text_measure_opts){.utf8 = "Ag", .len = 2, .style = &s});
        rs[i] = (txt_span_rt){.b0 = b0,
                              .b1 = b1,
                              .st = s,
                              .font_h = m.height > 0.0f ? m.height : s.size_px,
                              .base = m.baseline > 0.0f ? m.baseline : s.size_px * 0.8f};
        b0 = b1;
    }
    *out_n = n;
    return OPTICS_GFX_OK;
}

/* Index of the span holding `byte` (the last non-empty one at the end). */
static uint32_t span_at(const txt_span_rt *rs, uint32_t n, size_t byte) {
    for (uint32_t i = 0; i < n; i++)
        if (byte < rs[i].b1)
            return i;
    for (uint32_t i = n; i-- > 0;)
        if (rs[i].b1 > rs[i].b0)
            return i;
    return 0;
}

/* Advance of [start, end): each span's part measured in its own style. */
static float measure_range(optics_text_ctx *t, const char *utf8, const txt_span_rt *rs, uint32_t n,
                           size_t start, size_t end) {
    if (n == 1)
        return measure_span(t, utf8, start, end, &rs[0].st).width;
    float w = 0.0f;
    for (uint32_t i = 0; i < n && start < end; i++) {
        const size_t a = rs[i].b0 > start ? rs[i].b0 : start;
        const size_t b = rs[i].b1 < end ? rs[i].b1 : end;
        if (b > a)
            w += measure_span(t, utf8, a, b, &rs[i].st).width;
    }
    return w;
}

/* Tallest ascent and descent of the spans that draw ink in [b0, b1). An empty
 * line takes the metrics of the span it sits in. */
static void line_extent(const txt_span_rt *rs, uint32_t n, size_t b0, size_t b1, float *asc,
                        float *desc) {
    *asc = 0.0f;
    *desc = 0.0f;
    for (uint32_t i = 0; i < n; i++) {
        const bool hit = b1 > b0 ? (rs[i].b0 < b1 && rs[i].b1 > b0 && rs[i].b1 > rs[i].b0) : false;
        if (!hit)
            continue;
        *asc = fmaxf(*asc, rs[i].base);
        *desc = fmaxf(*desc, rs[i].font_h - rs[i].base);
    }
    if (*asc == 0.0f && *desc == 0.0f) {
        const txt_span_rt *s = &rs[span_at(rs, n, b0)];
        *asc = s->base;
        *desc = s->font_h - s->base;
    }
}

/* UBA L2 over one line's pieces: reverse every maximal sequence at or above
 * each level, from the highest down to the lowest odd one. */
static void pieces_to_visual(txt_piece *p, uint32_t n) {
    int8_t max_lv = 0;
    int8_t min_odd = 127;
    for (uint32_t i = 0; i < n; i++) {
        if (p[i].level > max_lv)
            max_lv = p[i].level;
        if ((p[i].level & 1) && p[i].level < min_odd)
            min_odd = p[i].level;
    }
    for (int lv = max_lv; lv >= min_odd; lv--) {
        uint32_t i = 0;
        while (i < n) {
            if (p[i].level < lv) {
                i++;
                continue;
            }
            uint32_t j = i;
            while (j < n && p[j].level >= lv)
                j++;
            for (uint32_t a = i, b = j - 1; a < b; a++, b--) {
                const txt_piece tmp = p[a];
                p[a] = p[b];
                p[b] = tmp;
            }
            i = j;
        }
    }
}

/* Split the line [cur, end) of a spanned paragraph into pieces uniform in
 * span and bidi level (and, when `split_gaps`, cut at every UAX#14 gap),
 * measure them, and order them visually. Returns the piece count, or
 * UINT32_MAX on allocation failure. `*gaps` receives the gap count. */
static uint32_t line_pieces(optics_text_ctx *t, const char *utf8, const txt_span_rt *rs,
                            uint32_t nrs, const uint32_t *bo, const uint8_t *lb, const int8_t *lv,
                            int cur, int end, bool split_gaps, uint32_t *gaps) {
    uint32_t n = 0;
    *gaps = 0;
    int k0 = cur;
    while (k0 < end) {
        const uint32_t sp = span_at(rs, nrs, bo[k0]);
        int k1 = k0 + 1;
        while (k1 < end && bo[k1] < rs[sp].b1 && lv[k1] == lv[k0] &&
               !(split_gaps && lb[k1 - 1] == TXT_LB_ALLOWED))
            k1++;
        if (!para_scratch_reserve(t, &t->para_piece_buf, &t->para_piece_cap, n + 1,
                                  sizeof(txt_piece), "para_pieces"))
            return UINT32_MAX;
        txt_piece *p = t->para_piece_buf;
        if (split_gaps && k0 > cur && lb[k0 - 1] == TXT_LB_ALLOWED)
            (*gaps)++;
        p[n++] = (txt_piece){.b0 = bo[k0],
                             .b1 = bo[k1],
                             .span = sp,
                             .level = lv[k0],
                             .gaps_before = *gaps,
                             .width = measure_span(t, utf8, bo[k0], bo[k1], &rs[sp].st).width};
        k0 = k1;
    }
    pieces_to_visual(t->para_piece_buf, n);
    return n;
}

/* ------------------------------------------------------------------ */
/*  Public API                                                        */
/* ------------------------------------------------------------------ */

optics_gfx_result optics_text_paragraph_layout(optics_text_ctx *t,
                                               const optics_text_paragraph_layout_opts *opts,
                                               optics_text_paragraph *out) {
    if (!t || !opts || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (opts->line_capacity > 0 && !opts->lines)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (opts->run_capacity > 0 && !opts->runs)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;

    const optics_text_paragraph_opts *po = &opts->paragraph;
    if (!isfinite(po->max_width) || !isfinite(po->line_height) || po->line_height < 0.0f ||
        !isfinite(po->line_gap) || po->line_gap < 0.0f || (po->span_count > 0 && !po->spans))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (po->len > TXT_MAX_INPUT_BYTES)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;

    *out = (optics_text_paragraph){
        .lines = opts->lines, .runs = opts->runs, .spans = po->spans, .span_count = po->span_count};

    if (!po->utf8 || po->len == 0)
        return OPTICS_GFX_OK;

    const optics_text_style st = resolve_style(t, po->style);
    const float scale = t->scale > 0.0f ? t->scale : 1.0f;

    /* Cache lookup: O(1) steady-state zero-allocation path. */
    const uint32_t hash = para_hash(po->utf8, po->len, &st, scale, t->lang_gen, po);
    txt_para_entry *hit = para_cache_lookup((txt_para_cache *)t->para_cache, hash, po->utf8,
                                            po->len, &st, scale, t->lang_gen, po);
    if (hit) {
        const uint32_t copy_n =
            hit->line_count < opts->line_capacity ? hit->line_count : opts->line_capacity;
        if (copy_n > 0)
            memcpy(opts->lines, hit->lines, (size_t)copy_n * sizeof(optics_text_line));
        out->line_count = copy_n;
        out->total_lines = hit->line_count;
        out->width = hit->width;
        out->height = hit->height;
        const uint32_t run_n =
            hit->run_count < opts->run_capacity ? hit->run_count : opts->run_capacity;
        if (run_n > 0)
            memcpy(opts->runs, hit->runs, (size_t)run_n * sizeof(optics_text_line_run));
        out->run_count = run_n;
        out->total_runs = hit->run_count;
        out->truncated = hit->truncated;
        out->style = (optics_text_style){.size_px = hit->size_px,
                                         .weight = hit->weight,
                                         .family = hit->family,
                                         .italic = hit->italic};
        return OPTICS_GFX_OK;
    }

    /* Decode UTF-8 into high-water codepoint / byte-offset scratch. */
    if (!para_cp_reserve(t, (int)po->len + 1))
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    uint32_t *cps = t->para_cp_buf;
    uint32_t *bo = t->para_bo_buf;
    uint8_t *lb = t->para_lb_buf;

    int ncp = 0;
    for (size_t b = 0; b < po->len;) {
        uint32_t cp = 0;
        int adv = txt_utf8_decode(po->utf8 + b, po->len - b, &cp);
        cps[ncp] = cp;
        bo[ncp] = (uint32_t)b;
        ncp++;
        b += (size_t)adv;
    }
    bo[ncp] = (uint32_t)po->len;
    if (ncp == 0)
        return OPTICS_GFX_OK;

    /* Compute UAX#14 break opportunities. */
    txt_uax14_compute(cps, ncp, lb);

    /* Spans resolved against the paragraph style, with their metrics. Plain
     * text is one implicit span, so every path below measures through them. */
    uint32_t nrs = 0;
    const optics_gfx_result span_result = resolve_spans(t, po, &st, &nrs);
    if (span_result != OPTICS_GFX_OK)
        return span_result;
    const txt_span_rt *rs = t->para_span_buf;
    const bool spanned = po->span_count > 0;
    int8_t *lv = t->para_lv_buf;

    uint32_t line_count = 0;
    uint32_t run_total = 0;
    float max_line_w = 0.0f;
    float y = 0.0f;
    bool truncated = false;

    /* Walk hard paragraphs delimited by TXT_LB_MANDATORY. */
    int seg_start = 0;
    while (seg_start < ncp) {
        int seg_end = seg_start;
        while (seg_end < ncp && lb[seg_end] != TXT_LB_MANDATORY)
            seg_end++;
        /* seg_end is the index of the mandatory break codepoint (or ncp-1). */
        const int seg_next = seg_end + 1;

        /* Strip trailing mandatory-break codepoints (e.g. LF, CR, CRLF). */
        int vis_end = seg_next;
        while (vis_end > seg_start && is_mandatory_break_cp(cps[vis_end - 1]))
            vis_end--;

        /* Spanned lines are drawn run by run, so they need the hard line's
         * bidi levels to put the runs in visual order (UBA L2). */
        if (spanned && vis_end > seg_start) {
            const FriBidiStrIndex nseg = (FriBidiStrIndex)(vis_end - seg_start);
            FriBidiCharType *bt = (FriBidiCharType *)t->para_bt_buf + seg_start;
            fribidi_get_bidi_types(cps + seg_start, nseg, bt);
            FriBidiParType base_dir = FRIBIDI_PAR_ON;
            if (fribidi_get_par_embedding_levels(bt, nseg, &base_dir,
                                                 (FriBidiLevel *)lv + seg_start) == 0)
                memset(lv + seg_start, 0, (size_t)nseg);
        }

        int cur = seg_start;
        const bool empty_segment = (vis_end == seg_start);
        for (;;) {
            /* Leading spaces never start a line: a soft break consumed the
             * space that caused it, and leading spaces have no ink. */
            while (cur < vis_end && is_trimmable_space_cp(cps[cur]))
                cur++;
            if (cur >= vis_end)
                break;

            int line_end = vis_end;
            int next_cur = vis_end;
            bool ellipsized = false;

            const size_t rem_start_b = bo[cur];
            const size_t rem_end_b = bo[vis_end];
            const float rem_w = measure_range(t, po->utf8, rs, nrs, rem_start_b, rem_end_b);
            float ellipsis_w = 0.0f;

            if (po->max_width > 0.0f && rem_w > po->max_width) {
                /* Largest codepoint prefix that fits, by bisection over the
                 * monotonic advance sum. Backend-independent (works with the
                 * monospace fallback too). */
                int fit = cur;
                int lo = cur;
                int hi = vis_end;
                while (lo <= hi) {
                    int mid = lo + (hi - lo) / 2;
                    if (mid > cur && measure_range(t, po->utf8, rs, nrs, rem_start_b, bo[mid]) <=
                                         po->max_width) {
                        fit = mid;
                        lo = mid + 1;
                    } else {
                        hi = mid - 1;
                    }
                }
                /* Trailing spaces hang (UAX #14 LB7 / CSS white-space): they
                 * never count toward the fit, so a break opportunity just
                 * after the fitting prefix stays reachable. Without this, the
                 * break after "aa aa" is lost whenever "aa aa " overflows,
                 * and the line falls back to an earlier opportunity. */
                while (fit > cur && fit < vis_end && is_trimmable_space_cp(cps[fit]))
                    fit++;
                if (fit <= cur) {
                    /* Force one base codepoint plus any attached CM/ZWJ. */
                    fit = cur + 1;
                    while (fit < vis_end && (txt_uax14_class(cps[fit]) == TXT_LBC_CM ||
                                             txt_uax14_class(cps[fit]) == TXT_LBC_ZWJ))
                        fit++;
                }

                /* Rightmost UAX#14 opportunity in [cur, fit). */
                int brk = -1;
                for (int k = fit - 1; k >= cur; k--) {
                    if (lb[k] == TXT_LB_ALLOWED) {
                        brk = k;
                        break;
                    }
                }

                if (brk >= cur) {
                    next_cur = brk + 1;
                    line_end = brk + 1;
                    while (line_end > cur && is_trimmable_space_cp(cps[line_end - 1]))
                        line_end--;
                } else {
                    line_end = fit;
                    next_cur = fit;
                }
            }

            /* Check max_lines truncation. */
            const bool more_follows = (next_cur < vis_end) || (seg_next < ncp);
            if (po->max_lines > 0 && line_count + 1 == po->max_lines && more_follows) {
                truncated = true;
                if (po->overflow == OPTICS_TEXT_OVERFLOW_ELLIPSIS && po->max_width > 0.0f) {
                    ellipsized = true;
                    /* The ellipsis continues the style of the text it cuts. */
                    const txt_span_rt *es = &rs[span_at(rs, nrs, bo[line_end - 1])];
                    ellipsis_w = optics_text_measure(t,
                                                     &(optics_text_measure_opts){
                                                         .utf8 = "\xe2\x80\xa6",
                                                         .len = 3,
                                                         .style = &es->st,
                                                     })
                                     .width;
                    const float budget =
                        po->max_width > ellipsis_w ? po->max_width - ellipsis_w : 0.0f;
                    while (line_end > cur &&
                           measure_range(t, po->utf8, rs, nrs, bo[cur], bo[line_end]) > budget)
                        line_end--;
                    while (line_end > cur && is_trimmable_space_cp(cps[line_end - 1]))
                        line_end--;
                }
            }

            const size_t b0 = bo[cur];
            const size_t b1 = bo[line_end];

            /* Justification: distribute the leftover width over the UAX#14
             * opportunities inside the line. The last line of a paragraph and
             * a truncated line stay start-aligned. */
            const uint32_t line_first_run = run_total;
            uint32_t line_runs = 0;
            bool justified = false;
            const bool justify_line = po->align == OPTICS_TEXT_ALIGN_JUSTIFY &&
                                      po->max_width > 0.0f && !ellipsized && !truncated &&
                                      ((next_cur < vis_end) || (seg_next < ncp));
            if (!spanned && justify_line) {
                uint32_t gaps = 0;
                for (int k = cur; k < line_end - 1; k++)
                    if (lb[k] == TXT_LB_ALLOWED)
                        gaps++;
                const float natural = measure_span(t, po->utf8, b0, b1, &st).width;
                const float extra = po->max_width - natural;
                if (gaps > 0 && extra > 0.0f) {
                    /* Run x comes from the caret mapping, not a prefix sum: only
                     * a line whose boundaries advance left-to-right can be
                     * stretched this way. An RTL or mixed line's logical order is
                     * not its visual order, so it stays start-aligned rather
                     * than being drawn in the wrong order (ADR-0186: run-level
                     * bidi reordering is the gate for justifying it). */
                    bool ltr = true;
                    float prev_x = 0.0f;
                    for (int k = cur; k <= line_end; k++) {
                        if (k < line_end && k != cur && lb[k] != TXT_LB_ALLOWED)
                            continue;
                        const float x = optics_text_x_for_byte(
                            t, &(optics_text_x_for_byte_opts){.utf8 = po->utf8 + b0,
                                                              .len = b1 - b0,
                                                              .byte = bo[k] - b0,
                                                              .style = &st});
                        if (x + 0.01f < prev_x) {
                            ltr = false;
                            break;
                        }
                        prev_x = x;
                    }
                    if (ltr) {
                        if (!para_runs_reserve(t, run_total + (uint32_t)(line_end - cur)))
                            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
                        const float per = extra / (float)gaps;
                        int run_start = cur;
                        float shift = 0.0f;
                        for (int k = cur; k < line_end - 1; k++) {
                            if (lb[k] != TXT_LB_ALLOWED)
                                continue;
                            const float natural_x = optics_text_x_for_byte(
                                t, &(optics_text_x_for_byte_opts){.utf8 = po->utf8 + b0,
                                                                  .len = b1 - b0,
                                                                  .byte = bo[run_start] - b0,
                                                                  .style = &st});
                            t->para_run_buf[run_total++] =
                                (optics_text_line_run){.byte_start = bo[run_start],
                                                       .byte_end = bo[k + 1],
                                                       .x = natural_x + shift};
                            run_start = k + 1;
                            shift += per;
                        }
                        const float natural_x = optics_text_x_for_byte(
                            t, &(optics_text_x_for_byte_opts){.utf8 = po->utf8 + b0,
                                                              .len = b1 - b0,
                                                              .byte = bo[run_start] - b0,
                                                              .style = &st});
                        t->para_run_buf[run_total++] = (optics_text_line_run){
                            .byte_start = bo[run_start], .byte_end = b1, .x = natural_x + shift};
                        line_runs = run_total - line_first_run;
                        justified = true;
                    }
                }
            }
            /* Spanned lines: pieces uniform in span and level, visual order. A
             * justified spanned line must be left-to-right (the ADR-0186 gate). */
            uint32_t npieces = 0;
            uint32_t gaps = 0;
            float natural_w = 0.0f;
            float per_gap = 0.0f;
            if (spanned) {
                npieces = line_pieces(t, po->utf8, rs, nrs, bo, lb, lv, cur, line_end, justify_line,
                                      &gaps);
                if (npieces == UINT32_MAX)
                    return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
                const txt_piece *pc = t->para_piece_buf;
                bool ltr = true;
                for (uint32_t i = 0; i < npieces; i++) {
                    natural_w += pc[i].width;
                    ltr = ltr && !(pc[i].level & 1);
                }
                if (justify_line && ltr && gaps > 0 && po->max_width > natural_w) {
                    per_gap = (po->max_width - natural_w) / (float)gaps;
                    justified = true;
                }
            } else {
                natural_w = measure_span(t, po->utf8, b0, b1, &st).width;
            }
            const float lw =
                justified ? po->max_width : natural_w + (ellipsized ? ellipsis_w : 0.0f);
            if (lw > max_line_w)
                max_line_w = lw;

            float lx = 0.0f;
            if (po->max_width > 0.0f) {
                if (po->align == OPTICS_TEXT_ALIGN_CENTER)
                    lx = fmaxf((po->max_width - lw) * 0.5f, 0.0f);
                else if (po->align == OPTICS_TEXT_ALIGN_END)
                    lx = fmaxf(po->max_width - lw, 0.0f);
            }

            /* The line box: the tallest span's extent plus leading. */
            float asc = 0.0f;
            float desc = 0.0f;
            line_extent(rs, nrs, b0, b1, &asc, &desc);
            const float natural_h = asc + desc;
            const float lh = po->line_height > 0.0f ? po->line_height : natural_h + po->line_gap;

            if (spanned) {
                if (!para_runs_reserve(t, run_total + npieces))
                    return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
                const txt_piece *pc = t->para_piece_buf;
                float x = lx;
                for (uint32_t i = 0; i < npieces; i++) {
                    t->para_run_buf[run_total++] = (optics_text_line_run){
                        .byte_start = pc[i].b0,
                        .byte_end = pc[i].b1,
                        .x = x + per_gap * (float)pc[i].gaps_before,
                        .y = asc - rs[pc[i].span].base + (lh - natural_h) * 0.5f,
                        .span = pc[i].span,
                    };
                    x += pc[i].width;
                }
                line_runs = npieces;
            }

            if (!para_lines_reserve(t, line_count + 1))
                return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
            t->para_line_buf[line_count++] = (optics_text_line){
                .byte_start = b0,
                .byte_end = b1,
                .x = lx,
                .y = y,
                .width = lw,
                .height = lh,
                .baseline = asc + (lh - natural_h) * 0.5f,
                .ellipsized = ellipsized,
                .first_run = line_first_run,
                .run_count = line_runs,
            };
            y += lh;

            if (truncated)
                break;
            cur = next_cur;
        }

        /* An empty hard line (e.g. "a\n\nb") still occupies a line box. */
        if (empty_segment && !truncated) {
            float asc = 0.0f;
            float desc = 0.0f;
            line_extent(rs, nrs, bo[seg_start], bo[seg_start], &asc, &desc);
            const float natural_h = asc + desc;
            const float lh = po->line_height > 0.0f ? po->line_height : natural_h + po->line_gap;
            if (!para_lines_reserve(t, line_count + 1))
                return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
            t->para_line_buf[line_count++] = (optics_text_line){
                .byte_start = bo[seg_start],
                .byte_end = bo[seg_start],
                .y = y,
                .height = lh,
                .baseline = asc + (lh - natural_h) * 0.5f,
            };
            y += lh;
        }

        if (truncated)
            break;
        seg_start = seg_next;
    }

    const float total_h = y;
    para_cache_insert(t, hash, po->utf8, po->len, &st, scale, po, t->para_line_buf, line_count,
                      t->para_run_buf, run_total, max_line_w, total_h, truncated);

    const uint32_t copy_n = line_count < opts->line_capacity ? line_count : opts->line_capacity;
    if (copy_n > 0)
        memcpy(opts->lines, t->para_line_buf, (size_t)copy_n * sizeof(optics_text_line));

    const uint32_t run_n = run_total < opts->run_capacity ? run_total : opts->run_capacity;
    if (run_n > 0)
        memcpy(opts->runs, t->para_run_buf, (size_t)run_n * sizeof(optics_text_line_run));
    out->line_count = copy_n;
    out->total_lines = line_count;
    out->run_count = run_n;
    out->total_runs = run_total;
    out->width = max_line_w;
    out->height = total_h;
    out->truncated = truncated;
    out->style = st;
    return OPTICS_GFX_OK;
}

/* The stretch of `L` a caret query measures inside, and the style to measure
 * it in: the whole line, or the run that owns the position — on a justified
 * line (the widened gap sits between one run's end and the next run's x) or a
 * spanned one (each run in its own span's style). Runs are in visual order, so
 * a byte is found by containment and an x by position. */
typedef struct para_span {
    size_t byte_start;
    size_t byte_end;
    float x;
    optics_text_style style;
} para_span;

static bool para_line_runs(const optics_text_paragraph *p, const optics_text_line *L) {
    return L->run_count > 0 && p->runs && (uint64_t)L->first_run + L->run_count <= p->run_count;
}

static para_span para_span_of_run(optics_text_ctx *t, const optics_text_paragraph *p,
                                  const optics_text_line_run *r) {
    optics_text_style st = p->style;
    if (p->spans && r->span < p->span_count)
        st = span_style(t, &p->style, &p->spans[r->span].style);
    return (para_span){
        .byte_start = r->byte_start, .byte_end = r->byte_end, .x = r->x, .style = st};
}

static para_span para_span_for_byte(optics_text_ctx *t, const optics_text_paragraph *p,
                                    const optics_text_line *L, size_t byte) {
    if (!para_line_runs(p, L))
        return (para_span){
            .byte_start = L->byte_start, .byte_end = L->byte_end, .x = L->x, .style = p->style};
    const optics_text_line_run *r = &p->runs[L->first_run];
    uint32_t last = 0; /* the logically last run owns the line end */
    for (uint32_t k = 0; k < L->run_count; k++) {
        if (byte >= r[k].byte_start && byte < r[k].byte_end)
            return para_span_of_run(t, p, &r[k]);
        if (r[k].byte_end > r[last].byte_end)
            last = k;
    }
    return para_span_of_run(t, p, &r[last]);
}

static para_span para_span_for_x(optics_text_ctx *t, const optics_text_paragraph *p,
                                 const optics_text_line *L, float local_x) {
    if (!para_line_runs(p, L))
        return (para_span){
            .byte_start = L->byte_start, .byte_end = L->byte_end, .x = L->x, .style = p->style};
    const optics_text_line_run *r = &p->runs[L->first_run];
    uint32_t k = 0;
    while (k + 1 < L->run_count && r[k + 1].x <= local_x)
        ++k;
    return para_span_of_run(t, p, &r[k]);
}

float optics_text_paragraph_x_for_byte(optics_text_ctx *t,
                                       const optics_text_paragraph_x_for_byte_opts *opts) {
    const optics_text_paragraph *p = opts ? opts->paragraph : nullptr;
    if (!t || !p || p->line_count == 0 || !p->lines || !opts->utf8)
        return 0.0f;

    const optics_text_line *L =
        &p->lines[opts->line < p->line_count ? opts->line : p->line_count - 1];
    if (L->byte_end > opts->len || L->byte_start > L->byte_end)
        return L->x;

    const para_span sp = para_span_for_byte(t, p, L, opts->byte);
    size_t rel = 0;
    if (opts->byte >= sp.byte_end)
        rel = sp.byte_end - sp.byte_start;
    else if (opts->byte > sp.byte_start)
        rel = opts->byte - sp.byte_start;

    return sp.x + optics_text_x_for_byte(t, &(optics_text_x_for_byte_opts){
                                                .utf8 = opts->utf8 + sp.byte_start,
                                                .len = sp.byte_end - sp.byte_start,
                                                .byte = rel,
                                                .style = &sp.style,
                                            });
}

size_t optics_text_paragraph_byte_at(optics_text_ctx *t,
                                     const optics_text_paragraph_byte_at_opts *opts) {
    const optics_text_paragraph *p = opts ? opts->paragraph : nullptr;
    if (!t || !p || p->line_count == 0 || !p->lines || !opts->utf8)
        return 0;

    const optics_text_line *L =
        &p->lines[opts->line < p->line_count ? opts->line : p->line_count - 1];
    if (L->byte_end > opts->len || L->byte_start > L->byte_end)
        return L->byte_start;

    const para_span sp = para_span_for_x(t, p, L, opts->local_x);
    return sp.byte_start + optics_text_byte_for_x(t, &(optics_text_byte_for_x_opts){
                                                         .utf8 = opts->utf8 + sp.byte_start,
                                                         .len = sp.byte_end - sp.byte_start,
                                                         .local_x = opts->local_x - sp.x,
                                                         .style = &sp.style,
                                                     });
}
