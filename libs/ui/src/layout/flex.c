/* flex.c — one-dimensional flexbox measure and arrange layout strategy (ADR-0028, ADR-0104). */

#include "../internal.h"
#include "geometry.h"
#include "scroll.h"
#include "solve.h"

/* Axis projections: "main" follows the container axis, "cross" is perpendicular */
static inline float pt_main(optics_gfx_point p, optics_ui_axis a) {
    return a == OPTICS_UI_ROW ? p.x : p.y;
}
static inline float pt_cross(optics_gfx_point p, optics_ui_axis a) {
    return a == OPTICS_UI_ROW ? p.y : p.x;
}

static inline float node_min_main(const optics_ui_node *n, optics_ui_axis a) {
    return a == OPTICS_UI_ROW ? n->min_w : n->min_h;
}

static inline float node_max_main(const optics_ui_node *n, optics_ui_axis a) {
    return a == OPTICS_UI_ROW ? n->max_w : n->max_h;
}

static inline float node_min_cross(const optics_ui_node *n, optics_ui_axis a) {
    return a == OPTICS_UI_ROW ? n->min_h : n->min_w;
}

static inline float node_max_cross(const optics_ui_node *n, optics_ui_axis a) {
    return a == OPTICS_UI_ROW ? n->max_h : n->max_w;
}

/* ================================================================== */
/*  Water-filling bounded flex solver                                 */
/* ================================================================== */

static float flex_level(const optics_ui_node *parent, optics_ui_axis axis, float space, bool grow) {
    if (space <= 0.0f)
        return 0.0f;

    float total_weight = 0.0f;
    for (const optics_ui_node *c = parent->first_child; c; c = c->next_sibling) {
        if (c->place != OPTICS_UI_PLACE_FLOW || c->flex_grow <= 0.0f)
            continue;
        float base = pt_main(c->measured, axis);
        total_weight += grow ? c->flex_grow : base;
    }
    if (total_weight <= 0.0f)
        return 0.0f;

    float level = space / total_weight;
    for (uint32_t iteration = 0; iteration <= parent->child_count; iteration++) {
        float capped_space = 0.0f;
        float active_weight = 0.0f;
        for (const optics_ui_node *c = parent->first_child; c; c = c->next_sibling) {
            if (c->place != OPTICS_UI_PLACE_FLOW || c->flex_grow <= 0.0f)
                continue;
            float base = pt_main(c->measured, axis);
            float weight = grow ? c->flex_grow : base;
            if (weight <= 0.0f)
                continue;

            float capacity;
            if (grow) {
                float maximum = node_max_main(c, axis);
                capacity = maximum > 0.0f ? fmaxf(maximum - base, 0.0f) : INFINITY;
            } else {
                capacity = fmaxf(base - node_min_main(c, axis), 0.0f);
            }

            if (isfinite(capacity) && capacity / weight <= level) {
                capped_space += capacity;
            } else {
                active_weight += weight;
            }
        }

        if (active_weight <= 0.0f)
            return INFINITY;
        float next_level = fmaxf(space - capped_space, 0.0f) / active_weight;
        if (fabsf(next_level - level) <= 0.0001f)
            return next_level;
        level = next_level;
    }
    return level;
}

static float flex_adjustment(const optics_ui_node *n, optics_ui_axis axis, float level, bool grow) {
    if (n->flex_grow <= 0.0f || level <= 0.0f)
        return 0.0f;
    float base = pt_main(n->measured, axis);
    float weight = grow ? n->flex_grow : base;
    if (weight <= 0.0f)
        return 0.0f;

    float capacity;
    if (grow) {
        float maximum = node_max_main(n, axis);
        capacity = maximum > 0.0f ? fmaxf(maximum - base, 0.0f) : INFINITY;
    } else {
        capacity = fmaxf(base - node_min_main(n, axis), 0.0f);
    }
    return fminf(capacity, weight * level);
}

/* ================================================================== */
/*  Wrap (Flow) and Stack Layout Strategies (ADR-0105)                */
/* ================================================================== */

/* The first child that takes flow space; out-of-flow children are skipped (ADR-0060). */
static optics_ui_node *first_flow_child(const optics_ui_node *n) {
    optics_ui_node *c = n->first_child;
    while (c && c->place != OPTICS_UI_PLACE_FLOW)
        c = c->next_sibling;
    return c;
}

/* The width a wrap row breaks its lines at.
 *
 * A wrap row is the one box whose *height* depends on its *width*, but the
 * bottom-up measure pass runs before any width exists: the parent hands it out
 * later, in arrange. `fixed_w` and `max_w` are authored bounds; otherwise the
 * row breaks at the width it was last arranged at — this frame's previous solve
 * pass, else the previous frame — and solve.c re-solves until that is the width
 * the row actually gets, so the answer settles inside the frame. 0 means no
 * bound is known yet: the row is one unbounded line. */
static float wrap_avail_width(const optics_ui_node *n) {
    float avail = n->fixed_w;
    if (avail <= 0.0f)
        avail = n->final_rect.w > 0.0f ? n->final_rect.w : n->prev_rect.w;
    if (avail <= 0.0f)
        return 0.0f;
    return optics_ui__constrain_extent(avail, n->min_w, n->max_w);
}

/* The extent a child occupies in a wrap line: its authored size when there is
 * one, else what the measure pass resolved, clamped by its own bounds and (for
 * intrinsic/flexible children) the available wrap line width so oversized items
 * can ellipsize or reflow instead of overflowing the wrap container. */
static void wrap_child_extent(const optics_ui_node *c, float avail_w, float *out_w, float *out_h) {
    float w = (c->fixed_w > 0.0f) ? c->fixed_w : c->measured.x;
    float h = (c->fixed_h > 0.0f) ? c->fixed_h : c->measured.y;
    w = optics_ui__constrain_extent(w, c->min_w, c->max_w);
    h = optics_ui__constrain_extent(h, c->min_h, c->max_h);
    if (avail_w > 0.0f && c->fixed_w <= 0.0f && w > avail_w)
        w = c->min_w > avail_w ? c->min_w : avail_w;
    *out_w = w;
    *out_h = h;
}

/* One line of a wrap row: its first and last FLOW child (`end` inclusive), the
 * first child of the next line (`next`, nullptr on the last line), and the
 * line's extent. */
typedef struct wrap_line {
    optics_ui_node *start, *end, *next;
    float width, height;
    uint32_t count;
} wrap_line;

/* Break one line off the row at `start` for `avail_w` (<= 0 = unbounded).
 * A child that does not fit on a non-empty line starts the next one; a child
 * wider than `avail_w` keeps a line to itself rather than overflowing into its
 * neighbours' rows. The one place lines are decided: measure and arrange both
 * read the row's geometry from here, so they cannot drift apart. */
static wrap_line wrap_line_at(const optics_ui_node *n, optics_ui_node *start, float avail_w) {
    wrap_line line = {.start = start, .end = start};
    for (optics_ui_node *c = line.start; c; c = c->next_sibling) {
        if (c->place != OPTICS_UI_PLACE_FLOW)
            continue;
        float cw, ch;
        wrap_child_extent(c, avail_w, &cw, &ch);
        const float run_w = line.count > 0 ? line.width + n->gap + cw : cw;
        if (line.count > 0 && avail_w > 0.0f && run_w > avail_w) {
            line.next = c;
            break;
        }
        line.width = run_w;
        if (ch > line.height)
            line.height = ch;
        line.end = c;
        line.count++;
    }
    return line;
}

/* Wrapped extent of the row's content (padding excluded) at `avail_w`. */
typedef struct wrap_extent {
    float width;  /* widest line */
    float height; /* every line plus the gaps between them */
} wrap_extent;

static wrap_extent wrap_content_extent(const optics_ui_node *n, float avail_w) {
    const float row_gap = n->row_gap > 0.0f ? n->row_gap : n->gap;
    wrap_extent e = {};
    /* Accumulated in the same order wrap_arrange walks the lines, so the two
     * produce the same float, not merely formulas that agree. */
    for (optics_ui_node *start = first_flow_child(n); start;) {
        const wrap_line line = wrap_line_at(n, start, avail_w);
        e.height += line.height;
        if (line.next)
            e.height += row_gap;
        if (line.width > e.width)
            e.width = line.width;
        start = line.next;
    }
    return e;
}

static void optics_ui__wrap_arrange(optics_ui_node *n, optics_gfx_rect inner) {
    const float row_gap = n->row_gap > 0.0f ? n->row_gap : n->gap;
    const float pv = optics_ui__insets_v(n->pad);

    /* Accumulated exactly as wrap_content_extent does, so the height this row
     * settles on and the height the measure pass predicted are the same number
     * and cannot disagree by a rounding step. */
    float content_h = 0.0f;
    bool any_line = false;
    for (optics_ui_node *start = first_flow_child(n); start;) {
        const wrap_line line = wrap_line_at(n, start, inner.w);
        const float line_y = inner.y + content_h;
        any_line = true;

        const float free_x = fmaxf(0.0f, inner.w - line.width);
        float line_x = inner.x + optics_ui__align_offset(n->align, free_x);

        for (optics_ui_node *c = line.start;; c = c->next_sibling) {
            if (c->place == OPTICS_UI_PLACE_FLOW) {
                float cw, ch;
                wrap_child_extent(c, inner.w, &cw, &ch);
                float cy = line_y;
                if (n->cross == OPTICS_UI_CENTER) {
                    cy = line_y + (line.height - ch) * 0.5f;
                } else if (n->cross == OPTICS_UI_END) {
                    cy = line_y + line.height - ch;
                } else if (n->cross == OPTICS_UI_STRETCH && c->fixed_h <= 0.0f) {
                    ch = line.height;
                }
                optics_ui__arrange_node(c, (optics_gfx_rect){line_x, cy, cw, ch});
                line_x += cw + n->gap;
            }
            if (c == line.end)
                break;
        }

        content_h += line.height;
        start = line.next;
        if (start)
            content_h += row_gap; /* the gap above the next line */
    }

    if (n->fixed_h <= 0.0f && any_line) {
        const float need = content_h + pv;
        if (need > n->final_rect.h)
            n->final_rect.h = need;
        /* The measure pass sized this row from a width it did not have yet and
         * called it one line, so every sibling the parent placed after it sits
         * too high. solve.c re-solves the frame before anything paints instead
         * of leaving them overlapped for a frame. A parent that deliberately
         * gives the row less height than its content needs is not a measure
         * error: the re-solve cannot help, so it is not requested. */
        if (need > n->measured.y)
            n->ui->layout_retry = true;
    }

    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        if (c->place != OPTICS_UI_PLACE_ABS)
            continue;
        optics_ui__arrange_node(c, optics_ui__resolve_abs_rect(n->ui, c));
    }
}

optics_gfx_point optics_ui__stack_measure(optics_ui_node *n) {
    float max_w = 0.0f;
    float max_h = 0.0f;
    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        if (c->place != OPTICS_UI_PLACE_FLOW)
            continue;
        if (c->measured.x > max_w)
            max_w = c->measured.x;
        if (c->measured.y > max_h)
            max_h = c->measured.y;
    }
    return (optics_gfx_point){max_w + optics_ui__insets_h(n->pad),
                              max_h + optics_ui__insets_v(n->pad)};
}

void optics_ui__stack_arrange(optics_ui_node *n, optics_gfx_rect inner) {
    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        if (c->place != OPTICS_UI_PLACE_FLOW)
            continue;
        float cw = (c->fixed_w > 0.0f) ? c->fixed_w : c->measured.x;
        float ch = (c->fixed_h > 0.0f) ? c->fixed_h : c->measured.y;

        if (n->cross == OPTICS_UI_STRETCH && c->fixed_w <= 0.0f && !c->fit)
            cw = inner.w;
        if (n->cross == OPTICS_UI_STRETCH && c->fixed_h <= 0.0f && !c->fit)
            ch = inner.h;

        cw = optics_ui__constrain_extent(cw, c->min_w, c->max_w);
        ch = optics_ui__constrain_extent(ch, c->min_h, c->max_h);

        optics_ui_align h_align = (c->align != 0) ? c->align : n->align;
        optics_ui_align v_align = (c->cross != 0) ? c->cross : n->cross;

        float cx = inner.x + optics_ui__align_offset(h_align, inner.w - cw);
        float cy = inner.y + optics_ui__align_offset(v_align, inner.h - ch);

        optics_ui__arrange_node(c, (optics_gfx_rect){cx, cy, cw, ch});
    }

    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        if (c->place != OPTICS_UI_PLACE_ABS)
            continue;
        optics_ui__arrange_node(c, optics_ui__resolve_abs_rect(n->ui, c));
    }
}

/* ================================================================== */
/*  Public 1D Flex Strategy Entries                                   */
/* ================================================================== */

optics_gfx_point optics_ui__flex_measure(optics_ui_node *n) {
    /* A wrap row's height is its line count, which only exists once a width
     * does. Break at the width this row resolves to; with none known yet it is
     * one line, and solve.c re-solves after arrange has handed the width out. */
    if (n->wrap && n->axis == OPTICS_UI_ROW) {
        const float avail = wrap_avail_width(n);
        if (avail > 0.0f) {
            const float ph = optics_ui__insets_h(n->pad);
            const float pv = optics_ui__insets_v(n->pad);
            const wrap_extent e = wrap_content_extent(n, avail - ph);
            return (optics_gfx_point){e.width + ph, e.height + pv};
        }
    }

    float main = 0, cross = 0;
    uint32_t n_children = 0;
    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        if (c->place != OPTICS_UI_PLACE_FLOW)
            continue;
        optics_gfx_point cm = c->measured;
        main += pt_main(cm, n->axis);
        float cc = pt_cross(cm, n->axis);
        if (cc > cross)
            cross = cc;
        n_children++;
    }
    if (n_children > 1)
        main += n->gap * (float)(n_children - 1);
    float ph = optics_ui__insets_h(n->pad);
    float pv = optics_ui__insets_v(n->pad);
    optics_gfx_point m = (n->axis == OPTICS_UI_ROW) ? (optics_gfx_point){main + ph, cross + pv}
                                                    : (optics_gfx_point){cross + ph, main + pv};
    /* The chrome lives INSIDE the viewport: a scroll area whose content will
     * overflow reserves its gutter here as well as in arrange, so children
     * sized from intrinsic content are measured against the width they will
     * actually be given. Reserving it only at arrange time clips the last
     * few pixels of every intrinsically sized row (a trailing badge, a right
     * aligned value) under the thumb. */
    if (n->is_scroll) {
        float view = (n->axis == OPTICS_UI_COLUMN) ? n->fixed_h : n->fixed_w;
        float view_inner = view - ((n->axis == OPTICS_UI_COLUMN) ? pv : ph);
        if (view > 0.0f && optics_ui__scroll_overflows(main, view_inner)) {
            const float reserve = optics_ui__scrollbar_reserve(&n->ui->theme);
            if (n->axis == OPTICS_UI_COLUMN)
                m.x += fmaxf(0.0f, reserve - n->pad.right);
            else
                m.y += fmaxf(0.0f, reserve - n->pad.bottom);
        }
    }
    return m;
}

void optics_ui__flex_arrange(optics_ui_node *n, optics_gfx_rect inner) {
    if (n->wrap && n->axis == OPTICS_UI_ROW) {
        optics_ui__wrap_arrange(n, inner);
        return;
    }

    optics_ui_axis ax = n->axis;
    float inner_main = (ax == OPTICS_UI_ROW) ? inner.w : inner.h;
    float inner_cross = (ax == OPTICS_UI_ROW) ? inner.h : inner.w;

    float base = 0;
    uint32_t cnt = 0;
    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        if (c->place != OPTICS_UI_PLACE_FLOW)
            continue;
        base += pt_main(c->measured, ax);
        cnt++;
    }
    if (cnt > 1)
        base += n->gap * (float)(cnt - 1);
    float free = inner_main - base;
    float grow_space = free > 0 ? free : 0;
    float shrink_space = free < 0 ? -free : 0;
    float grow_level = flex_level(n, ax, grow_space, true);
    float shrink_level = flex_level(n, ax, shrink_space, false);

    /* Reserve trailing space for scrollbar + edge inset + content gap so
     * content never renders underneath or crowds the thumb. Trailing scroll
     * padding already counts toward this reservation. */
    if (n->is_scroll && ax == OPTICS_UI_COLUMN && optics_ui__scroll_overflows(base, inner_main)) {
        const float reserve = optics_ui__scrollbar_reserve(&n->ui->theme);
        n->scroll_gutter = reserve;
        inner.w -= fmaxf(0.0f, reserve - n->pad.right);
        if (inner.w < 0.0f)
            inner.w = 0.0f;
        inner_cross = inner.w;
    } else if (n->is_scroll) {
        n->scroll_gutter = 0.0f;
    }

    float used_adjustment = 0;
    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        if (c->place != OPTICS_UI_PLACE_FLOW)
            continue;
        used_adjustment += flex_adjustment(c, ax, grow_level, true);
        used_adjustment -= flex_adjustment(c, ax, shrink_level, false);
    }
    float remaining = fmaxf(0, free - used_adjustment);
    float gap = n->gap + (n->space_between && cnt > 1 ? remaining / (cnt - 1) : 0);
    float cursor = ((ax == OPTICS_UI_ROW) ? inner.x : inner.y) +
                   (n->space_between ? 0 : optics_ui__align_offset(n->align, remaining));
    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        if (c->place != OPTICS_UI_PLACE_FLOW)
            continue;
        float main_sz = pt_main(c->measured, ax);
        main_sz += flex_adjustment(c, ax, grow_level, true);
        main_sz -= flex_adjustment(c, ax, shrink_level, false);

        if (c->is_scroll && main_sz > inner_main)
            main_sz = inner_main;

        float cross_sz = (n->cross == OPTICS_UI_STRETCH && !c->fit &&
                          (ax == OPTICS_UI_ROW ? c->fixed_h : c->fixed_w) <= 0)
                             ? inner_cross
                             : pt_cross(c->measured, ax);
        cross_sz =
            optics_ui__constrain_extent(cross_sz, node_min_cross(c, ax), node_max_cross(c, ax));
        if (cross_sz > inner_cross && node_min_cross(c, ax) <= inner_cross)
            cross_sz = inner_cross;

        float cross_off = optics_ui__align_offset(n->cross, inner_cross - cross_sz);
        float cross_pos = ((ax == OPTICS_UI_ROW) ? inner.y : inner.x) + cross_off;

        optics_gfx_rect cr = (ax == OPTICS_UI_ROW)
                                 ? (optics_gfx_rect){cursor, cross_pos, main_sz, cross_sz}
                                 : (optics_gfx_rect){cross_pos, cursor, cross_sz, main_sz};
        optics_ui__arrange_node(c, cr);
        cursor += main_sz + gap;
    }

    /* Arrange ABS children (ADR-0060) */
    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        if (c->place != OPTICS_UI_PLACE_ABS)
            continue;
        optics_ui__arrange_node(c, optics_ui__resolve_abs_rect(n->ui, c));
    }
}
