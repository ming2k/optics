/* paragraph.c — UAX#14 paragraph layout, per-line BiDi & caret mapping (ADR-0186).
 *
 * One line-breaking authority inside liboptics_text. Steady-state calls hit
 * the per-context paragraph cache and perform zero heap allocations; cold
 * calls reuse high-water scratch buffers released by optics_text_compact()
 * and txt_engine_shutdown().
 */

#include "text_internal.h"
#include "uax14.h"

#include <math.h>
#include <string.h>

#define TXT_PARA_CACHE_CAP 128u
#define TXT_PARA_CP_INIT 256
#define TXT_PARA_LINES_INIT 16

typedef struct txt_para_entry {
    bool live;
    uint32_t hash;
    uint32_t last_used;
    char *utf8;
    size_t len;
    float size_px;
    float weight;
    bool italic;
    optics_text_family family;
    float scale;
    float max_width;
    float line_height;
    optics_text_align align;
    uint32_t max_lines;
    optics_text_overflow overflow;

    optics_text_line *lines;
    uint32_t line_count;
    optics_text_line_run *runs;
    uint32_t run_count;
    float width;
    float height;
    bool truncated;
} txt_para_entry;

typedef struct txt_para_cache {
    txt_para_entry entries[TXT_PARA_CACHE_CAP];
    uint32_t tick;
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
    if (!cp || !bo || !lb) {
        txt_free(t, cp, "para_cp");
        txt_free(t, bo, "para_bo");
        txt_free(t, lb, "para_lb");
        return false;
    }
    txt_free(t, t->para_cp_buf, "para_cp");
    txt_free(t, t->para_bo_buf, "para_bo");
    txt_free(t, t->para_lb_buf, "para_lb");
    t->para_cp_buf = cp;
    t->para_bo_buf = bo;
    t->para_lb_buf = lb;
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

static void para_entry_free(optics_text_ctx *t, txt_para_entry *e) {
    if (!e || !e->live)
        return;
    txt_free(t, e->utf8, "para_key");
    txt_free(t, e->lines, "para_val");
    txt_free(t, e->runs, "para_runs_val");
    *e = (txt_para_entry){};
}

void txt_paragraph_release_all(optics_text_ctx *t) {
    if (!t)
        return;
    txt_free(t, t->para_cp_buf, "para_cp");
    txt_free(t, t->para_bo_buf, "para_bo");
    txt_free(t, t->para_lb_buf, "para_lb");
    t->para_cp_buf = nullptr;
    t->para_bo_buf = nullptr;
    t->para_lb_buf = nullptr;
    t->para_cp_cap = 0;

    txt_free(t, t->para_line_buf, "para_lines");
    t->para_line_buf = nullptr;
    t->para_line_cap = 0;

    txt_free(t, t->para_run_buf, "para_runs");
    t->para_run_buf = nullptr;
    t->para_run_cap = 0;

    if (t->para_cache) {
        txt_para_cache *pc = (txt_para_cache *)t->para_cache;
        for (uint32_t i = 0; i < TXT_PARA_CACHE_CAP; i++)
            para_entry_free(t, &pc->entries[i]);
        txt_free(t, pc, "para_cache");
        t->para_cache = nullptr;
    }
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
                          const optics_text_paragraph_opts *po) {
    uint32_t h = 2166136261u;
    h = fnv1a_bytes(h, utf8, len);
    h = fnv1a_bytes(h, &st->size_px, sizeof st->size_px);
    h = fnv1a_bytes(h, &st->weight, sizeof st->weight);
    uint8_t it = st->italic ? 1u : 0u;
    h = fnv1a_bytes(h, &it, sizeof it);
    h = fnv1a_bytes(h, &st->family, sizeof st->family);
    h = fnv1a_bytes(h, &scale, sizeof scale);
    h = fnv1a_bytes(h, &po->max_width, sizeof po->max_width);
    h = fnv1a_bytes(h, &po->line_height, sizeof po->line_height);
    h = fnv1a_bytes(h, &po->align, sizeof po->align);
    h = fnv1a_bytes(h, &po->max_lines, sizeof po->max_lines);
    h = fnv1a_bytes(h, &po->overflow, sizeof po->overflow);
    return h;
}

static txt_para_entry *para_cache_lookup(txt_para_cache *pc, uint32_t hash, const char *utf8,
                                         size_t len, const optics_text_style *st, float scale,
                                         const optics_text_paragraph_opts *po) {
    if (!pc)
        return nullptr;
    for (uint32_t i = 0; i < TXT_PARA_CACHE_CAP; i++) {
        txt_para_entry *e = &pc->entries[i];
        if (!e->live || e->hash != hash || e->len != len)
            continue;
        if (e->size_px != st->size_px || e->weight != st->weight || e->italic != st->italic ||
            e->family != st->family || e->scale != scale || e->max_width != po->max_width ||
            e->line_height != po->line_height || e->align != po->align ||
            e->max_lines != po->max_lines || e->overflow != po->overflow)
            continue;
        if (len == 0 || memcmp(e->utf8, utf8, len) == 0) {
            e->last_used = ++pc->tick;
            return e;
        }
    }
    return nullptr;
}

static void para_cache_insert(optics_text_ctx *t, uint32_t hash, const char *utf8, size_t len,
                              const optics_text_style *st, float scale,
                              const optics_text_paragraph_opts *po, const optics_text_line *lines,
                              uint32_t line_count, const optics_text_line_run *runs,
                              uint32_t run_count, float width, float height, bool truncated) {
    if (!t->para_cache) {
        t->para_cache = txt_alloc(t, sizeof(txt_para_cache), "para_cache");
        if (!t->para_cache)
            return;
    }
    txt_para_cache *pc = (txt_para_cache *)t->para_cache;

    uint32_t victim = 0;
    uint32_t oldest = UINT32_MAX;
    for (uint32_t i = 0; i < TXT_PARA_CACHE_CAP; i++) {
        if (!pc->entries[i].live) {
            victim = i;
            break;
        }
        if (pc->entries[i].last_used < oldest) {
            oldest = pc->entries[i].last_used;
            victim = i;
        }
    }

    char *key_copy = txt_alloc(t, len > 0 ? len : 1, "para_key");
    optics_text_line *val_copy =
        line_count > 0 ? txt_alloc(t, (size_t)line_count * sizeof *val_copy, "para_val") : nullptr;
    optics_text_line_run *run_copy =
        run_count > 0 ? txt_alloc(t, (size_t)run_count * sizeof *run_copy, "para_runs_val")
                      : nullptr;
    if (!key_copy || (line_count > 0 && !val_copy) || (run_count > 0 && !run_copy)) {
        txt_free(t, key_copy, "para_key");
        txt_free(t, val_copy, "para_val");
        txt_free(t, run_copy, "para_runs_val");
        return;
    }
    if (len > 0)
        memcpy(key_copy, utf8, len);
    if (line_count > 0)
        memcpy(val_copy, lines, (size_t)line_count * sizeof *val_copy);
    if (run_count > 0)
        memcpy(run_copy, runs, (size_t)run_count * sizeof *run_copy);

    para_entry_free(t, &pc->entries[victim]);
    pc->entries[victim] = (txt_para_entry){
        .live = true,
        .hash = hash,
        .last_used = ++pc->tick,
        .utf8 = key_copy,
        .len = len,
        .size_px = st->size_px,
        .weight = st->weight,
        .italic = st->italic,
        .family = st->family,
        .scale = scale,
        .max_width = po->max_width,
        .line_height = po->line_height,
        .align = po->align,
        .max_lines = po->max_lines,
        .overflow = po->overflow,
        .lines = val_copy,
        .line_count = line_count,
        .runs = run_copy,
        .run_count = run_count,
        .width = width,
        .height = height,
        .truncated = truncated,
    };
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
    if (!isfinite(po->max_width) || !isfinite(po->line_height) || po->line_height < 0.0f)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (po->len > TXT_MAX_INPUT_BYTES)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;

    *out = (optics_text_paragraph){.lines = opts->lines, .runs = opts->runs};

    if (!po->utf8 || po->len == 0)
        return OPTICS_GFX_OK;

    const optics_text_style st = resolve_style(t, po->style);
    const float scale = t->scale > 0.0f ? t->scale : 1.0f;

    /* Cache lookup: O(1) steady-state zero-allocation path. */
    const uint32_t hash = para_hash(po->utf8, po->len, &st, scale, po);
    txt_para_entry *hit =
        para_cache_lookup((txt_para_cache *)t->para_cache, hash, po->utf8, po->len, &st, scale, po);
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

    /* Base vertical metrics from the primary face ("Ag"). */
    const optics_text_metrics ref_m =
        optics_text_measure(t, &(optics_text_measure_opts){.utf8 = "Ag", .len = 2, .style = &st});
    const float font_h = ref_m.height > 0.0f ? ref_m.height : st.size_px;
    const float font_base = ref_m.baseline > 0.0f ? ref_m.baseline : st.size_px * 0.8f;
    const float resolved_lh = po->line_height > 0.0f ? po->line_height : font_h;
    const float half_leading = (resolved_lh - font_h) * 0.5f;
    const float line_baseline = font_base + half_leading;

    const float ellipsis_w =
        (po->overflow == OPTICS_TEXT_OVERFLOW_ELLIPSIS && po->max_lines > 0 && po->max_width > 0.0f)
            ? optics_text_measure(
                  t, &(optics_text_measure_opts){.utf8 = "\xe2\x80\xa6", .len = 3, .style = &st})
                  .width
            : 0.0f;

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
            const optics_text_metrics rem_m =
                measure_span(t, po->utf8, rem_start_b, rem_end_b, &st);

            if (po->max_width > 0.0f && rem_m.width > po->max_width) {
                /* Largest codepoint prefix that fits, by bisection over the
                 * monotonic advance sum. Backend-independent (works with the
                 * monospace fallback too). */
                int fit = cur;
                int lo = cur;
                int hi = vis_end;
                while (lo <= hi) {
                    int mid = lo + (hi - lo) / 2;
                    if (mid > cur && measure_span(t, po->utf8, rem_start_b, bo[mid], &st).width <=
                                         po->max_width) {
                        fit = mid;
                        lo = mid + 1;
                    } else {
                        hi = mid - 1;
                    }
                }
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
                    const float budget =
                        po->max_width > ellipsis_w ? po->max_width - ellipsis_w : 0.0f;
                    while (line_end > cur &&
                           measure_span(t, po->utf8, bo[cur], bo[line_end], &st).width > budget)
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
            if (po->align == OPTICS_TEXT_ALIGN_JUSTIFY && po->max_width > 0.0f && !ellipsized &&
                !truncated && ((next_cur < vis_end) || (seg_next < ncp))) {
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
            const optics_text_metrics lm = measure_span(t, po->utf8, b0, b1, &st);
            const float lw =
                justified ? po->max_width : lm.width + (ellipsized ? ellipsis_w : 0.0f);
            if (lw > max_line_w)
                max_line_w = lw;

            float lx = 0.0f;
            if (po->max_width > 0.0f) {
                if (po->align == OPTICS_TEXT_ALIGN_CENTER)
                    lx = fmaxf((po->max_width - lw) * 0.5f, 0.0f);
                else if (po->align == OPTICS_TEXT_ALIGN_END)
                    lx = fmaxf(po->max_width - lw, 0.0f);
            }

            if (!para_lines_reserve(t, line_count + 1))
                return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
            t->para_line_buf[line_count++] = (optics_text_line){
                .byte_start = b0,
                .byte_end = b1,
                .x = lx,
                .y = y,
                .width = lw,
                .height = resolved_lh,
                .baseline = line_baseline,
                .ellipsized = ellipsized,
                .first_run = line_first_run,
                .run_count = line_runs,
            };
            y += resolved_lh;

            if (truncated)
                break;
            cur = next_cur;
        }

        /* An empty hard line (e.g. "a\n\nb") still occupies a line box. */
        if (empty_segment && !truncated) {
            if (!para_lines_reserve(t, line_count + 1))
                return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
            t->para_line_buf[line_count++] = (optics_text_line){
                .byte_start = bo[seg_start],
                .byte_end = bo[seg_start],
                .y = y,
                .height = resolved_lh,
                .baseline = line_baseline,
            };
            y += resolved_lh;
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

/* The stretch of `L` a caret query measures inside: the whole line, or on a
 * justified line the run that owns the position, so caret geometry matches
 * the per-run placement the renderer draws. Runs are contiguous in bytes;
 * the widened gap sits between one run's end and the next run's x. */
typedef struct para_span {
    size_t byte_start;
    size_t byte_end;
    float x;
} para_span;

static bool para_line_runs(const optics_text_paragraph *p, const optics_text_line *L) {
    return L->run_count > 0 && p->runs && (uint64_t)L->first_run + L->run_count <= p->run_count;
}

static para_span para_span_for_byte(const optics_text_paragraph *p, const optics_text_line *L,
                                    size_t byte) {
    para_span sp = {.byte_start = L->byte_start, .byte_end = L->byte_end, .x = L->x};
    if (!para_line_runs(p, L))
        return sp;
    const optics_text_line_run *r = &p->runs[L->first_run];
    uint32_t k = 0;
    while (k + 1 < L->run_count && r[k + 1].byte_start <= byte)
        ++k;
    return (para_span){.byte_start = r[k].byte_start, .byte_end = r[k].byte_end, .x = r[k].x};
}

static para_span para_span_for_x(const optics_text_paragraph *p, const optics_text_line *L,
                                 float local_x) {
    para_span sp = {.byte_start = L->byte_start, .byte_end = L->byte_end, .x = L->x};
    if (!para_line_runs(p, L))
        return sp;
    const optics_text_line_run *r = &p->runs[L->first_run];
    uint32_t k = 0;
    while (k + 1 < L->run_count && r[k + 1].x <= local_x)
        ++k;
    return (para_span){.byte_start = r[k].byte_start, .byte_end = r[k].byte_end, .x = r[k].x};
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

    const para_span sp = para_span_for_byte(p, L, opts->byte);
    size_t rel = 0;
    if (opts->byte >= sp.byte_end)
        rel = sp.byte_end - sp.byte_start;
    else if (opts->byte > sp.byte_start)
        rel = opts->byte - sp.byte_start;

    return sp.x + optics_text_x_for_byte(t, &(optics_text_x_for_byte_opts){
                                                .utf8 = opts->utf8 + sp.byte_start,
                                                .len = sp.byte_end - sp.byte_start,
                                                .byte = rel,
                                                .style = &p->style,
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

    const para_span sp = para_span_for_x(p, L, opts->local_x);
    return sp.byte_start + optics_text_byte_for_x(t, &(optics_text_byte_for_x_opts){
                                                         .utf8 = opts->utf8 + sp.byte_start,
                                                         .len = sp.byte_end - sp.byte_start,
                                                         .local_x = opts->local_x - sp.x,
                                                         .style = &p->style,
                                                     });
}
