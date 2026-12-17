/* solve.c — layout tree solver and lifecycle driver (ADR-0028, ADR-0104). */

#include "../internal.h"

/* ================================================================== */
/*  Pass 1: Measure (bottom-up traversal)                             */
/* ================================================================== */

static optics_gfx_point measure(optics_ui_node *n) {
    if (!n->is_container) {
        /* Leaf: explicit size hints win, else intrinsic measured size */
        optics_gfx_point m = n->measured;
        if (n->fixed_w > 0)
            m.x = n->fixed_w;
        if (n->fixed_h > 0)
            m.y = n->fixed_h;
        m.x = optics_ui__constrain_extent(m.x, n->min_w, n->max_w);
        m.y = optics_ui__constrain_extent(m.y, n->min_h, n->max_h);
        n->measured = m;
        return m;
    }

    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        measure(c);
    }

    /* Container measure delegated to layout strategy */
    optics_gfx_point m;
    if (n->is_grid)
        m = optics_ui__grid_measure(n);
    else if (n->is_stack)
        m = optics_ui__stack_measure(n);
    else
        m = optics_ui__flex_measure(n);
    if (n->fixed_w > 0)
        m.x = n->fixed_w;
    if (n->fixed_h > 0)
        m.y = n->fixed_h;
    m.x = optics_ui__constrain_extent(m.x, n->min_w, n->max_w);
    m.y = optics_ui__constrain_extent(m.y, n->min_h, n->max_h);
    n->measured = m;
    return m;
}

/* ================================================================== */
/*  Pass 2: Arrange (top-down traversal)                              */
/* ================================================================== */

/* Placement area for an ABS node: its place_bounds intersected with the
 * display, else the whole display (ADR-0060 item 3/5). */
static optics_gfx_rect resolve_place_area(const optics_ui *ui, const optics_ui_node *n) {
    float dw = ui->input.display_size.x;
    float dh = ui->input.display_size.y;
    optics_gfx_rect area = {0.0f, 0.0f, dw, dh};
    if (n->has_place_bounds) {
        float right = n->place_bounds.x + n->place_bounds.w;
        float bottom = n->place_bounds.y + n->place_bounds.h;
        area.x = fmaxf(0.0f, n->place_bounds.x);
        area.y = fmaxf(0.0f, n->place_bounds.y);
        right = dw > 0.0f ? fminf(dw, right) : right;
        bottom = dh > 0.0f ? fminf(dh, bottom) : bottom;
        area.w = fmaxf(0.0f, right - area.x);
        area.h = fmaxf(0.0f, bottom - area.y);
    }
    return area;
}

/* Resolve an ABS node's rect from its placement mode against the measured
 * size (ADR-0060): EXACT takes place_rect's top-left, ANCHORED drops below
 * the anchor and flips above on overflow, CENTERED centres on the area;
 * every mode clamps onto the placement area. */
optics_gfx_rect optics_ui__resolve_abs_rect(const optics_ui *ui, const optics_ui_node *n) {
    optics_gfx_rect area = resolve_place_area(ui, n);
    float w = n->measured.x;
    float h = n->measured.y;
    float x, y;
    switch (n->mode) {
    case OPTICS_UI_PLACE_CENTERED:
        x = area.x + ((area.w > w) ? (area.w - w) * 0.5f : 0.0f);
        y = area.y + ((area.h > h) ? (area.h - h) * 0.5f : 0.0f);
        break;
    case OPTICS_UI_PLACE_ANCHORED: {
        switch (n->place_align) {
        case OPTICS_UI_CENTER:
            x = n->place_rect.x + (n->place_rect.w - w) * 0.5f;
            break;
        case OPTICS_UI_END:
            x = n->place_rect.x + n->place_rect.w - w;
            break;
        case OPTICS_UI_START:
        default:
            x = n->place_rect.x;
            break;
        }
        y = n->place_rect.y + n->place_rect.h; /* below the anchor */
        float area_bottom = area.y + area.h;
        if (area.h > 0.0f && y + h > area_bottom) {
            float above = n->place_rect.y - h;
            if (above >= area.y)
                y = above; /* flip above anchor if it fits */
        }
        break;
    }
    case OPTICS_UI_PLACE_EXACT:
    default:
        x = n->place_rect.x;
        y = n->place_rect.y;
        break;
    }
    float area_right = area.x + area.w;
    float area_bottom = area.y + area.h;
    if (area.w > 0.0f && x + w > area_right)
        x = area_right - w;
    if (x < area.x)
        x = area.x;
    if (area.h > 0.0f && y + h > area_bottom)
        y = area_bottom - h;
    if (y < area.y)
        y = area.y;
    return (optics_gfx_rect){x, y, w, h};
}

void optics_ui__arrange_node(optics_ui_node *n, optics_gfx_rect rect) {
    n->final_rect = rect;

    if (!n->is_container || !n->first_child)
        return;

    optics_gfx_rect inner = {
        rect.x + n->pad.left,
        rect.y + n->pad.top,
        fmaxf(0.0f, rect.w - optics_ui__insets_h(n->pad)),
        fmaxf(0.0f, rect.h - optics_ui__insets_v(n->pad)),
    };
    if (n->is_scroll) {
        inner.x -= n->scroll_x;
        inner.y -= n->scroll_y;
    }

    /* Container arrange delegated to layout strategy */
    if (n->is_grid) {
        optics_ui__grid_arrange(n, inner);
    } else if (n->is_stack) {
        optics_ui__stack_arrange(n, inner);
    } else {
        optics_ui__flex_arrange(n, inner);
    }

    /* A split handle follows its preceding pane's solved edge. It shares the
     * ancestor clip and scroll offset of that pane. */
    const optics_ui_node *pane = nullptr;
    for (optics_ui_node *child = n->first_child; child; child = child->next_sibling) {
        if (child->place == OPTICS_UI_PLACE_FLOW) {
            pane = child;
        } else if (child->place == OPTICS_UI_PLACE_SPLIT) {
            child->final_rect = (optics_gfx_rect){};
            if (pane) {
                const optics_gfx_rect edge = pane->final_rect;
                const float w = child->measured.x;
                const float h = child->measured.y;
                child->final_rect =
                    child->axis == OPTICS_UI_ROW
                        ? (optics_gfx_rect){edge.x + edge.w - w * 0.5f, edge.y, w, edge.h}
                        : (optics_gfx_rect){edge.x, edge.y + edge.h - h * 0.5f, edge.w, h};
            }
        }
    }
}

/* ================================================================== */
/*  Scroll clamping (post-arrange)                                    */
/* ================================================================== */

static void shift_subtree(optics_ui_node *n, float dx, float dy) {
    n->final_rect.x += dx;
    n->final_rect.y += dy;
    n->prev_rect.x += dx;
    n->prev_rect.y += dy;
    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling)
        if (c->place != OPTICS_UI_PLACE_ABS)
            shift_subtree(c, dx, dy); /* ABS subtrees are placed, not scrolled (ADR-0060) */
}

static void scroll_clamp_node(optics_ui_node *n) {
    if (n->is_scroll && n->first_child) {
        /* Content extent is the union of the FLOW child rects, seeded from
         * the first flow child — not from the viewport corner. Seeding from
         * the viewport inflates the union whenever a large single-frame delta
         * flings every child past the viewport edge (an 800px wheel flick
         * reads as 800px of content) and the clamp then allows overshoot.
         * ABS children are placed outside the flow (ADR-0060) and never
         * count toward the scrollable content. */
        optics_ui_node *seed = nullptr;
        for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
            if (c->place == OPTICS_UI_PLACE_FLOW) {
                seed = c;
                break;
            }
        }
        float viewport_w = n->final_rect.w - optics_ui__insets_h(n->pad);
        float viewport_h = n->final_rect.h - optics_ui__insets_v(n->pad);
        float content_w = viewport_w;
        float content_h = viewport_h;
        if (seed) {
            float min_x = seed->final_rect.x;
            float min_y = seed->final_rect.y;
            float max_x = min_x + seed->final_rect.w;
            float max_y = min_y + seed->final_rect.h;
            for (optics_ui_node *c = seed->next_sibling; c; c = c->next_sibling) {
                if (c->place != OPTICS_UI_PLACE_FLOW)
                    continue;
                if (c->final_rect.x < min_x)
                    min_x = c->final_rect.x;
                if (c->final_rect.y < min_y)
                    min_y = c->final_rect.y;
                float right = c->final_rect.x + c->final_rect.w;
                float bottom = c->final_rect.y + c->final_rect.h;
                if (right > max_x)
                    max_x = right;
                if (bottom > max_y)
                    max_y = bottom;
            }
            float union_w = max_x - min_x;
            float union_h = max_y - min_y;
            if (union_w > content_w)
                content_w = union_w;
            if (union_h > content_h)
                content_h = union_h;
        }

        float max_scroll_x = fmaxf(0.0f, content_w - viewport_w);
        float max_scroll_y = fmaxf(0.0f, content_h - viewport_h);

        optics_ui_scroll_state *ss = (optics_ui_scroll_state *)optics_ui_node_state(
            n, sizeof(optics_ui_scroll_state), nullptr);

        float clamped_x = fmaxf(0.0f, fminf(n->scroll_x, max_scroll_x));
        float clamped_y = fmaxf(0.0f, fminf(n->scroll_y, max_scroll_y));
        if (ss && n->scroll_anchor_end) {
            /* An offset that differs from the last settled one was moved by
             * the user this frame (wheel, drag, scroll_to, focus reveal):
             * honour it. Otherwise a view resting at the end follows it. */
            const bool user_moved = n->scroll_y != ss->settled_y;
            if (!user_moved && !ss->end_detached)
                clamped_y = max_scroll_y;
            ss->end_detached = clamped_y < max_scroll_y - 0.5f;
        }

        float dx = n->scroll_x - clamped_x;
        float dy = n->scroll_y - clamped_y;
        if (dx != 0.0f || dy != 0.0f) {
            n->scroll_x = clamped_x;
            n->scroll_y = clamped_y;
            for (optics_ui_node *c = n->first_child; c; c = c->next_sibling)
                if (c->place != OPTICS_UI_PLACE_ABS)
                    shift_subtree(c, dx, dy);
        }

        /* Layout does not emit (ADR-0059): scrollbar chrome moved to the
         * post-layout finalize walk (skin/scrollbar.c), which reads these
         * solved rects and also persists the thumb geometry for next
         * frame's hit-testing. Only the clamped offsets — layout state —
         * are persisted here. */
        if (ss) {
            ss->offset_x = n->scroll_x;
            ss->offset_y = n->scroll_y;
            ss->settled_y = n->scroll_y;
        }
    }

    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling)
        scroll_clamp_node(c);
}

void optics_ui__scroll_clamp(optics_ui *ui) {
    if (ui->root)
        scroll_clamp_node(ui->root);
}

/* ================================================================== */
/*  Public Solver Entry Point                                         */
/* ================================================================== */

/* A wrap row breaks its lines at a width only arrange knows, and its height is
 * what its parent's main axis is distributed by — a width-dependent height in a
 * bottom-up measure pass. Rather than guess across frames (siblings would sit
 * one frame too high), solve re-runs measure+arrange until no wrap row needs
 * more room than it was given. One extra pass settles it; the cap only bounds
 * pathological feedback (a wrap row inside a scroll area whose gutter appears
 * because the row got taller, then changes the wrap width again). */
#define OPTICS_UI_LAYOUT_PASSES 4

void optics_ui__layout_solve(optics_ui *ui) {
    if (!ui->root)
        return;
    OPTICS_GFX_PROFILE_ZONE(z, "ui.layout_solve");
    for (uint32_t pass = 0; pass < OPTICS_UI_LAYOUT_PASSES; pass++) {
        ui->layout_retry = false;
        (void)measure(ui->root);
        optics_gfx_rect display = {0, 0, ui->input.display_size.x, ui->input.display_size.y};
        if (display.w <= 0)
            display.w = ui->root->measured.x;
        if (display.h <= 0)
            display.h = ui->root->measured.y;
#if OPTICS_DEVTOOLS_ENABLED
        const float inset_x = ui->root_inset.left + ui->root_inset.right;
        const float inset_y = ui->root_inset.top + ui->root_inset.bottom;
        if (inset_x > 0.0f || inset_y > 0.0f) {
            display.x += ui->root_inset.left;
            display.y += ui->root_inset.top;
            display.w = display.w > inset_x ? display.w - inset_x : 0.0f;
            display.h = display.h > inset_y ? display.h - inset_y : 0.0f;
        }
#endif
        optics_ui__arrange_node(ui->root, display);
        if (!ui->layout_retry)
            break;
    }
    optics_ui__scroll_clamp(ui);
    OPTICS_GFX_PROFILE_ZONE_END(z);
}
