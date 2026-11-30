/* flex.c — one-dimensional flexbox measure and arrange layout strategy (ADR-0028, ADR-0104). */

#include "../internal.h"

/* Breathing room between a scroll container's content and its scrollbar
 * chrome. The chrome hugs the trailing edge, so without this gap the thumb
 * sits flush against the content's last pixel and the column reads as
 * cramped; reserving one small step keeps the bar visually separate. */
#define OPTICS_UI_SCROLL_CHROME_GAP 4.0f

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
        if (c->place == OPTICS_UI_PLACE_ABS || c->flex_grow <= 0.0f)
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
            if (c->place == OPTICS_UI_PLACE_ABS || c->flex_grow <= 0.0f)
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

static void optics_ui__wrap_arrange(optics_ui_node *n, optics_gfx_rect inner) {
    float avail_w = inner.w;
    float row_gap = n->row_gap > 0.0f ? n->row_gap : n->gap;

    uint32_t total_items = 0;
    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        if (c->place != OPTICS_UI_PLACE_ABS)
            total_items++;
    }
    if (total_items == 0)
        return;

    float cur_y = inner.y;
    optics_ui_node *line_start = n->first_child;

    while (line_start) {
        while (line_start && line_start->place == OPTICS_UI_PLACE_ABS)
            line_start = line_start->next_sibling;
        if (!line_start)
            break;

        float line_w = 0.0f;
        float line_h = 0.0f;
        uint32_t line_count = 0;
        optics_ui_node *line_end = line_start;
        optics_ui_node *next_line_start = nullptr;

        for (optics_ui_node *c = line_start; c; c = c->next_sibling) {
            if (c->place == OPTICS_UI_PLACE_ABS)
                continue;
            float cw = (c->fixed_w > 0.0f) ? c->fixed_w : c->measured.x;
            cw = optics_ui__constrain_extent(cw, c->min_w, c->max_w);
            float ch = (c->fixed_h > 0.0f) ? c->fixed_h : c->measured.y;
            ch = optics_ui__constrain_extent(ch, c->min_h, c->max_h);

            float next_w = (line_count > 0) ? (line_w + n->gap + cw) : cw;
            if (line_count > 0 && avail_w > 0.0f && next_w > avail_w) {
                next_line_start = c;
                break;
            }

            line_w = next_w;
            if (ch > line_h)
                line_h = ch;
            line_end = c;
            line_count++;
        }

        float free_x = fmaxf(0.0f, avail_w - line_w);
        float line_x = inner.x + optics_ui__align_offset(n->align, free_x);

        for (optics_ui_node *c = line_start;; c = c->next_sibling) {
            if (c->place != OPTICS_UI_PLACE_ABS) {
                float cw = (c->fixed_w > 0.0f) ? c->fixed_w : c->measured.x;
                cw = optics_ui__constrain_extent(cw, c->min_w, c->max_w);
                float ch = (c->fixed_h > 0.0f) ? c->fixed_h : c->measured.y;
                ch = optics_ui__constrain_extent(ch, c->min_h, c->max_h);

                float cy = cur_y;
                if (n->cross == OPTICS_UI_CENTER) {
                    cy = cur_y + (line_h - ch) * 0.5f;
                } else if (n->cross == OPTICS_UI_END) {
                    cy = cur_y + line_h - ch;
                } else if (n->cross == OPTICS_UI_STRETCH && c->fixed_h <= 0.0f) {
                    ch = line_h;
                }

                optics_ui__arrange_node(c, (optics_gfx_rect){line_x, cy, cw, ch});
                line_x += cw + n->gap;
            }

            if (c == line_end)
                break;
        }

        cur_y += line_h + row_gap;
        line_start = next_line_start;
    }

    if (n->fixed_h <= 0.0f) {
        float pv = optics_ui__insets_v(n->pad);
        float total_h = (cur_y > inner.y) ? (cur_y - inner.y - row_gap + pv) : pv;
        n->final_rect.h = fmaxf(n->final_rect.h, total_h);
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
        if (c->place == OPTICS_UI_PLACE_ABS)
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
        if (c->place == OPTICS_UI_PLACE_ABS)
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
    if (n->wrap && n->axis == OPTICS_UI_ROW && n->fixed_w > 0.0f) {
        float ph = optics_ui__insets_h(n->pad);
        float pv = optics_ui__insets_v(n->pad);
        float avail = n->fixed_w - ph;
        float row_gap = n->row_gap > 0.0f ? n->row_gap : n->gap;
        float line_w = 0.0f, line_h = 0.0f, total_h = 0.0f, max_line_w = 0.0f;
        uint32_t cnt = 0;
        for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
            if (c->place == OPTICS_UI_PLACE_ABS)
                continue;
            float cw = (c->fixed_w > 0.0f) ? c->fixed_w : c->measured.x;
            cw = optics_ui__constrain_extent(cw, c->min_w, c->max_w);
            float ch = (c->fixed_h > 0.0f) ? c->fixed_h : c->measured.y;
            ch = optics_ui__constrain_extent(ch, c->min_h, c->max_h);

            float next_w = (cnt > 0) ? (line_w + n->gap + cw) : cw;
            if (cnt > 0 && avail > 0.0f && next_w > avail) {
                total_h += line_h + row_gap;
                if (line_w > max_line_w)
                    max_line_w = line_w;
                line_w = cw;
                line_h = ch;
                cnt = 1;
            } else {
                line_w = next_w;
                if (ch > line_h)
                    line_h = ch;
                cnt++;
            }
        }
        if (cnt > 0) {
            total_h += line_h;
            if (line_w > max_line_w)
                max_line_w = line_w;
        }
        return (optics_gfx_point){max_line_w + ph, total_h + pv};
    }

    float main = 0, cross = 0;
    uint32_t n_children = 0;
    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        if (c->place == OPTICS_UI_PLACE_ABS)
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
        if (view > 0.0f && main + pv > view) {
            if (n->axis == OPTICS_UI_COLUMN)
                m.x += n->ui->theme.scrollbar_width + OPTICS_UI_SCROLL_CHROME_GAP;
            else
                m.y += n->ui->theme.scrollbar_width + OPTICS_UI_SCROLL_CHROME_GAP;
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
        if (c->place == OPTICS_UI_PLACE_ABS)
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

    /* Reserve scrollbar width (plus a small gap) so content doesn't render
     * underneath the chrome nor touch it */
    if (n->is_scroll && ax == OPTICS_UI_COLUMN && base > inner_main) {
        n->scroll_gutter = n->ui->theme.scrollbar_width + OPTICS_UI_SCROLL_CHROME_GAP;
        inner.w -= n->scroll_gutter;
        if (inner.w < 0.0f)
            inner.w = 0.0f;
        inner_cross = inner.w;
    }

    float used_adjustment = 0;
    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        if (c->place == OPTICS_UI_PLACE_ABS)
            continue;
        used_adjustment += flex_adjustment(c, ax, grow_level, true);
        used_adjustment -= flex_adjustment(c, ax, shrink_level, false);
    }
    float remaining = fmaxf(0, free - used_adjustment);
    float gap = n->gap + (n->space_between && cnt > 1 ? remaining / (cnt - 1) : 0);
    float cursor = ((ax == OPTICS_UI_ROW) ? inner.x : inner.y) +
                   (n->space_between ? 0 : optics_ui__align_offset(n->align, remaining));
    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        if (c->place == OPTICS_UI_PLACE_ABS)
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
