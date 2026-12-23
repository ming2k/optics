/* devtools.c — runtime in-process DevTools (ADR-0195).
 *
 * Dockable, resizable, theme-adaptive developer workstation built from
 * ordinary optics_ui primitives:
 *   - DOCK_RIGHT (default) and DOCK_BOTTOM reserve ui->root_inset so the
 *     application reflows without occlusion;
 *   - DOCK_OVERLAY floats over the right edge with an analytic drop shadow
 *     when exact application dimensions must be preserved;
 *   - Visual overlays (Selection box/paint, Layout bounds, Damage rects) are
 *     emitted outside the UI node tree (into the snapshot display list after
 *     optics_ui_end or via optics_ui_devtools_paint_overlay) for zero damage
 *     perturbation and ADR-0124 thread safety.
 *
 * Never binds or checks any toggle shortcut (host / app shell owns activation).
 */

#include "../internal.h"
#include <optics/ui/devtools.h>
#include <optics/ui/patterns.h>

#include <stdio.h>
#include <string.h>

#define DT_DEFAULT_SIDE_WIDTH 420.0f
#define DT_DEFAULT_BOTTOM_HEIGHT 280.0f
#define DT_MIN_SIDE_WIDTH 280.0f
#define DT_MIN_BOTTOM_HEIGHT 180.0f
#define DT_RESIZE_HIT_PX 6.0f
#define DT_TREE_MAX_DEPTH 32
#define DT_MIN_INSPECTOR_PX 140.0f

static inline optics_gfx_corner_radii dt_radii(float r) {
    return optics_gfx_corner_radii_all(r, r, r, r);
}

/* ---- Theme-adaptive palette --------------------------------------- */

typedef struct dt_palette {
    optics_gfx_color surface;
    optics_gfx_color header;
    optics_gfx_color card;
    optics_gfx_color well;
    optics_gfx_color border;
    optics_gfx_color text;
    optics_gfx_color text_dim;
    optics_gfx_color text_muted;
    optics_gfx_color blue;
    optics_gfx_color blue_soft;
    optics_gfx_color cyan;
    optics_gfx_color amber;
    optics_gfx_color amber_soft;
    optics_gfx_color green;
    optics_gfx_color green_soft;
    optics_gfx_color red;
} dt_palette;

static dt_palette dt_palette_for(const optics_ui_theme *th) {
    /* Infer dark vs light polarity from the host theme background luminance. */
    const uint32_t r = (th->color_bg >> 16) & 0xffu;
    const uint32_t g = (th->color_bg >> 8) & 0xffu;
    const uint32_t b = th->color_bg & 0xffu;
    const bool dark = (r * 299u + g * 587u + b * 114u) < 128000u;

    if (dark) {
        return (dt_palette){
            .surface = optics_gfx_color_rgba(0x13, 0x16, 0x1d, 0xff),
            .header = optics_gfx_color_rgba(0x19, 0x1d, 0x26, 0xff),
            .card = optics_gfx_color_rgba(0x1a, 0x1e, 0x28, 0xff),
            .well = optics_gfx_color_rgba(0x10, 0x13, 0x19, 0xff),
            .border = optics_gfx_color_rgba(0x2a, 0x30, 0x40, 0xff),
            .text = optics_gfx_color_rgba(0xe6, 0xea, 0xf2, 0xff),
            .text_dim = optics_gfx_color_rgba(0x9a, 0xa4, 0xb8, 0xff),
            .text_muted = optics_gfx_color_rgba(0x6c, 0x76, 0x8c, 0xff),
            .blue = optics_gfx_color_rgba(0x3b, 0x82, 0xf6, 0xff),
            .blue_soft = optics_gfx_color_rgba(0x3b, 0x82, 0xf6, 0x2a),
            .cyan = optics_gfx_color_rgba(0x38, 0xbd, 0xf8, 0xff),
            .amber = optics_gfx_color_rgba(0xf5, 0x9e, 0x0b, 0xff),
            .amber_soft = optics_gfx_color_rgba(0xf5, 0x9e, 0x0b, 0x22),
            .green = optics_gfx_color_rgba(0x10, 0xb9, 0x81, 0xff),
            .green_soft = optics_gfx_color_rgba(0x10, 0xb9, 0x81, 0x22),
            .red = optics_gfx_color_rgba(0xef, 0x44, 0x44, 0xff),
        };
    }
    return (dt_palette){
        .surface = optics_gfx_color_rgba(0xf6, 0xf7, 0xfa, 0xff),
        .header = optics_gfx_color_rgba(0xff, 0xff, 0xff, 0xff),
        .card = optics_gfx_color_rgba(0xff, 0xff, 0xff, 0xff),
        .well = optics_gfx_color_rgba(0xee, 0xf1, 0xf6, 0xff),
        .border = optics_gfx_color_rgba(0xd9, 0xdf, 0xea, 0xff),
        .text = optics_gfx_color_rgba(0x16, 0x1b, 0x26, 0xff),
        .text_dim = optics_gfx_color_rgba(0x4b, 0x55, 0x68, 0xff),
        .text_muted = optics_gfx_color_rgba(0x76, 0x81, 0x96, 0xff),
        .blue = optics_gfx_color_rgba(0x25, 0x63, 0xeb, 0xff),
        .blue_soft = optics_gfx_color_rgba(0x25, 0x63, 0xeb, 0x1c),
        .cyan = optics_gfx_color_rgba(0x02, 0x84, 0xc7, 0xff),
        .amber = optics_gfx_color_rgba(0xd9, 0x77, 0x06, 0xff),
        .amber_soft = optics_gfx_color_rgba(0xd9, 0x77, 0x06, 0x18),
        .green = optics_gfx_color_rgba(0x05, 0x96, 0x69, 0xff),
        .green_soft = optics_gfx_color_rgba(0x05, 0x96, 0x69, 0x1c),
        .red = optics_gfx_color_rgba(0xdc, 0x26, 0x26, 0xff),
    };
}

/* ---- Vocabulary helpers ------------------------------------------- */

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

static const char *role_name(optics_ui_role role) {
    switch (role) {
    case OPTICS_UI_ROLE_NONE:
        return "node";
    case OPTICS_UI_ROLE_GROUP:
        return "group";
    case OPTICS_UI_ROLE_LABEL:
        return "label";
    case OPTICS_UI_ROLE_BUTTON:
        return "button";
    case OPTICS_UI_ROLE_CHECKBOX:
        return "checkbox";
    case OPTICS_UI_ROLE_SLIDER:
        return "slider";
    case OPTICS_UI_ROLE_DISCLOSURE:
        return "disclosure";
    case OPTICS_UI_ROLE_SCROLLAREA:
        return "scroll";
    case OPTICS_UI_ROLE_TEXTFIELD:
        return "textfield";
    case OPTICS_UI_ROLE_TEXTAREA:
        return "textarea";
    case OPTICS_UI_ROLE_MENU:
        return "menu";
    case OPTICS_UI_ROLE_RADIO:
        return "radio";
    case OPTICS_UI_ROLE_DIALOG:
        return "dialog";
    case OPTICS_UI_ROLE_PROGRESS:
        return "progress";
    case OPTICS_UI_ROLE_TABLE:
        return "table";
    case OPTICS_UI_ROLE_ROW:
        return "row";
    case OPTICS_UI_ROLE_MENUITEM:
        return "menuitem";
    case OPTICS_UI_ROLE_LINK:
        return "link";
    case OPTICS_UI_ROLE_COLUMN_HEADER:
        return "columnheader";
    case OPTICS_UI_ROLE_TREE:
        return "tree";
    case OPTICS_UI_ROLE_TREEITEM:
        return "treeitem";
    }
    return "node";
}

static const char *key_name(int key, char *buf, size_t cap) {
    switch (key) {
    case OPTICS_UI_KEY_ESCAPE:
        return "Esc";
    case OPTICS_UI_KEY_TAB:
        return "Tab";
    case OPTICS_UI_KEY_RETURN:
        return "Return";
    case OPTICS_UI_KEY_BACKSPACE:
        return "Backspace";
    case OPTICS_UI_KEY_DELETE:
        return "Delete";
    case OPTICS_UI_KEY_LEFT:
        return "Left";
    case OPTICS_UI_KEY_RIGHT:
        return "Right";
    case OPTICS_UI_KEY_HOME:
        return "Home";
    case OPTICS_UI_KEY_END:
        return "End";
    case OPTICS_UI_KEY_UP:
        return "Up";
    case OPTICS_UI_KEY_DOWN:
        return "Down";
    default:
        if (key >= OPTICS_UI_KEY_F1 && key <= OPTICS_UI_KEY_F12) {
            snprintf(buf, cap, "F%d", key - OPTICS_UI_KEY_F1 + 1);
            return buf;
        }
        if (key >= 0x20 && key <= 0x7e) {
            snprintf(buf, cap, "%c", (char)key);
            return buf;
        }
        snprintf(buf, cap, "#%d", key);
        return buf;
    }
}

static const char *dock_label(optics_ui_devtools_dock dock) {
    switch (dock) {
    case OPTICS_UI_DEVTOOLS_DOCK_RIGHT:
        return "Right";
    case OPTICS_UI_DEVTOOLS_DOCK_BOTTOM:
        return "Bottom";
    case OPTICS_UI_DEVTOOLS_DOCK_OVERLAY:
        return "Float";
    case OPTICS_UI_DEVTOOLS_DOCK_COUNT:
        break;
    }
    return "Right";
}

static bool is_inside(optics_ui_node *node, optics_ui_id ancestor) {
    if (!ancestor)
        return false;
    for (optics_ui_node *n = node; n; n = optics_ui_node_parent(n)) {
        if (optics_ui_node_id(n) == ancestor)
            return true;
    }
    return false;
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
            snprintf(buf, cap, "%s \"%.*s\"", role_name(sem.role), (int)len, sem.name);
            return;
        }
        snprintf(buf, cap, "%s #%06llx", role_name(sem.role), (unsigned long long)(id & 0xffffffu));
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

/* ---- Micro UI building blocks ------------------------------------- */

static void dt_section_header(optics_ui *ui, const dt_palette *p, const char *title) {
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = title,
                            .size = 10.5f,
                            .weight = 700.0f,
                            .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text_muted}},
                        });
}

static void dt_card_begin(optics_ui *ui, const dt_palette *p, const char *id) {
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .box = {.id = id},
                                   .padding = optics_ui_insets_all(10.0f),
                                   .gap = 6.0f,
                                   .cross = OPTICS_UI_STRETCH,
                                   .bg = p->card,
                                   .border = p->border,
                                   .border_width = 1.0f,
                                   .corner_radii = dt_radii(6.0f),
                               });
}

static void dt_kv_row(optics_ui *ui, const dt_palette *p, const char *key, const char *val) {
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 8.0f, .cross = OPTICS_UI_CENTER});
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = key,
                            .size = 11.5f,
                            .box = {.width = 76.0f,
                                    .style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text_muted}},
                        });
    optics_ui_label(
        ui, &(optics_ui_label_opts){
                .text = val,
                .size = 11.5f,
                .overflow = OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS,
                .box = {.flex = 1.0f, .style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text}},
            });
    optics_ui_close(ui);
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

static void dt_kpi_tile(optics_ui *ui, const dt_palette *p, const char *label, const char *value) {
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .box = {.flex = 1.0f},
                                   .padding = optics_ui_insets_xy(8.0f, 6.0f),
                                   .gap = 2.0f,
                                   .cross = OPTICS_UI_STRETCH,
                                   .bg = p->well,
                                   .border = p->border,
                                   .border_width = 1.0f,
                                   .corner_radii = dt_radii(5.0f),
                               });
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = label,
                            .size = 10.5f,
                            .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text_muted}},
                        });
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = value,
                            .size = 13.0f,
                            .weight = 600.0f,
                            .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text}},
                        });
    optics_ui_close(ui);
}

static void record_frame_traces(optics_ui *ui, optics_ui_devtools_state *st,
                                const optics_ui_devtools_metrics *m) {
    if (m && m->cpu_frame_ms > 0.0f) {
        st->cpu_history[st->cpu_history_head] = m->cpu_frame_ms;
        st->cpu_history_head = (st->cpu_history_head + 1u) % OPTICS_UI_DEVTOOLS_HISTORY_LEN;
        if (st->cpu_history_count < OPTICS_UI_DEVTOOLS_HISTORY_LEN)
            st->cpu_history_count++;
    }
    for (uint32_t i = 0; i < ui->input.key_count; ++i) {
        const optics_ui_key_event *ev = &ui->input.keys[i];
        if (!ev->pressed)
            continue;
        st->key_trace[st->key_trace_head] = (optics_ui_devtools_key_trace){
            .key = ev->key,
            .mods = ui->input.mods,
            .generation = ui->generation,
            .repeat = ev->repeat,
        };
        st->key_trace_head = (st->key_trace_head + 1u) % OPTICS_UI_DEVTOOLS_KEY_TRACE_LEN;
        if (st->key_trace_count < OPTICS_UI_DEVTOOLS_KEY_TRACE_LEN)
            st->key_trace_count++;
    }
    if (m && m->damage) {
        uint32_t keep = m->damage_count < OPTICS_UI_DAMAGE_RECTS_CAPACITY
                            ? m->damage_count
                            : OPTICS_UI_DAMAGE_RECTS_CAPACITY;
        if (keep > 0)
            memcpy(st->last_damage, m->damage, (size_t)keep * sizeof(m->damage[0]));
        st->last_damage_count = keep;
    }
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
    dt_kv_row(ui, p, "Box", val);
    if (paint.w > 0.0f && paint.h > 0.0f)
        snprintf(val, sizeof val, "%s \xc3\x97 %s  at (%s, %s)", fmt_px(paint.w, a, sizeof a),
                 fmt_px(paint.h, b, sizeof b), fmt_px(paint.x, c, sizeof c),
                 fmt_px(paint.y, d, sizeof d));
    else
        snprintf(val, sizeof val, "nothing painted by this node");
    dt_kv_row(ui, p, "Paint", val);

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
        dt_card_begin(ui, p, "dt_empty_sel");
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
    dt_card_begin(ui, p, "dt_node_meta");
    format_node_tag(n, tag, sizeof tag);
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = tag,
                            .size = 12.5f,
                            .weight = 600.0f,
                            .overflow = OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS,
                            .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text}},
                        });
    snprintf(val, sizeof val, "0x%016llx", (unsigned long long)st->selected);
    dt_kv_row(ui, p, "Id", val);
    snprintf(val, sizeof val, "%s band, %s", band_name(optics_ui_node_band(n)),
             phase_name(optics_ui_node_phase_of(n)));
    dt_kv_row(ui, p, "State", val);
    optics_ui_node *parent = optics_ui_node_parent(n);
    if (parent) {
        format_node_tag(parent, tag, sizeof tag);
        dt_kv_row(ui, p, "Parent", tag);
    }
    snprintf(val, sizeof val, "%u", optics_ui_node_child_count(n));
    dt_kv_row(ui, p, "Children", val);
    if (n->is_scroll) {
        char a[16], b[16];
        snprintf(val, sizeof val, "x %s, y %s", fmt_px(n->scroll_x, a, sizeof a),
                 fmt_px(n->scroll_y, b, sizeof b));
        dt_kv_row(ui, p, "Scroll", val);
    }
    optics_ui_semantics sem = {};
    if (optics_ui_node_semantics(n, &sem)) {
        snprintf(val, sizeof val, "%s \"%s\"", role_name(sem.role),
                 sem.name ? sem.name : "(unnamed)");
        dt_kv_row(ui, p, "A11y", val);
    }
    optics_ui_close(ui);

    /* Geometry. */
    dt_card_begin(ui, p, "dt_node_box");
    dt_section_header(ui, p, "BOX MODEL");
    emit_box_model(ui, p, n);
    optics_ui_close(ui);

    /* Resolved Style card with live Color Swatches. */
    dt_card_begin(ui, p, "dt_node_style");
    dt_section_header(ui, p, "RESOLVED STYLE");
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
            dt_kv_row(ui, p, "Typography", val);
        }
        snprintf(val, sizeof val, "pad %.0f  gap %.0f  r %.1f  bw %.1f", (double)si.style.padding,
                 (double)si.style.gap, (double)si.style.corner_radius,
                 (double)si.style.border_width);
        dt_kv_row(ui, p, "Metrics", val);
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

static void panel_elements(optics_ui *ui, const dt_palette *p, optics_ui_devtools_state *st,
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
                    is_inside(selected, id))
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

/* ---- Panel 2: Rendering ------------------------------------------- */

static void emit_overlay_toggle(optics_ui *ui, const dt_palette *p, optics_gfx_color dot,
                                const char *label, optics_ui_devtools_state *st, uint32_t bit) {
    bool enabled = (st->overlays & bit) != 0;
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 8.0f, .cross = OPTICS_UI_CENTER});
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .box = {.width = 10.0f, .height = 10.0f},
                                   .bg = dot,
                                   .border = p->border,
                                   .border_width = 1.0f,
                                   .corner_radii = dt_radii(5.0f),
                               });
    optics_ui_close(ui);
    if (optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.label = label, .value = &enabled})
            .changed) {
        if (enabled)
            st->overlays |= bit;
        else
            st->overlays &= ~bit;
    }
    optics_ui_close(ui);
}

static void panel_rendering(optics_ui *ui, const dt_palette *p, optics_ui_devtools_state *st,
                            const optics_ui_devtools_metrics *m) {
    if (!optics_ui_scroll_begin(
            ui, &(optics_ui_scroll_opts){.box = {.id = "dt_render_sc", .flex = 1.0f}}))
        return;

    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.gap = 8.0f, .cross = OPTICS_UI_STRETCH});

    dt_card_begin(ui, p, "dt_ov_card");
    dt_section_header(ui, p, "VISUAL OVERLAYS (ZERO DAMAGE)");
    emit_overlay_toggle(ui, p, p->blue, "Selection box & paint rect", st,
                        OPTICS_UI_DEVTOOLS_OVERLAY_SELECTION);
    emit_overlay_toggle(ui, p, p->cyan, "Layout bounds wireframe", st,
                        OPTICS_UI_DEVTOOLS_OVERLAY_LAYOUT_BOUNDS);
    emit_overlay_toggle(ui, p, p->red, "Damage regions highlight", st,
                        OPTICS_UI_DEVTOOLS_OVERLAY_DAMAGE);
    optics_ui_close(ui);

    optics_ui_stats s = {};
    (void)optics_ui_get_stats(ui, &s);

    dt_card_begin(ui, p, "dt_pipe_card");
    dt_section_header(ui, p, "RENDERING & TEXT ATLAS");
    char v1[48], v2[48], v3[48], v4[48];
    if (m && m->draw_commands > 0)
        snprintf(v1, sizeof v1, "%u / %u", m->draw_commands, m->passes);
    else
        snprintf(v1, sizeof v1, "n/a");
    snprintf(v2, sizeof v2, "%u", s.text_glyphs);
    snprintf(v3, sizeof v3, "%u", s.text_atlas_pages);
    snprintf(v4, sizeof v4, "%llu", (unsigned long long)s.text_atlas_uploads);

    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 6.0f, .cross = OPTICS_UI_STRETCH});
    dt_kpi_tile(ui, p, "Draws / Passes", v1);
    dt_kpi_tile(ui, p, "Atlas Glyphs", v2);
    optics_ui_close(ui);
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 6.0f, .cross = OPTICS_UI_STRETCH});
    dt_kpi_tile(ui, p, "Atlas Pages", v3);
    dt_kpi_tile(ui, p, "Atlas Uploads", v4);
    optics_ui_close(ui);
    optics_ui_close(ui);

    dt_card_begin(ui, p, "dt_dmg_card");
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 8.0f, .cross = OPTICS_UI_CENTER});
    dt_section_header(ui, p, "DAMAGE REGIONS");
    char badge_txt[32];
    if (!m || !m->damage)
        snprintf(badge_txt, sizeof badge_txt, "n/a");
    else if (m->damage_count == 0)
        snprintf(badge_txt, sizeof badge_txt, "full frame");
    else
        snprintf(badge_txt, sizeof badge_txt, "%u rects", m->damage_count);
    optics_ui_badge(ui, &(optics_ui_badge_opts){
                            .text = badge_txt,
                            .tone = m && m->damage_count > 0 ? p->amber : p->text_muted,
                            .quiet = true,
                        });
    optics_ui_close(ui);

    if (m && m->damage && m->damage_count > 0) {
        const uint32_t show = m->damage_count < 16 ? m->damage_count : 16;
        for (uint32_t i = 0; i < show; ++i) {
            const optics_gfx_rect d = m->damage[i];
            char k[16], v[64];
            snprintf(k, sizeof k, "Region %u", i);
            snprintf(v, sizeof v, "(%.0f, %.0f)   %.0f x %.0f", (double)d.x, (double)d.y,
                     (double)d.w, (double)d.h);
            dt_kv_row(ui, p, k, v);
        }
    }
    optics_ui_close(ui);

    optics_ui_close(ui);
    optics_ui_scroll_end(ui);
}

/* ---- Panel 3: Frame & Engine Invariants --------------------------- */

static void panel_frame(optics_ui *ui, const dt_palette *p, const optics_ui_devtools_state *st,
                        const optics_ui_devtools_metrics *m) {
    if (!optics_ui_scroll_begin(
            ui, &(optics_ui_scroll_opts){.box = {.id = "dt_frame_sc", .flex = 1.0f}}))
        return;

    optics_ui_stats s = {};
    (void)optics_ui_get_stats(ui, &s);

    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.gap = 8.0f, .cross = OPTICS_UI_STRETCH});

    /* Invariant health badges. */
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 6.0f, .wrap = true, .row_gap = 4.0f});
    if (m && m->frame_allocs_known) {
        optics_ui_badge(ui, &(optics_ui_badge_opts){
                                .text = m->frame_allocs == 0 ? "ZERO-ALLOC OK" : "ALLOC VIOLATION",
                                .tone = m->frame_allocs == 0 ? p->green : p->red,
                            });
    } else {
        optics_ui_badge(ui, &(optics_ui_badge_opts){
                                .text = "ALLOC N/A",
                                .tone = p->text_muted,
                                .quiet = true,
                            });
    }
    optics_ui_badge(ui, &(optics_ui_badge_opts){
                            .text = s.overflow ? "OVERFLOW" : "NO OVERFLOW",
                            .tone = s.overflow ? p->red : p->green,
                        });
    optics_ui_badge(ui, &(optics_ui_badge_opts){
                            .text = s.duplicate_count ? "DUP IDS" : "IDS UNIQUE",
                            .tone = s.duplicate_count ? p->red : p->green,
                        });
    optics_ui_close(ui);

    /* CPU / GPU timing + 32-frame sparkline. */
    dt_card_begin(ui, p, "dt_timing_card");
    dt_section_header(ui, p, "FRAME TIMING (16.6ms = 60fps)");

    float peak = 0.0f;
    float sum = 0.0f;
    for (uint32_t i = 0; i < st->cpu_history_count; ++i) {
        const float v = st->cpu_history[i];
        if (v > peak)
            peak = v;
        sum += v;
    }
    const float avg = st->cpu_history_count > 0 ? sum / (float)st->cpu_history_count : 0.0f;

    char c_now[32], c_avg[32], c_peak[32], g_now[32];
    if (m && m->cpu_frame_ms > 0.0f) {
        snprintf(c_now, sizeof c_now, "%.2f ms", (double)m->cpu_frame_ms);
        snprintf(c_avg, sizeof c_avg, "%.2f ms", (double)avg);
        snprintf(c_peak, sizeof c_peak, "%.2f ms", (double)peak);
    } else {
        snprintf(c_now, sizeof c_now, "n/a");
        snprintf(c_avg, sizeof c_avg, "n/a");
        snprintf(c_peak, sizeof c_peak, "n/a");
    }
    if (m && m->gpu_frame_ms > 0.0f)
        snprintf(g_now, sizeof g_now, "%.2f ms", (double)m->gpu_frame_ms);
    else
        snprintf(g_now, sizeof g_now, "n/a");

    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 6.0f, .cross = OPTICS_UI_STRETCH});
    dt_kpi_tile(ui, p, "CPU Now", c_now);
    dt_kpi_tile(ui, p, "CPU Avg", c_avg);
    dt_kpi_tile(ui, p, "CPU Peak", c_peak);
    dt_kpi_tile(ui, p, "GPU", g_now);
    optics_ui_close(ui);

    /* Visual bar sparkline over rolling CPU frame history. */
    if (st->cpu_history_count > 0) {
        const float bar_max_h = 36.0f;
        const float ref_ms = peak > 16.6f ? peak : 16.6f;
        optics_ui_row_begin(ui, &(optics_ui_layout_opts){
                                    .box = {.height = bar_max_h + 8.0f},
                                    .padding = optics_ui_insets_xy(6.0f, 4.0f),
                                    .gap = 2.0f,
                                    .cross = OPTICS_UI_END,
                                    .bg = p->well,
                                    .border = p->border,
                                    .border_width = 1.0f,
                                    .corner_radii = dt_radii(4.0f),
                                });
        for (uint32_t i = 0; i < st->cpu_history_count; ++i) {
            const uint32_t idx = (st->cpu_history_head + OPTICS_UI_DEVTOOLS_HISTORY_LEN -
                                  st->cpu_history_count + i) %
                                 OPTICS_UI_DEVTOOLS_HISTORY_LEN;
            const float ms = st->cpu_history[idx];
            float h = (ms / ref_ms) * bar_max_h;
            if (h < 2.0f)
                h = 2.0f;
            if (h > bar_max_h)
                h = bar_max_h;
            const optics_gfx_color col = ms > 16.6f ? p->red : (ms > 8.0f ? p->amber : p->green);
            optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                           .box = {.flex = 1.0f, .height = h},
                                           .bg = col,
                                           .corner_radii = dt_radii(2.0f),
                                       });
            optics_ui_close(ui);
        }
        optics_ui_close(ui);
    }
    optics_ui_close(ui);

    /* Memory & Store gauges. */
    dt_card_begin(ui, p, "dt_mem_card");
    dt_section_header(ui, p, "MEMORY & STORE");

    char line[96];
    const float arena_ratio =
        s.arena_capacity > 0 ? (float)s.arena_used / (float)s.arena_capacity : 0.0f;
    snprintf(line, sizeof line, "%zu / %zu B (%.0f%%)", s.arena_used, s.arena_capacity,
             (double)(arena_ratio * 100.0f));
    dt_kv_row(ui, p, "Arena", line);
    (void)optics_ui_progress(ui, &(optics_ui_progress_opts){
                                     .box = {.id = "dt_arena_bar"},
                                     .value = arena_ratio,
                                     .thickness = 6.0f,
                                     .label = "Arena usage",
                                 });

    const float node_ratio =
        s.node_capacity > 0 ? (float)s.live_nodes / (float)s.node_capacity : 0.0f;
    snprintf(line, sizeof line, "%u / %u (%.0f%%)", s.live_nodes, s.node_capacity,
             (double)(node_ratio * 100.0f));
    dt_kv_row(ui, p, "Nodes", line);
    (void)optics_ui_progress(ui, &(optics_ui_progress_opts){
                                     .box = {.id = "dt_node_bar"},
                                     .value = node_ratio,
                                     .thickness = 6.0f,
                                     .label = "Node store usage",
                                 });

    if (m && m->bytes_resident > 0)
        snprintf(line, sizeof line, "%zu KiB", m->bytes_resident / 1024u);
    else
        snprintf(line, sizeof line, "n/a");
    dt_kv_row(ui, p, "GPU Mem", line);

    snprintf(line, sizeof line, "gen %llu  pres %llu  style %u  ov %u",
             (unsigned long long)s.generation, (unsigned long long)s.presented_generation,
             s.style_depth, s.open_overlays);
    dt_kv_row(ui, p, "Counters", line);
    optics_ui_close(ui);

    optics_ui_close(ui);
    optics_ui_scroll_end(ui);
}

/* ---- Panel 4: Input & A11y ---------------------------------------- */

typedef struct dt_a11y_ctx {
    optics_ui *ui;
    optics_ui_devtools_state *st;
    uint32_t emitted;
} dt_a11y_ctx;

static void dt_a11y_visit(const optics_ui_semantics *s, optics_gfx_rect bounds, optics_ui_id id,
                          optics_ui_id parent, void *user) {
    (void)parent;
    dt_a11y_ctx *ctx = user;
    if (ctx->emitted >= 20)
        return;
    ctx->emitted++;
    char line[160];
    snprintf(line, sizeof line, "%s \"%s\"  (%.0f, %.0f)##dt_a11y_%llx", role_name(s->role),
             s->name ? s->name : "", (double)bounds.x, (double)bounds.y, (unsigned long long)id);
    if (optics_ui_selectable(ctx->ui,
                             &(optics_ui_selectable_opts){
                                 .label = line,
                                 .selected = id == ctx->st->selected,
                             })
            .clicked) {
        ctx->st->selected = id;
        ctx->st->panel = OPTICS_UI_DEVTOOLS_ELEMENTS;
    }
}

static void panel_input_a11y(optics_ui *ui, const dt_palette *p, optics_ui_devtools_state *st) {
    if (!optics_ui_scroll_begin(
            ui, &(optics_ui_scroll_opts){.box = {.id = "dt_input_sc", .flex = 1.0f}}))
        return;

    optics_ui_stats s = {};
    (void)optics_ui_get_stats(ui, &s);

    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.gap = 8.0f, .cross = OPTICS_UI_STRETCH});

    /* Live Focus / Active / Mods card. */
    dt_card_begin(ui, p, "dt_focus_card");
    dt_section_header(ui, p, "LIVE INTERACTION");

    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 6.0f, .cross = OPTICS_UI_CENTER});
    char lbl[64];
    snprintf(lbl, sizeof lbl, "Focus: 0x%08llx##dt_jump_f",
             (unsigned long long)(s.focused_id & 0xffffffffu));
    if (optics_ui_button(ui, &(optics_ui_button_opts){.label = lbl,
                                                      .variant = OPTICS_UI_BUTTON_SUBTLE,
                                                      .box = {.disabled = s.focused_id == 0}})
            .clicked) {
        st->selected = s.focused_id;
        st->panel = OPTICS_UI_DEVTOOLS_ELEMENTS;
    }
    snprintf(lbl, sizeof lbl, "Active: 0x%08llx##dt_jump_a",
             (unsigned long long)(s.active_id & 0xffffffffu));
    if (optics_ui_button(ui, &(optics_ui_button_opts){.label = lbl,
                                                      .variant = OPTICS_UI_BUTTON_SUBTLE,
                                                      .box = {.disabled = s.active_id == 0}})
            .clicked) {
        st->selected = s.active_id;
        st->panel = OPTICS_UI_DEVTOOLS_ELEMENTS;
    }
    optics_ui_close(ui);

    snprintf(lbl, sizeof lbl, "(%.0f, %.0f)   overlays: %u", (double)ui->input.cursor.x,
             (double)ui->input.cursor.y, s.open_overlays);
    dt_kv_row(ui, p, "Pointer", lbl);

    /* Modifier pills. */
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 4.0f});
    static const struct {
        const char *name;
        uint32_t bit;
    } MODS[4] = {
        {"CTRL", OPTICS_UI_MOD_CTRL},
        {"SHIFT", OPTICS_UI_MOD_SHIFT},
        {"ALT", OPTICS_UI_MOD_ALT},
        {"SUPER", OPTICS_UI_MOD_SUPER},
    };
    for (uint32_t i = 0; i < 4; ++i) {
        const bool held = (ui->input.mods & MODS[i].bit) != 0;
        optics_ui_badge(ui, &(optics_ui_badge_opts){
                                .text = MODS[i].name,
                                .tone = held ? p->blue : p->text_muted,
                                .quiet = !held,
                            });
    }
    optics_ui_close(ui);
    optics_ui_close(ui);

    /* Recent key presses. */
    dt_card_begin(ui, p, "dt_keys_card");
    dt_section_header(ui, p, "RECENT KEYS");
    if (st->key_trace_count == 0) {
        optics_ui_label(ui,
                        &(optics_ui_label_opts){
                            .text = "No key events recorded yet.",
                            .size = 11.5f,
                            .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text_muted}},
                        });
    } else {
        const uint32_t show = st->key_trace_count < 5 ? st->key_trace_count : 5;
        for (uint32_t i = 0; i < show; ++i) {
            const uint32_t idx = (st->key_trace_head + OPTICS_UI_DEVTOOLS_KEY_TRACE_LEN - 1u - i) %
                                 OPTICS_UI_DEVTOOLS_KEY_TRACE_LEN;
            const optics_ui_devtools_key_trace *kt = &st->key_trace[idx];
            char kbuf[16], kstr[32], vstr[64];
            snprintf(kstr, sizeof kstr, "#%llu", (unsigned long long)kt->generation);
            snprintf(vstr, sizeof vstr, "[%s]  mods 0x%x%s", key_name(kt->key, kbuf, sizeof kbuf),
                     kt->mods, kt->repeat ? " (repeat)" : "");
            dt_kv_row(ui, p, kstr, vstr);
        }
    }
    optics_ui_close(ui);

    /* Live-region announcements. */
    dt_card_begin(ui, p, "dt_ann_card");
    dt_section_header(ui, p, "LIVE-REGION ANNOUNCEMENTS");
    if (st->announce_count == 0) {
        optics_ui_label(ui,
                        &(optics_ui_label_opts){
                            .text = "No announcements drained yet.",
                            .size = 11.5f,
                            .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text_muted}},
                        });
    } else {
        const uint32_t show = st->announce_count < OPTICS_UI_DEVTOOLS_ANNOUNCE_LEN
                                  ? st->announce_count
                                  : OPTICS_UI_DEVTOOLS_ANNOUNCE_LEN;
        for (uint32_t i = 0; i < show; ++i) {
            const uint32_t idx = (st->announce_head + OPTICS_UI_DEVTOOLS_ANNOUNCE_LEN - 1u - i) %
                                 OPTICS_UI_DEVTOOLS_ANNOUNCE_LEN;
            const optics_ui_devtools_announce_entry *ae = &st->announcements[idx];
            optics_ui_row_begin(ui,
                                &(optics_ui_layout_opts){.gap = 6.0f, .cross = OPTICS_UI_CENTER});
            const bool assertive = ae->priority == OPTICS_UI_ANNOUNCEMENT_ASSERTIVE;
            optics_ui_badge(ui, &(optics_ui_badge_opts){
                                    .text = assertive ? "ASSERTIVE" : "POLITE",
                                    .tone = assertive ? p->amber : p->blue,
                                    .quiet = !assertive,
                                });
            optics_ui_label(ui, &(optics_ui_label_opts){
                                    .text = ae->text,
                                    .size = 11.5f,
                                    .overflow = OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS,
                                    .box = {.flex = 1.0f,
                                            .style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text}},
                                });
            optics_ui_close(ui);
        }
    }
    optics_ui_close(ui);

    /* Semantic tree (clickable to jump to Elements). */
    dt_card_begin(ui, p, "dt_a11y_card");
    dt_section_header(ui, p, "SEMANTIC TREE (CLICK TO INSPECT)");
    dt_a11y_ctx actx = {.ui = ui, .st = st};
    optics_ui_accessibility_walk(ui, dt_a11y_visit, &actx);
    if (actx.emitted == 0) {
        optics_ui_label(ui,
                        &(optics_ui_label_opts){
                            .text = "No semantic nodes presented yet.",
                            .size = 11.5f,
                            .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text_muted}},
                        });
    }
    optics_ui_close(ui);

    optics_ui_close(ui);
    optics_ui_scroll_end(ui);
}

/* ---- Zero-damage visual overlay emitter --------------------------- */

typedef struct overlay_sink {
    optics_gfx_encoder *enc;
    optics_gfx_canvas *canvas;
} overlay_sink;

static void sink_draw_rect(overlay_sink sink, optics_gfx_rect r, optics_gfx_color fill,
                           optics_gfx_color stroke, float stroke_w) {
    if (r.w <= 0.0f || r.h <= 0.0f)
        return;
    if ((fill & 0xff000000u) != 0) {
        optics_gfx_geometry g = optics_gfx_geom_rect(r);
        optics_gfx_brush b = optics_gfx_brush_solid(fill);
        if (sink.enc)
            optics_gfx_encoder_draw_geometry(
                sink.enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &g, .brush = &b});
        else if (sink.canvas)
            optics_gfx_canvas_draw_geometry(
                sink.canvas, &(optics_gfx_canvas_draw_geometry_opts){.geom = &g, .brush = &b});
    }
    if (stroke_w > 0.0f && (stroke & 0xff000000u) != 0) {
        optics_gfx_geometry g = optics_gfx_geom_rect(r);
        g.stroke.width = stroke_w;
        optics_gfx_brush b = optics_gfx_brush_solid(stroke);
        if (sink.enc)
            optics_gfx_encoder_draw_geometry(
                sink.enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &g, .brush = &b});
        else if (sink.canvas)
            optics_gfx_canvas_draw_geometry(
                sink.canvas, &(optics_gfx_canvas_draw_geometry_opts){.geom = &g, .brush = &b});
    }
}

static void emit_overlays_to_sink(const optics_ui *ui, const optics_ui_devtools_state *st,
                                  overlay_sink sink) {
    if (!ui || !st || !st->open || st->overlays == OPTICS_UI_DEVTOOLS_OVERLAY_NONE)
        return;

    if ((st->overlays & OPTICS_UI_DEVTOOLS_OVERLAY_LAYOUT_BOUNDS) != 0 && ui->root) {
        optics_ui_node *stack[OPTICS_UI_DEVTOOLS_MAX_ROWS * 2];
        uint32_t top = 0;
        stack[top++] = ui->root;
        uint32_t visited = 0;
        const optics_gfx_color wire = optics_gfx_color_rgba(0x38, 0xbd, 0xf8, 0x70);
        while (top > 0 && visited < 256u) {
            optics_ui_node *n = stack[--top];
            if (is_inside(n, st->root_id))
                continue;
            visited++;
            sink_draw_rect(sink, optics_ui_node_bounds(n), 0, wire, 1.0f);
            for (optics_ui_node *c = optics_ui_node_first_child(n); c;
                 c = optics_ui_node_next_sibling(c)) {
                if (top < (uint32_t)(sizeof(stack) / sizeof(stack[0])))
                    stack[top++] = c;
            }
        }
    }

    if ((st->overlays & OPTICS_UI_DEVTOOLS_OVERLAY_DAMAGE) != 0) {
        const optics_gfx_color fill = optics_gfx_color_rgba(0xef, 0x44, 0x44, 0x24);
        const optics_gfx_color stroke = optics_gfx_color_rgba(0xef, 0x44, 0x44, 0xcc);
        for (uint32_t i = 0; i < st->last_damage_count; ++i)
            sink_draw_rect(sink, st->last_damage[i], fill, stroke, 1.5f);
    }

    if ((st->overlays & OPTICS_UI_DEVTOOLS_OVERLAY_SELECTION) != 0 && st->selected) {
        optics_ui_node *sel = optics_ui_find((optics_ui *)ui, st->selected);
        if (sel && !is_inside(sel, st->root_id)) {
            const optics_gfx_rect box = optics_ui_node_bounds(sel);
            const optics_gfx_rect paint = optics_ui_node_paint_rect(sel);
            sink_draw_rect(sink, box, optics_gfx_color_rgba(0x3b, 0x82, 0xf6, 0x28),
                           optics_gfx_color_rgba(0x3b, 0x82, 0xf6, 0xf0), 1.5f);
            if (paint.w > 0.0f && paint.h > 0.0f) {
                sink_draw_rect(sink, paint, 0, optics_gfx_color_rgba(0xf5, 0x9e, 0x0b, 0xe0), 1.0f);
            }
        }
    }
}

void optics_ui__devtools_encode_overlay(const optics_ui *ui, const void *state_ptr,
                                        optics_gfx_encoder *enc) {
    const optics_ui_devtools_state *st = state_ptr;
    emit_overlays_to_sink(ui, st, (overlay_sink){.enc = enc});
}

OPTICS_UI_API void optics_ui_devtools_paint_overlay(const optics_ui *ui,
                                                    const optics_ui_devtools_state *state,
                                                    optics_gfx_canvas *canvas) {
    if (!ui || !state || !canvas)
        return;
    emit_overlays_to_sink(ui, state, (overlay_sink){.canvas = canvas});
}

OPTICS_UI_API void
optics_ui_devtools_record_announcement(optics_ui_devtools_state *state, const char *text,
                                       optics_ui_announcement_priority priority) {
    if (!state || !text || !text[0])
        return;
    optics_ui_devtools_announce_entry *slot = &state->announcements[state->announce_head];
    slot->priority = priority;
    snprintf(slot->text, sizeof slot->text, "%s", text);
    state->announce_head = (state->announce_head + 1u) % OPTICS_UI_DEVTOOLS_ANNOUNCE_LEN;
    if (state->announce_count < OPTICS_UI_DEVTOOLS_ANNOUNCE_LEN)
        state->announce_count++;
}

/* ---- Interactive edge resize & geometry --------------------------- */

static optics_gfx_rect compute_panel_rect(optics_ui *ui, optics_ui_devtools_state *st,
                                          float default_w) {
    const float vw = ui->input.display_size.x;
    const float vh = ui->input.display_size.y;
    const bool bottom = st->dock == OPTICS_UI_DEVTOOLS_DOCK_BOTTOM;

    float extent = st->dock_size;
    if (!(extent > 0.0f))
        extent = bottom ? DT_DEFAULT_BOTTOM_HEIGHT
                        : (default_w > 0.0f ? default_w : DT_DEFAULT_SIDE_WIDTH);

    const float min_ext = bottom ? DT_MIN_BOTTOM_HEIGHT : DT_MIN_SIDE_WIDTH;
    const float max_ext =
        bottom ? (vh > 0.0f ? vh * 0.70f : extent) : (vw > 0.0f ? vw * 0.70f : extent);
    if (extent < min_ext && min_ext <= max_ext)
        extent = min_ext;
    if (max_ext > 0.0f && extent > max_ext)
        extent = max_ext;

    /* Interactive drag on the inner border strip (left edge or top edge). */
    const float cx = ui->input.cursor.x;
    const float cy = ui->input.cursor.y;
    const bool on_edge =
        bottom ? (cy >= vh - extent - DT_RESIZE_HIT_PX && cy <= vh - extent + DT_RESIZE_HIT_PX)
               : (cx >= vw - extent - DT_RESIZE_HIT_PX && cx <= vw - extent + DT_RESIZE_HIT_PX);

    if (on_edge || st->resizing)
        optics_ui_set_cursor_hint(ui,
                                  bottom ? OPTICS_UI_CURSOR_RESIZE_NS : OPTICS_UI_CURSOR_RESIZE_EW);

    if (!st->picking && on_edge && ui->input.mouse_pressed[OPTICS_UI_MOUSE_LEFT]) {
        st->resizing = true;
        st->resize_start_cursor = bottom ? cy : cx;
        st->resize_start_size = extent;
    }
    if (st->resizing) {
        if (ui->input.mouse_down[OPTICS_UI_MOUSE_LEFT]) {
            const float delta = st->resize_start_cursor - (bottom ? cy : cx);
            extent = st->resize_start_size + delta;
            if (extent < min_ext)
                extent = min_ext;
            if (max_ext > 0.0f && extent > max_ext)
                extent = max_ext;
            st->dock_size = extent;
        } else {
            st->resizing = false;
        }
    }

    if (bottom) {
        const float y = vh > extent ? vh - extent : 0.0f;
        return (optics_gfx_rect){0.0f, y, vw, extent};
    }
    const float x = vw > extent ? vw - extent : 0.0f;
    return (optics_gfx_rect){x, 0.0f, extent, vh};
}

/* ---- Main DevTools widget entrypoint ------------------------------ */

OPTICS_UI_API bool optics_ui_devtools(optics_ui *ui, const optics_ui_devtools_opts *opts) {
    if (!ui || !opts || !opts->state)
        return false;

    optics_ui_devtools_state *st = opts->state;

    const optics_ui_devtools_metrics *metrics = opts->metrics;
    if (metrics && metrics->struct_size != 0 &&
        metrics->struct_size < (uint32_t)sizeof(optics_ui_devtools_metrics)) {
        metrics = nullptr;
    }

    if (!st->open) {
        ui->inspect_style = false;
        ui->devtools_overlay_state = nullptr;
        ui->root_inset = (optics_ui_insets){};
        st->resizing = false;
        return false;
    }

    record_frame_traces(ui, st, metrics);

    /* Internal inspector chrome must never leak feedback events into the
     * host application's audio/haptics sink (ADR-0213). */
    const bool prev_feedback_suppressed = ui->feedback_suppressed;
    ui->feedback_suppressed = true;

    optics_ui_push_id(ui, opts->id ? opts->id : "devtools");
    const optics_ui_id root_id = optics_ui__gen_widget_id(ui, "panel");
    st->root_id = root_id;

    /* optics_ui_begin took the press from the application (it never reached
     * the picked widget) and left its point here. */
    bool picked = false;
    if (st->picking && ui->devtools_pick_pending) {
        optics_ui_node *hit = optics_ui_node_at(ui, ui->devtools_pick_point);
        if (hit && !is_inside(hit, root_id)) {
            st->selected = optics_ui_node_id(hit);
            st->picking = false;
            st->panel = OPTICS_UI_DEVTOOLS_ELEMENTS;
            picked = true;
        }
    }
    for (uint32_t i = 0; st->picking && i < ui->input.key_count; ++i) {
        if (ui->input.keys[i].pressed && ui->input.keys[i].key == OPTICS_UI_KEY_ESCAPE &&
            !ui->key_consumed[i]) {
            ui->key_consumed[i] = 1;
            st->picking = false; /* Esc cancels the picker */
        }
    }

    ui->inspect_style = st->selected != 0;
    ui->inspect_selected = st->selected;
    ui->devtools_overlay_state =
        st->overlays != OPTICS_UI_DEVTOOLS_OVERLAY_NONE ? (const void *)st : nullptr;

    const optics_gfx_rect panel_rect = compute_panel_rect(ui, st, opts->width);

    /* Docked modes reserve application root viewport space (zero occlusion). */
    ui->root_inset = (optics_ui_insets){};
    if (st->dock == OPTICS_UI_DEVTOOLS_DOCK_RIGHT)
        ui->root_inset.right = panel_rect.w;
    else if (st->dock == OPTICS_UI_DEVTOOLS_DOCK_BOTTOM)
        ui->root_inset.bottom = panel_rect.h;

    const optics_ui_theme theme = optics_ui_get_theme(ui);
    const dt_palette p = dt_palette_for(&theme);

    const uint32_t border_edge =
        st->dock == OPTICS_UI_DEVTOOLS_DOCK_BOTTOM ? OPTICS_UI_EDGE_TOP : OPTICS_UI_EDGE_LEFT;
    const optics_ui_shadow shadow =
        st->dock == OPTICS_UI_DEVTOOLS_DOCK_OVERLAY
            ? (optics_ui_shadow){.offset_x = -4.0f, .blur = 18.0f, .color = 0x55000000u}
            : (optics_ui_shadow){};

    optics_ui_place_begin(
        ui, &(optics_ui_place_opts){
                .band = OPTICS_UI_BAND_NOTIFY,
                .mode = OPTICS_UI_PLACE_EXACT,
                .rect = panel_rect,
                .bounds = {0.0f, 0.0f, ui->input.display_size.x, ui->input.display_size.y},
                .interactive = true,
                .layout = {
                    .box = {.id = "panel", .width = panel_rect.w, .height = panel_rect.h},
                    .padding = optics_ui_insets_all(0.0f),
                    .gap = 0.0f,
                    .cross = OPTICS_UI_STRETCH,
                    .bg = p.surface,
                    .border = p.border,
                    .border_width = 1.0f,
                    .border_edges = border_edge,
                    .shadow = shadow,
                }});

    /* Top Workstation Header Bar. */
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .padding = optics_ui_insets_xy(10.0f, 8.0f),
                                   .gap = 6.0f,
                                   .cross = OPTICS_UI_STRETCH,
                                   .bg = p.header,
                                   .border = p.border,
                                   .border_width = 1.0f,
                                   .border_edges = OPTICS_UI_EDGE_BOTTOM,
                               });

    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 6.0f, .cross = OPTICS_UI_CENTER});
    if (optics_ui_button(
            ui,
            &(optics_ui_button_opts){
                .label = st->picking ? "Picking..." : "Pick",
                .variant = st->picking ? OPTICS_UI_BUTTON_PRIMARY : OPTICS_UI_BUTTON_SUBTLE,
            })
            .clicked) {
        st->picking = !st->picking;
    }

    optics_ui_label(
        ui, &(optics_ui_label_opts){
                .text = "DevTools",
                .size = 12.5f,
                .weight = 700.0f,
                .box = {.flex = 1.0f, .style = {.fields = OPTICS_UI_STYLE_FG, .fg = p.text}},
            });

    char dock_btn[32];
    snprintf(dock_btn, sizeof dock_btn, "Dock: %s##dt_dock", dock_label(st->dock));
    if (optics_ui_button(
            ui, &(optics_ui_button_opts){.label = dock_btn, .variant = OPTICS_UI_BUTTON_SUBTLE})
            .clicked) {
        st->dock = (optics_ui_devtools_dock)((st->dock + 1u) % OPTICS_UI_DEVTOOLS_DOCK_COUNT);
        st->dock_size = 0.0f; /* reset to dock's ergonomic default */
        st->split_size = 0.0f;
    }
    if (optics_ui_button(ui, &(optics_ui_button_opts){.label = "Close##dt_close",
                                                      .variant = OPTICS_UI_BUTTON_SUBTLE})
            .clicked) {
        st->open = false;
        st->picking = false;
    }
    optics_ui_close(ui);

    static const optics_ui_segmented_item TABS[OPTICS_UI_DEVTOOLS_PANEL_COUNT] = {
        {.label = "Elements"},
        {.label = "Render"},
        {.label = "Frame"},
        {.label = "Input"},
    };
    uint32_t tab_idx = (uint32_t)st->panel;
    if (optics_ui_segmented_control(ui, &(optics_ui_segmented_opts){
                                            .id = "dt_tabs",
                                            .items = TABS,
                                            .item_count = OPTICS_UI_DEVTOOLS_PANEL_COUNT,
                                            .selected_index = &tab_idx,
                                            .compact = true,
                                        })) {
        st->panel = (optics_ui_devtools_panel)tab_idx;
    }
    optics_ui_close(ui); /* header */

    /* Body area (padded, flex-fill). */
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .padding = optics_ui_insets_all(10.0f),
                                   .gap = 8.0f,
                                   .cross = OPTICS_UI_STRETCH,
                                   .box = {.flex = 1.0f},
                               });
    switch (st->panel) {
    case OPTICS_UI_DEVTOOLS_ELEMENTS:
        panel_elements(ui, &p, st, panel_rect, picked);
        break;
    case OPTICS_UI_DEVTOOLS_RENDERING:
        panel_rendering(ui, &p, st, metrics);
        break;
    case OPTICS_UI_DEVTOOLS_FRAME:
        panel_frame(ui, &p, st, metrics);
        break;
    case OPTICS_UI_DEVTOOLS_INPUT_A11Y:
        panel_input_a11y(ui, &p, st);
        break;
    case OPTICS_UI_DEVTOOLS_PANEL_COUNT:
        break;
    }
    optics_ui_close(ui); /* body */

    optics_ui_place_end(ui);
    optics_ui_pop_id(ui);
    ui->feedback_suppressed = prev_feedback_suppressed;

    /* Arm next frame's begin to take a picking press from the application. */
    ui->devtools_root_id = root_id;
    ui->devtools_pick_armed = st->picking;
    return true;
}
