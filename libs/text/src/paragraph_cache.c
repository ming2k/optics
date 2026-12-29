/* Cached paragraph geometry and its per-context working set (ADR-0186). */
#include "paragraph_cache.h"
#include "text_internal.h"
#include <string.h>

/* Working-set floor and ceiling, in cached layouts. INIT covers a simple
 * shell (a few hundred distinct labels); MAX covers a dense professional UI
 * at 4K with a wide table, a long sidebar and an open drawer, while keeping
 * the table's own footprint ~1 MiB of entry headers on the coldest path.
 * Live entries are held at half of `cap`, so MAX caps the working set at
 * 2048 layouts — past that the LRU tail is recycled rather than growing. */
#define TXT_PARA_CACHE_INIT 512u
#define TXT_PARA_CACHE_MAX 4096u

/* Sentinel slot index for the intrusive LRU ring (no real index collides:
 * cap <= TXT_PARA_CACHE_MAX). */
#define PARA_LRU_NONE UINT32_MAX

typedef struct txt_para_span_key {
    size_t byte_end;
    float size_px;
    float weight;
    bool italic;
    optics_text_family family;
} txt_para_span_key;

/* An empty slot ends probing. Eviction leaves a reusable tombstone so
 * collisions farther down the probe chain remain reachable. */
typedef enum txt_para_slot_state : uint8_t {
    PARA_EMPTY,
    PARA_LIVE,
    PARA_TOMBSTONE,
} txt_para_slot_state;

typedef struct txt_para_entry {
    txt_para_slot_state state;
    uint32_t hash;
    char *utf8;
    size_t len;
    float size_px;
    float weight;
    bool italic;
    optics_text_family family;
    float scale;
    uint32_t shaping_gen;
    float max_width;
    float line_height;
    float line_gap;
    optics_text_align align;
    uint32_t max_lines;
    optics_text_overflow overflow;
    /* Layout-relevant span fields as given (colour is paint, not layout). */
    struct txt_para_span_key *spans;
    uint32_t span_count;

    txt_para_geometry geometry;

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

static void para_payload_release(optics_text_ctx *t, txt_para_entry *e) {
    txt_free(t, e->utf8, "para_key");
    txt_free(t, e->geometry.lines, "para_val");
    txt_free(t, e->geometry.runs, "para_runs_val");
    txt_free(t, e->spans, "para_spans_key");
    *e = (txt_para_entry){.state = PARA_TOMBSTONE};
}

void txt_para_cache_release(optics_text_ctx *t) {
    txt_para_cache *pc = t->para_cache;
    if (!pc)
        return;
    for (uint32_t i = 0; i < pc->cap; i++)
        if (pc->slots[i].state == PARA_LIVE)
            para_payload_release(t, &pc->slots[i]);
    txt_free(t, pc->slots, "para_cache_slots");
    txt_free(t, pc, "para_cache");
    t->para_cache = nullptr;
}

void txt_paragraph_stats(const optics_text_ctx *t, optics_text_stats *out) {
    if (!t || !out || !t->para_cache)
        return;
    const txt_para_cache *pc = t->para_cache;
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

txt_para_key txt_para_cache_key(const optics_text_ctx *t, const optics_text_paragraph_opts *po,
                                const optics_text_style *st) {
    const float scale = t->scale > 0.0f ? t->scale : 1.0f;
    const uint32_t shaping_gen = t->shaping_gen;
    uint32_t h = 2166136261u;
    h = fnv1a_bytes(h, po->utf8, po->len);
    h = fnv1a_bytes(h, &st->size_px, sizeof st->size_px);
    h = fnv1a_bytes(h, &st->weight, sizeof st->weight);
    uint8_t it = st->italic ? 1u : 0u;
    h = fnv1a_bytes(h, &it, sizeof it);
    h = fnv1a_bytes(h, &st->family, sizeof st->family);
    h = fnv1a_bytes(h, &scale, sizeof scale);
    h = fnv1a_bytes(h, &shaping_gen, sizeof shaping_gen);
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
    return (txt_para_key){
        .opts = po, .style = st, .scale = scale, .shaping_gen = shaping_gen, .hash = h};
}

static bool para_key_eq(const txt_para_entry *e, const txt_para_key *key) {
    const optics_text_paragraph_opts *po = key->opts;
    const optics_text_style *st = key->style;
    if (e->hash != key->hash || e->len != po->len)
        return false;
    if (e->size_px != st->size_px || e->weight != st->weight || e->italic != st->italic ||
        e->family != st->family || e->scale != key->scale || e->shaping_gen != key->shaping_gen ||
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
    return memcmp(e->utf8, po->utf8, po->len) == 0;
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

static void para_evict(optics_text_ctx *t, txt_para_cache *pc, uint32_t i) {
    para_lru_unlink(pc, i);
    para_payload_release(t, &pc->slots[i]);
    pc->live--;
    pc->tombs++;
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
        while (slots[idx].state != PARA_EMPTY)
            idx = (idx + 1u) & mask;

        slots[idx] = *old;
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
    txt_para_cache *pc = t->para_cache;
    if (pc->cap == 0 && !para_cache_rebuild(t, pc, TXT_PARA_CACHE_INIT))
        return nullptr;
    return pc;
}

const txt_para_geometry *txt_para_cache_lookup(optics_text_ctx *t, const txt_para_key *key) {
    txt_para_cache *pc = t->para_cache;
    if (!pc || pc->cap == 0)
        return nullptr;
    const uint32_t mask = pc->cap - 1u;
    uint32_t idx = key->hash & mask;
    for (uint32_t probe = 0; probe < pc->cap; probe++) {
        txt_para_entry *e = &pc->slots[idx];
        /* Only an empty slot ends the chain; tombstones are skipped. */
        if (e->state == PARA_EMPTY)
            break;
        if (e->state == PARA_LIVE && para_key_eq(e, key)) {
            pc->hits++;
            para_lru_touch(pc, idx);
            return &e->geometry;
        }
        idx = (idx + 1u) & mask;
    }
    pc->misses++;
    return nullptr;
}

void txt_para_cache_insert(optics_text_ctx *t, const txt_para_key *key,
                           const txt_para_geometry *geometry) {
    const optics_text_paragraph_opts *po = key->opts;
    const optics_text_style *st = key->style;
    const size_t len = po->len;
    const uint32_t line_count = geometry->line_count;
    const uint32_t run_count = geometry->run_count;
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
        para_evict(t, pc, pc->lru_tail);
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
        memcpy(key_copy, po->utf8, len);
    if (line_count > 0)
        memcpy(val_copy, geometry->lines, (size_t)line_count * sizeof *val_copy);
    if (run_count > 0)
        memcpy(run_copy, geometry->runs, (size_t)run_count * sizeof *run_copy);

    const uint32_t mask = pc->cap - 1u;
    uint32_t idx = key->hash & mask;
    uint32_t reuse = PARA_LRU_NONE;
    bool free_slot = false;
    for (uint32_t probe = 0; probe < pc->cap; probe++) {
        const txt_para_entry *e = &pc->slots[idx];
        if (e->state == PARA_EMPTY) {
            free_slot = true;
            break;
        }
        if (e->state == PARA_TOMBSTONE && reuse == PARA_LRU_NONE)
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
        .state = PARA_LIVE,
        .hash = key->hash,
        .utf8 = key_copy,
        .len = len,
        .size_px = st->size_px,
        .weight = st->weight,
        .italic = st->italic,
        .family = st->family,
        .scale = key->scale,
        .shaping_gen = key->shaping_gen,
        .max_width = po->max_width,
        .line_height = po->line_height,
        .line_gap = po->line_gap,
        .align = po->align,
        .spans = span_copy,
        .span_count = po->span_count,
        .max_lines = po->max_lines,
        .overflow = po->overflow,
        .geometry = *geometry,
        .lru_prev = PARA_LRU_NONE,
        .lru_next = PARA_LRU_NONE,
    };
    pc->slots[idx].geometry.lines = val_copy;
    pc->slots[idx].geometry.runs = run_copy;
    pc->live++;
    para_lru_push_front(pc, idx);
}
