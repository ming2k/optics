/* The Elements panel inspects the last presented geometry and the live tree. */
#include "../internal.h"
#include "../store/node.h"
#include "panels.h"
#include <optics/ui/patterns.h>
#include <stdio.h>

#define DT_TREE_MAX_DEPTH 32
#define DT_MIN_INSPECTOR_PX 140.0f

static const char *phase_name(optics_ui_node_phase phase) {
    switch (phase) {
    case OPTICS_UI_NODE_ENTERING:
        return "enter";
    case OPTICS_UI_NODE_STABLE:
        return "stable";
    case OPTICS_UI_NODE_LEAVING:
        return "leave";
    }
    return "?";
}

static const char *band_name(optics_ui_band band) {
    switch (band) {
    case OPTICS_UI_BAND_BASE:
        return "base";
    case OPTICS_UI_BAND_BACKDROP:
        return "backdrop";
    case OPTICS_UI_BAND_CHROME:
        return "chrome";
    case OPTICS_UI_BAND_POPUP:
        return "popup";
    case OPTICS_UI_BAND_MODAL:
        return "modal";
    case OPTICS_UI_BAND_TOOLTIP:
        return "tooltip";
    case OPTICS_UI_BAND_NOTIFY:
        return "notify";
    case OPTICS_UI_BAND_COUNT:
        break;
    }
    return "?";
}

/* What is on screen: the geometry of the last presented snapshot. DevTools
 * builds after the application, and every node the application re-declared
 * this frame has had its arranged rect reset until optics_ui_end lays it out,
 * so this frame's final_rect is zero for exactly the nodes worth inspecting. */
static optics_gfx_rect presented_box(const optics_ui_node *n) {
    return n->has_render_rect ? n->render_rect : n->final_rect;
}

static optics_gfx_rect presented_paint(const optics_ui_node *n) {
    return n->has_render_rect ? n->render_paint_rect : optics_ui_node_paint_rect(n);
}

static void format_node_tag(const optics_ui_node *n, char *buf, size_t cap) {
    optics_ui_semantics sem = {};
    const optics_ui_id id = optics_ui_node_id(n);
    if (optics_ui_node_semantics(n, &sem) && sem.role != OPTICS_UI_ROLE_NONE) {
        if (sem.name && sem.name[0]) {
            /* Cap the name on a code point boundary; the label ellipsizes the rest. */
            const size_t len = optics_ui__utf8_prefix(sem.name, strlen(sem.name), 60);
            snprintf(buf, cap, "%s \"%.*s\"", optics_ui__devtools_role_name(sem.role), (int)len,
                     sem.name);
            return;
        }
        snprintf(buf, cap, "%s #%06llx", optics_ui__devtools_role_name(sem.role),
                 (unsigned long long)(id & 0xffffffu));
        return;
    }
    const char *kind = n->is_scroll                        ? "scroll"
                       : optics_ui_node_child_count(n) > 0 ? "container"
                                                           : "node";
    snprintf(buf, cap, "%s #%06llx", kind, (unsigned long long)(id & 0xffffffu));
}

/* Logical px to two decimals without trailing zeros: 12, 10.5, 96.52. */
static const char *fmt_px(float v, char *buf, size_t cap) {
    int len = snprintf(buf, cap, "%.2f", (double)v);
    if (len <= 0 || (size_t)len >= cap)
        return buf;
    while (len > 0 && buf[len - 1] == '0')
        buf[--len] = '\0';
    if (len > 0 && buf[len - 1] == '.')
        buf[--len] = '\0';
    if (strcmp(buf, "-0") == 0)
        snprintf(buf, cap, "0");
    return buf;
}

static void dt_color_swatch(optics_ui *ui, const dt_palette *p, optics_gfx_color c,
                            const char *label) {
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 6.0f, .cross = OPTICS_UI_CENTER});
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .box = {.width = 12.0f, .height = 12.0f},
                                   .bg = c,
                                   .border = p->border,
                                   .border_width = 1.0f,
                                   .corner_radii = dt_radii(3.0f),
                               });
    optics_ui_close(ui);
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = label,
                            .size = 11.5f,
                            .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text}},
                        });
    optics_ui_close(ui);
}

/* ---- Collapsed-node set (everything else is expanded) -------------- */

static bool dt_is_collapsed(const optics_ui_devtools_state *st, optics_ui_id id) {
    for (uint32_t i = 0; i < st->collapsed_count; ++i) {
        if (st->collapsed[i] == id)
            return true;
    }
    return false;
}

static void dt_set_collapsed(optics_ui_devtools_state *st, optics_ui_id id, bool collapsed) {
    uint32_t at = st->collapsed_count;
    for (uint32_t i = 0; i < st->collapsed_count; ++i) {
        if (st->collapsed[i] == id)
            at = i;
    }
    const bool present = at < st->collapsed_count;
    if (collapsed == present)
        return;
    if (!collapsed || st->collapsed_count == OPTICS_UI_DEVTOOLS_MAX_COLLAPSED) {
        /* Remove `at`, or the oldest entry to make room. */
        const uint32_t drop = collapsed ? 0u : at;
        memmove(&st->collapsed[drop], &st->collapsed[drop + 1],
                (size_t)(st->collapsed_count - drop - 1u) * sizeof(st->collapsed[0]));
        st->collapsed_count--;
    }
    if (collapsed)
        st->collapsed[st->collapsed_count++] = id;
}

/* Re-expand every ancestor of `n` so the selection is always a visible row,
 * however it was chosen (tree, Pick, a jump from the Input panel). */
static void dt_reveal(optics_ui_devtools_state *st, optics_ui_node *n) {
    for (optics_ui_node *p = n ? optics_ui_node_parent(n) : nullptr; p;
         p = optics_ui_node_parent(p))
        dt_set_collapsed(st, optics_ui_node_id(p), false);
}

/* Forget collapsed ids whose node no longer exists, so dead entries never
 * crowd live ones out of the fixed-capacity set. */
static void dt_prune_collapsed(optics_ui *ui, optics_ui_devtools_state *st) {
    uint32_t kept = 0;
    for (uint32_t i = 0; i < st->collapsed_count; ++i) {
        if (optics_ui_find(ui, st->collapsed[i]))
            st->collapsed[kept++] = st->collapsed[i];
    }
    st->collapsed_count = kept;
}

/* ---- Panel 1: Elements (Tree + Structured Inspector) -------------- */

typedef struct dt_tree {
    optics_ui_tree_item items[OPTICS_UI_DEVTOOLS_MAX_ROWS];
    optics_ui_id ids[OPTICS_UI_DEVTOOLS_MAX_ROWS];
    char labels[OPTICS_UI_DEVTOOLS_MAX_ROWS][80];
    uint32_t count;
    bool truncated;
} dt_tree;

/* Pre-order walk of the live tree into tree-view rows, skipping the DevTools
 * subtree and the descendants of collapsed nodes. */
static void dt_tree_walk(dt_tree *t, const optics_ui_devtools_state *st, optics_ui_node *n,
                         uint32_t depth) {
    const optics_ui_id id = optics_ui_node_id(n);
    if (id == st->root_id)
        return;
    if (t->count == OPTICS_UI_DEVTOOLS_MAX_ROWS || depth > DT_TREE_MAX_DEPTH) {
        t->truncated = true;
        return;
    }
    const uint32_t i = t->count++;
    format_node_tag(n, t->labels[i], sizeof t->labels[i]);

    const bool has_children = optics_ui_node_first_child(n) != nullptr;
    const bool expanded = has_children && !dt_is_collapsed(st, id);
    t->ids[i] = id;
    t->items[i] = (optics_ui_tree_item){
        /* The live node id doubles as the row's stable identity: the Elements
         * tree is rebuilt pre-order every frame, so a positional key would move
         * hover, focus and the cursor onto a different node when a subtree
         * collapses. */
        .id = id,
        .label = t->labels[i],
        .depth = depth,
        .is_leaf = !has_children,
        .expanded = expanded,
        .selected = id == st->selected,
    };
    if (!expanded)
        return;
    for (optics_ui_node *c = optics_ui_node_first_child(n); c; c = optics_ui_node_next_sibling(c))
        dt_tree_walk(t, st, c, depth + 1);
}

/* Box model of the presented node: the arranged box, its padding ring and the
 * content box inside it, every edge labelled with its exact inset. */
static void emit_box_model(optics_ui *ui, const dt_palette *p, const optics_ui_node *n) {
    const optics_gfx_rect box = presented_box(n);
    const optics_gfx_rect paint = presented_paint(n);
    const optics_ui_insets pad = n->pad;
    char a[16], b[16], c[16], d[16], val[96];

    snprintf(val, sizeof val, "%s \xc3\x97 %s  at (%s, %s)", fmt_px(box.w, a, sizeof a),
             fmt_px(box.h, b, sizeof b), fmt_px(box.x, c, sizeof c), fmt_px(box.y, d, sizeof d));
    optics_ui__devtools_kv_row(ui, p, "Box", val);
    if (paint.w > 0.0f && paint.h > 0.0f)
        snprintf(val, sizeof val, "%s \xc3\x97 %s  at (%s, %s)", fmt_px(paint.w, a, sizeof a),
                 fmt_px(paint.h, b, sizeof b), fmt_px(paint.x, c, sizeof c),
                 fmt_px(paint.y, d, sizeof d));
    else
        snprintf(val, sizeof val, "nothing painted by this node");
    optics_ui__devtools_kv_row(ui, p, "Paint", val);

    const optics_ui_label_opts edge = {
        .size = 10.5f,
        .align = OPTICS_UI_CENTER,
        .box = {.width = 32.0f, .style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text}},
    };
    optics_ui_label_opts lo = edge;

    /* Padding ring. */
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .padding = optics_ui_insets_xy(6.0f, 4.0f),
                                   .gap = 2.0f,
                                   .cross = OPTICS_UI_STRETCH,
                                   .bg = p->green_soft,
                                   .border = p->green,
                                   .border_width = 1.0f,
                                   .corner_radii = dt_radii(5.0f),
                               });
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.cross = OPTICS_UI_CENTER});
    optics_ui_label(
        ui, &(optics_ui_label_opts){
                .text = "padding",
                .size = 10.5f,
                .box = {.width = 56.0f, .style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->green}},
            });
    lo.text = fmt_px(pad.top, a, sizeof a);
    lo.box.width = 0.0f;
    lo.box.flex = 1.0f;
    optics_ui_label(ui, &lo);
    optics_ui_spacer(ui, 56.0f);
    optics_ui_close(ui);

    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 4.0f, .cross = OPTICS_UI_CENTER});
    lo = edge;
    lo.text = fmt_px(pad.left, a, sizeof a);
    optics_ui_label(ui, &lo);
    /* Content box. */
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .box = {.flex = 1.0f},
                                   .padding = optics_ui_insets_xy(8.0f, 10.0f),
                                   .align = OPTICS_UI_CENTER,
                                   .cross = OPTICS_UI_CENTER,
                                   .bg = p->blue_soft,
                                   .border = p->blue,
                                   .border_width = 1.0f,
                                   .corner_radii = dt_radii(4.0f),
                               });
    snprintf(val, sizeof val, "%s \xc3\x97 %s",
             fmt_px(fmaxf(0.0f, box.w - pad.left - pad.right), a, sizeof a),
             fmt_px(fmaxf(0.0f, box.h - pad.top - pad.bottom), b, sizeof b));
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = val,
                            .size = 11.5f,
                            .weight = 600.0f,
                            .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text}},
                        });
    optics_ui_close(ui);
    lo.text = fmt_px(pad.right, a, sizeof a);
    optics_ui_label(ui, &lo);
    optics_ui_close(ui);

    lo = edge;
    lo.text = fmt_px(pad.bottom, a, sizeof a);
    lo.box.width = 0.0f;
    optics_ui_label(ui, &lo);
    optics_ui_close(ui);
}

static void emit_selected_details(optics_ui *ui, const dt_palette *p,
                                  optics_ui_devtools_state *st) {
    optics_ui_node *n = st->selected ? optics_ui_find(ui, st->selected) : nullptr;
    if (!n) {
        optics_ui__devtools_card_begin(ui, p, "dt_empty_sel");
        optics_ui_label(ui, &(optics_ui_label_opts){
                                .text = st->selected
                                            ? "Selected node is not live this frame."
                                            : "Select a node in the tree or click Pick to inspect.",
                                .size = 11.5f,
                                .wrap = true,
                                .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text_dim}},
                            });
        optics_ui_close(ui);
        return;
    }

    char val[128];
    char tag[80];

    /* Identity & topology. */
    optics_ui__devtools_card_begin(ui, p, "dt_node_meta");
    format_node_tag(n, tag, sizeof tag);
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = tag,
                            .size = 12.5f,
                            .weight = 600.0f,
                            .overflow = OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS,
                            .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text}},
                        });
    snprintf(val, sizeof val, "0x%016llx", (unsigned long long)st->selected);
    optics_ui__devtools_kv_row(ui, p, "Id", val);
    snprintf(val, sizeof val, "%s band, %s", band_name(optics_ui_node_band(n)),
             phase_name(optics_ui_node_phase_of(n)));
    optics_ui__devtools_kv_row(ui, p, "State", val);
    optics_ui_node *parent = optics_ui_node_parent(n);
    if (parent) {
        format_node_tag(parent, tag, sizeof tag);
        optics_ui__devtools_kv_row(ui, p, "Parent", tag);
    }
    snprintf(val, sizeof val, "%u", optics_ui_node_child_count(n));
    optics_ui__devtools_kv_row(ui, p, "Children", val);
    if (n->is_scroll) {
        char a[16], b[16];
        snprintf(val, sizeof val, "x %s, y %s", fmt_px(n->scroll_x, a, sizeof a),
                 fmt_px(n->scroll_y, b, sizeof b));
        optics_ui__devtools_kv_row(ui, p, "Scroll", val);
    }
    optics_ui_semantics sem = {};
    if (optics_ui_node_semantics(n, &sem)) {
        snprintf(val, sizeof val, "%s \"%s\"", optics_ui__devtools_role_name(sem.role),
                 sem.name ? sem.name : "(unnamed)");
        optics_ui__devtools_kv_row(ui, p, "A11y", val);
    }
    optics_ui_close(ui);

    /* Geometry. */
    optics_ui__devtools_card_begin(ui, p, "dt_node_box");
    optics_ui__devtools_section_header(ui, p, "BOX MODEL");
    emit_box_model(ui, p, n);
    optics_ui_close(ui);

    /* Resolved Style card with live Color Swatches. */
    optics_ui__devtools_card_begin(ui, p, "dt_node_style");
    optics_ui__devtools_section_header(ui, p, "RESOLVED STYLE");
    optics_ui_node_style_info si = {};
    if (optics_ui_node_style(n, &si)) {
        optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 12.0f, .cross = OPTICS_UI_CENTER});
        char bg_hex[32];
        snprintf(bg_hex, sizeof bg_hex, "bg #%08x", si.style.bg);
        dt_color_swatch(ui, p, si.style.bg, bg_hex);
        char fg_hex[32];
        snprintf(fg_hex, sizeof fg_hex, "fg #%08x", si.style.fg);
        dt_color_swatch(ui, p, si.style.fg, fg_hex);
        optics_ui_close(ui);

        if (si.text_size > 0.0f) {
            snprintf(val, sizeof val, "%.1f px  weight %.0f", (double)si.text_size,
                     (double)si.text_weight);
            optics_ui__devtools_kv_row(ui, p, "Typography", val);
        }
        snprintf(val, sizeof val, "pad %.0f  gap %.0f  r %.1f  bw %.1f", (double)si.style.padding,
                 (double)si.style.gap, (double)si.style.corner_radius,
                 (double)si.style.border_width);
        optics_ui__devtools_kv_row(ui, p, "Metrics", val);
    } else {
        optics_ui_label(ui,
                        &(optics_ui_label_opts){
                            .text = "Not a styled widget (or probing on next build).",
                            .size = 11.5f,
                            .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text_muted}},
                        });
    }
    optics_ui_close(ui);
}

void optics_ui__devtools_elements(optics_ui *ui, const dt_palette *p, optics_ui_devtools_state *st,
                                  optics_gfx_rect panel_rect, bool focus_selection) {
    optics_ui_node *root = optics_ui_root(ui);
    /* Per-frame scratch lives in the frame arena, like every other frame borrow. */
    dt_tree *tree = root ? optics_gfx_arena_alloc(&ui->arena, sizeof *tree) : nullptr;
    if (!tree) {
        if (root)
            optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ARENA);
        optics_ui_label(ui, &(optics_ui_label_opts){
                                .text = root ? "Frame arena exhausted." : "No live root node.",
                                .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text_dim}},
                            });
        return;
    }
    tree->count = 0;
    tree->truncated = false;

    dt_prune_collapsed(ui, st);
    optics_ui_node *selected = st->selected ? optics_ui_find(ui, st->selected) : nullptr;
    dt_reveal(st, selected);
    dt_tree_walk(tree, st, root, 0);

    /* Bottom dock splits side by side (tree | details); the tall docks stack. */
    const bool side_by_side = st->dock == OPTICS_UI_DEVTOOLS_DOCK_BOTTOM;
    const optics_ui_layout_opts split_box = {
        .box = {.id = "dt_elements", .flex = 1.0f},
        .cross = OPTICS_UI_STRETCH,
    };
    if (side_by_side)
        optics_ui_row_begin(ui, &split_box);
    else
        optics_ui_column_begin(ui, &split_box);

    /* The split's room is what this container was given last frame. */
    const optics_ui_node *split_node = optics_ui__open_container(ui);
    float room = side_by_side ? panel_rect.w - 20.0f : panel_rect.h - 120.0f;
    if (split_node && split_node->has_render_rect)
        room = side_by_side ? split_node->render_rect.w : split_node->render_rect.h;
    const float min_tree = 80.0f;
    const float max_tree = fmaxf(min_tree + 1.0f, room - DT_MIN_INSPECTOR_PX);
    float tree_extent = st->split_size > 0.0f ? st->split_size : room * 0.5f;
    tree_extent = fminf(fmaxf(tree_extent, min_tree), max_tree);

    /* Tree pane. */
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .box = side_by_side ? (optics_ui_box){.width = tree_extent}
                                                       : (optics_ui_box){.height = tree_extent},
                                   .padding = optics_ui_insets_all(4.0f),
                                   .cross = OPTICS_UI_STRETCH,
                                   .bg = p->well,
                                   .border = p->border,
                                   .border_width = 1.0f,
                                   .corner_radii = dt_radii(6.0f),
                               });
    if (optics_ui_scroll_begin(
            ui, &(optics_ui_scroll_opts){.box = {.id = "dt_tree_sc", .flex = 1.0f}})) {
        const optics_ui_tree_action act =
            optics_ui_tree_view(ui, &(optics_ui_tree_opts){
                                        .id = "dt_tree",
                                        .label = "Elements",
                                        .items = tree->items,
                                        .item_count = tree->count,
                                        .row_height = 22.0f,
                                        .indent_per_level = 14.0f,
                                        .focus_selected = focus_selection,
                                    });
        if (act.index < tree->count) {
            const optics_ui_id id = tree->ids[act.index];
            if (act.kind == OPTICS_UI_TREE_ACTION_SELECT) {
                st->selected = id;
            } else if (act.kind == OPTICS_UI_TREE_ACTION_TOGGLE) {
                const bool collapse = !tree->items[act.index].expanded;
                dt_set_collapsed(st, id, collapse);
                /* Collapsing over the selection moves it to the collapsed
                 * node (as Chrome does) instead of hiding the selected row. */
                if (collapse && selected && optics_ui_node_id(selected) != id &&
                    dt_is_inside(selected, id))
                    st->selected = id;
            }
        }
        if (tree->truncated) {
            optics_ui_label(
                ui, &(optics_ui_label_opts){
                        .text = "Tree truncated at the row or depth limit; collapse subtrees "
                                "to see the rest.",
                        .size = 10.5f,
                        .wrap = true,
                        .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text_muted}},
                    });
        }
        optics_ui_scroll_end(ui);
    }
    optics_ui_close(ui);

    if (optics_ui_split_handle(ui, "dt_split", &tree_extent,
                               &(optics_ui_split_opts){
                                   .axis = side_by_side ? OPTICS_UI_ROW : OPTICS_UI_COLUMN,
                                   .min_size = min_tree,
                                   .max_size = max_tree,
                                   .hit_expand = 4.0f,
                               })) {
        st->split_size = tree_extent;
    }

    /* Inspector pane. */
    if (optics_ui_scroll_begin(
            ui, &(optics_ui_scroll_opts){.box = {.id = "dt_detail_sc", .flex = 1.0f}})) {
        optics_ui_column_begin(ui,
                               &(optics_ui_layout_opts){.gap = 8.0f, .cross = OPTICS_UI_STRETCH});
        emit_selected_details(ui, p, st);
        optics_ui_close(ui);
        optics_ui_scroll_end(ui);
    }

    optics_ui_close(ui);
}
