/* paragraph.c — UAX#14 paragraph layout, per-line BiDi & caret mapping (ADR-0186).
 *
 * One line-breaking authority inside liboptics_text. Steady-state calls hit
 * the per-context paragraph cache and perform zero heap allocations; cold
 * calls reuse high-water scratch buffers released by optics_text_compact()
 * and txt_engine_shutdown().
 */
#include "paragraph_cache.h"
#include "text_internal.h"
#include "uax14.h"

#include <math.h>
#include <string.h>

#define TXT_PARA_CP_INIT 256
#define TXT_PARA_LINES_INIT 16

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
    float spacing;        /* between this piece and the preceding one */
    float width;
} txt_piece;

/* ------------------------------------------------------------------ */
/*  Scratch buffers                                                   */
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

    txt_para_cache_release(t);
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

/* Keep the paragraph em at joins, but use the resolved neighbours for the
 * spacing policy. Either side can require mono, and two proportional spans
 * can override a mono paragraph. */
static float spacing_px(optics_text_ctx *t, const char *utf8, size_t start, size_t end, size_t at,
                        const optics_text_style *base, optics_text_family left,
                        optics_text_family right) {
    if (at <= start || at >= end)
        return 0.0f;
    return optics_text_spacing(t, &(optics_text_spacing_opts){.utf8 = utf8 + start,
                                                              .len = end - start,
                                                              .byte = at - start,
                                                              .size_px = base->size_px,
                                                              .left_family = left,
                                                              .right_family = right});
}

/* A justified LTR slice is painted at its pen, half an automatic gap past
 * the insertion stop. Explicit spaces are already in the shaped advances. */
static float run_origin(optics_text_ctx *t, const char *utf8, size_t start, size_t end, size_t at,
                        const optics_text_style *st) {
    const float x = optics_text_x_for_byte(
        t, &(optics_text_x_for_byte_opts){
               .utf8 = utf8 + start, .len = end - start, .byte = at - start, .style = st});
    return x + 0.5f * spacing_px(t, utf8, start, end, at, st, st->family, st->family);
}

/* Advance of [start, end): each span's part measured in its own style. */
static float measure_range(optics_text_ctx *t, const char *utf8, const txt_span_rt *rs, uint32_t n,
                           size_t start, size_t end, const optics_text_style *st) {
    if (n == 1)
        return measure_span(t, utf8, start, end, &rs[0].st).width;
    float w = 0.0f;
    optics_text_family left = st->family;
    for (uint32_t i = 0; i < n && start < end; i++) {
        const size_t a = rs[i].b0 > start ? rs[i].b0 : start;
        const size_t b = rs[i].b1 < end ? rs[i].b1 : end;
        if (b > a) {
            w += spacing_px(t, utf8, start, end, a, st, left, rs[i].st.family);
            w += measure_span(t, utf8, a, b, &rs[i].st).width;
            left = rs[i].st.family;
        }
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

/* Both paths publish into caller storage using the current call's paint.
 * Buffer capacity limits what we copy, never what we cache. */
static void publish_geometry(const optics_text_paragraph_layout_opts *opts,
                             const txt_para_geometry *g, optics_text_paragraph *out) {
    out->line_count = g->line_count < opts->line_capacity ? g->line_count : opts->line_capacity;
    out->run_count = g->run_count < opts->run_capacity ? g->run_count : opts->run_capacity;
    if (out->line_count)
        memcpy(opts->lines, g->lines, (size_t)out->line_count * sizeof *g->lines);
    if (out->run_count)
        memcpy(opts->runs, g->runs, (size_t)out->run_count * sizeof *g->runs);
    out->total_lines = g->line_count;
    out->total_runs = g->run_count;
    out->width = g->width;
    out->height = g->height;
    out->truncated = g->truncated;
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
    const txt_para_key key = txt_para_cache_key(t, po, &st);
    const txt_para_geometry *hit = txt_para_cache_lookup(t, &key);
    if (hit) {
        out->style = st;
        publish_geometry(opts, hit, out);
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
            const float rem_w = measure_range(t, po->utf8, rs, nrs, rem_start_b, rem_end_b, &st);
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
                    if (mid > cur && measure_range(t, po->utf8, rs, nrs, rem_start_b, bo[mid],
                                                   &st) <= po->max_width) {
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
                           measure_range(t, po->utf8, rs, nrs, bo[cur], bo[line_end], &st) > budget)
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
                            const float natural_x =
                                run_origin(t, po->utf8, b0, b1, bo[run_start], &st);
                            t->para_run_buf[run_total++] =
                                (optics_text_line_run){.byte_start = bo[run_start],
                                                       .byte_end = bo[k + 1],
                                                       .x = natural_x + shift};
                            run_start = k + 1;
                            shift += per;
                        }
                        const float natural_x = run_origin(t, po->utf8, b0, b1, bo[run_start], &st);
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
                txt_piece *pc = t->para_piece_buf;
                bool ltr = true;
                for (uint32_t i = 0; i < npieces; i++) {
                    if (i && pc[i - 1].b1 == pc[i].b0 && !((pc[i - 1].level | pc[i].level) & 1))
                        pc[i].spacing =
                            spacing_px(t, po->utf8, b0, b1, pc[i].b0, &st,
                                       rs[pc[i - 1].span].st.family, rs[pc[i].span].st.family);
                    natural_w += pc[i].spacing;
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
                    x += pc[i].spacing;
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

    const txt_para_geometry geometry = {
        .lines = t->para_line_buf,
        .line_count = line_count,
        .runs = t->para_run_buf,
        .run_count = run_total,
        .width = max_line_w,
        .height = y,
        .truncated = truncated,
    };
    txt_para_cache_insert(t, &key, &geometry);
    publish_geometry(opts, &geometry, out);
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
    const optics_text_line_run *run;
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
        .byte_start = r->byte_start, .byte_end = r->byte_end, .x = r->x, .style = st, .run = r};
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

/* The neighbouring slices own half the automatic gap each. Use their
 * actual separation so any justification added there is shared too.
 * Logical neighbours reordered by BiDi do not share a visual edge. */
static float run_edge_shift(optics_text_ctx *t, const optics_text_paragraph *p,
                            const optics_text_line *line, const char *utf8, const para_span *sp,
                            size_t rel) {
    if (!sp->run || (rel && rel != sp->byte_end - sp->byte_start))
        return 0.0f;
    const optics_text_line_run *first = &p->runs[line->first_run];
    if ((!rel && sp->run == first) || (rel && sp->run + 1 == first + line->run_count))
        return 0.0f;
    const optics_text_line_run *left = rel ? sp->run : sp->run - 1;
    const optics_text_line_run *right = left + 1;
    if (left->byte_end != right->byte_start)
        return 0.0f;
    const para_span prev = rel ? *sp : para_span_of_run(t, p, left);
    const para_span next = rel ? para_span_of_run(t, p, right) : *sp;
    if (spacing_px(t, utf8, line->byte_start, line->byte_end, right->byte_start, &p->style,
                   prev.style.family, next.style.family) <= 0.0f)
        return 0.0f;
    const float width = measure_span(t, utf8, prev.byte_start, prev.byte_end, &prev.style).width;
    const float gap = fmaxf(0.0f, right->x - (prev.x + width));
    return rel ? gap * 0.5f : -gap * 0.5f;
}

static float span_x(optics_text_ctx *t, const char *utf8, const para_span *sp, size_t rel) {
    return sp->x + optics_text_x_for_byte(t, &(optics_text_x_for_byte_opts){
                                                 .utf8 = utf8 + sp->byte_start,
                                                 .len = sp->byte_end - sp->byte_start,
                                                 .byte = rel,
                                                 .style = &sp->style,
                                             });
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

    return span_x(t, opts->utf8, &sp, rel) + run_edge_shift(t, p, L, opts->utf8, &sp, rel);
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

    para_span sp = para_span_for_x(t, p, L, opts->local_x);
    const char *s = opts->utf8 + sp.byte_start;
    const size_t len = sp.byte_end - sp.byte_start;
    size_t hit = optics_text_byte_for_x(t, &(optics_text_byte_for_x_opts){
                                               .utf8 = s,
                                               .len = len,
                                               .local_x = opts->local_x - sp.x,
                                               .style = &sp.style,
                                           });
    /* Only the outer stops moved, and only outwards. An edge hit can
     * therefore switch only to its immediate neighbour in this slice. */
    const float shift = run_edge_shift(t, p, L, opts->utf8, &sp, hit);
    if (shift != 0.0f) {
        const float x = span_x(t, opts->utf8, &sp, hit) + shift;
        /* A justified gap can be wider than the following character.
         * Beyond its shared stop, compare against the right slice. */
        if (shift > 0.0f && opts->local_x > x) {
            sp = para_span_of_run(t, p, sp.run + 1);
            hit = 0;
        }
        const size_t other = optics_text_visual_move(
            t, &(optics_text_visual_move_opts){.utf8 = opts->utf8 + sp.byte_start,
                                               .len = sp.byte_end - sp.byte_start,
                                               .byte = hit,
                                               .forward = hit == 0,
                                               .style = &sp.style});
        const float y =
            span_x(t, opts->utf8, &sp, other) + run_edge_shift(t, p, L, opts->utf8, &sp, other);
        const float mid = (x + y) * 0.5f;
        if (y > x ? opts->local_x >= mid : opts->local_x < mid)
            return sp.byte_start + other;
    }
    return sp.byte_start + hit;
}
