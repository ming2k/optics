/* inspector.c — the runtime developer inspector (ADR-0189).
 *
 * An ordinary ui widget tree: one ABS node in BAND_NOTIFY, docked right,
 * drawing with the same primitives as every other widget. It reads the frame
 * through the public introspection contract added alongside it, so it cannot
 * disagree with what the engine actually laid out, banded or damaged.
 */

#include "../internal.h"
#include <optics/ui/inspector.h>

#include <stdio.h>
#include <string.h>

#define INSPECTOR_DEFAULT_WIDTH 380.0f
#define INSPECTOR_TREE_MAX_DEPTH 12

static bool key_pressed_once(optics_ui *ui, int key) {
    for (uint32_t i = 0; i < ui->input.key_count; ++i) {
        const optics_ui_key_event *ev = &ui->input.keys[i];
        if (ev->pressed && ev->key == key) {
            optics_ui_consume_key(ui, key);
            return true;
        }
    }
    return false;
}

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

static bool is_inside(optics_ui_node *node, optics_ui_id ancestor) {
    for (optics_ui_node *n = node; n; n = optics_ui_node_parent(n)) {
        if (optics_ui_node_id(n) == ancestor)
            return true;
    }
    return false;
}

/* ---- panels ------------------------------------------------------- */

static void panel_tree(optics_ui *ui, optics_ui_id inspector_root, optics_ui_id *selected) {
    optics_ui_node *root = optics_ui_root(ui);
    if (!root) {
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "no root"});
        return;
    }

    /* Collect first, emit second: the flattened pre-order is what Up/Down and
     * Home/End walk, and a row's position never depends on whether a widget
     * was emitted this frame. */
    optics_ui_node *nodes[OPTICS_UI_INSPECTOR_MAX_ROWS];
    uint32_t depths[OPTICS_UI_INSPECTOR_MAX_ROWS];
    uint32_t count = 0;

    optics_ui_node *stack[OPTICS_UI_INSPECTOR_MAX_ROWS * 2];
    uint32_t depth[OPTICS_UI_INSPECTOR_MAX_ROWS * 2];
    uint32_t top = 0;
    stack[top] = root;
    depth[top] = 0;
    top++;
    while (top > 0 && count < OPTICS_UI_INSPECTOR_MAX_ROWS) {
        top--;
        optics_ui_node *n = stack[top];
        const uint32_t d = depth[top];
        if (is_inside(n, inspector_root))
            continue;
        nodes[count] = n;
        depths[count] = d;
        count++;

        if (d >= INSPECTOR_TREE_MAX_DEPTH)
            continue;
        optics_ui_node *children[OPTICS_UI_INSPECTOR_MAX_ROWS];
        uint32_t child_count = 0;
        for (optics_ui_node *c = optics_ui_node_first_child(n);
             c && child_count < OPTICS_UI_INSPECTOR_MAX_ROWS; c = optics_ui_node_next_sibling(c))
            children[child_count++] = c;
        for (uint32_t i = child_count; i-- > 0;) {
            if (top < (uint32_t)(sizeof(stack) / sizeof(stack[0]))) {
                stack[top] = children[i];
                depth[top] = d + 1;
                top++;
            }
        }
    }

    /* Keyboard walk over the flattened tree. The inspector is a dev overlay:
     * while it is open it owns the arrows, so a debug session never depends on
     * the pointer. */
    if (count > 0) {
        int32_t cur = -1;
        for (uint32_t i = 0; i < count; i++)
            if (optics_ui_node_id(nodes[i]) == *selected)
                cur = (int32_t)i;
        for (uint32_t k = 0; k < ui->input.key_count; k++) {
            const optics_ui_key_event ev = ui->input.keys[k];
            if (!ev.pressed)
                continue;
            int32_t next = cur;
            if (ev.key == OPTICS_UI_KEY_DOWN)
                next = (cur + 1) % (int32_t)count;
            else if (ev.key == OPTICS_UI_KEY_UP)
                next = cur < 0 ? (int32_t)count - 1 : (cur - 1 + (int32_t)count) % (int32_t)count;
            else if (ev.key == OPTICS_UI_KEY_HOME)
                next = 0;
            else if (ev.key == OPTICS_UI_KEY_END)
                next = (int32_t)count - 1;
            else
                continue;
            *selected = optics_ui_node_id(nodes[next]);
            cur = next;
            optics_ui_consume_key(ui, ev.key);
        }
    }

    for (uint32_t i = 0; i < count; i++) {
        optics_ui_node *n = nodes[i];
        char label[128];
        const optics_gfx_rect nb = optics_ui_node_bounds(n);
        snprintf(label, sizeof(label), "%08x  %-6s %-8s %.0fx%.0f", (unsigned)optics_ui_node_id(n),
                 phase_name(optics_ui_node_phase_of(n)), band_name(optics_ui_node_band(n)), nb.w,
                 nb.h);

        char id_seed[48];
        snprintf(id_seed, sizeof(id_seed), "row_%08x", (unsigned)optics_ui_node_id(n));
        optics_ui_push_id(ui, id_seed);
        optics_ui_row_begin(ui, &(optics_ui_layout_opts){
                                    .box = {.id = "row", .flex = 1.0f},
                                    .gap = 4.0f,
                                });
        if (depths[i] > 0)
            optics_ui_spacer(ui, (float)depths[i] * 10.0f);
        const optics_ui_id id = optics_ui_node_id(n);
        if (optics_ui_selectable(ui,
                                 &(optics_ui_selectable_opts){
                                     .box = {.flex = 1.0f},
                                     .label = label,
                                     .selected = *selected == id,
                                 })
                .clicked)
            *selected = id;
        optics_ui_row_end(ui);
        optics_ui_pop_id(ui);
    }
    if (count == OPTICS_UI_INSPECTOR_MAX_ROWS)
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "… row limit reached"});
}

static void stat_row(optics_ui *ui, const char *name, const char *value) {
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.box = {.flex = 1.0f}, .gap = 8.0f});
    optics_ui_label(ui,
                    &(optics_ui_label_opts){.box = {.flex = 1.0f}, .text = name, .size = 12.0f});
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = value,
                            .size = 12.0f,
                            .align = OPTICS_UI_END,
                        });
    optics_ui_row_end(ui);
}

static void stat_u32(optics_ui *ui, const char *name, uint32_t v, bool known) {
    char buf[32];
    if (!known)
        snprintf(buf, sizeof(buf), "n/a");
    else
        snprintf(buf, sizeof(buf), "%u", v);
    stat_row(ui, name, buf);
}

static void stat_u64(optics_ui *ui, const char *name, uint64_t v, bool known) {
    char buf[32];
    if (!known)
        snprintf(buf, sizeof(buf), "n/a");
    else
        snprintf(buf, sizeof(buf), "%llu", (unsigned long long)v);
    stat_row(ui, name, buf);
}

static void panel_layout(optics_ui *ui, optics_ui_id selected) {
    optics_ui_node *n = selected ? optics_ui_find(ui, selected) : nullptr;
    if (!n) {
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "no selection (pick a node)"});
        return;
    }
    const optics_gfx_rect box = optics_ui_node_bounds(n);
    const optics_gfx_rect paint = optics_ui_node_paint_rect(n);
    const optics_ui_node *parent = optics_ui_node_parent(n);

    char buf[96];
    snprintf(buf, sizeof(buf), "%08x", (unsigned)optics_ui_node_id(n));
    stat_row(ui, "id", buf);
    snprintf(buf, sizeof(buf), "%.1f, %.1f  %.1f × %.1f", box.x, box.y, box.w, box.h);
    stat_row(ui, "box", buf);
    snprintf(buf, sizeof(buf), "%.1f, %.1f  %.1f × %.1f", paint.x, paint.y, paint.w, paint.h);
    stat_row(ui, "paint", buf);
    stat_row(ui, "phase", phase_name(optics_ui_node_phase_of(n)));
    stat_row(ui, "band", band_name(optics_ui_node_band(n)));
    stat_u32(ui, "children", optics_ui_node_child_count(n), true);
    snprintf(buf, sizeof(buf), "%08x", parent ? (unsigned)optics_ui_node_id(parent) : 0u);
    stat_row(ui, "parent", buf);

    optics_ui_node_style_info si = {};
    if (optics_ui_node_style(n, &si)) {
        snprintf(buf, sizeof(buf), "%.1f px / weight %.0f", si.text_size, si.text_weight);
        stat_row(ui, "text", buf);
        snprintf(buf, sizeof(buf), "pad %.1f  gap %.1f", si.style.padding, si.style.gap);
        stat_row(ui, "spacing", buf);
        snprintf(buf, sizeof(buf), "r %.1f  w %.1f", si.style.corner_radius, si.style.border_width);
        stat_row(ui, "corners", buf);
        snprintf(buf, sizeof(buf), "#%08x", (unsigned)si.style.bg);
        stat_row(ui, "bg", buf);
        snprintf(buf, sizeof(buf), "#%08x", (unsigned)si.style.fg);
        stat_row(ui, "fg", buf);
        snprintf(buf, sizeof(buf), "0x%x", si.style_fields);
        stat_row(ui, "set atoms", buf);
    } else {
        stat_row(ui, "style", "container, or probe warming up");
    }

    optics_ui_semantics sem = {};
    if (optics_ui_node_semantics(n, &sem)) {
        snprintf(buf, sizeof(buf), "role %u", (unsigned)sem.role);
        stat_row(ui, "a11y role", buf);
        stat_row(ui, "a11y name", sem.name ? sem.name : "—");
    } else {
        stat_row(ui, "a11y", "none");
    }
}

static void panel_damage(optics_ui *ui, const optics_ui_inspector_metrics *m,
                         optics_ui_id selected) {
    stat_u32(ui, "host regions", m->damage_count, m->damage != nullptr);
    const uint32_t n = m->damage ? m->damage_count : 0;
    for (uint32_t i = 0; i < n && i < 12; ++i) {
        char buf[80];
        snprintf(buf, sizeof(buf), "%u: %.0f,%.0f %.0f×%.0f", i, m->damage[i].x, m->damage[i].y,
                 m->damage[i].w, m->damage[i].h);
        optics_ui_label(ui, &(optics_ui_label_opts){.text = buf, .size = 12.0f});
    }
    optics_ui_node *sel = selected ? optics_ui_find(ui, selected) : nullptr;
    if (sel) {
        const optics_gfx_rect box = optics_ui_node_bounds(sel);
        const optics_gfx_rect paint = optics_ui_node_paint_rect(sel);
        char buf[96];
        snprintf(buf, sizeof(buf), "selected box %.0f×%.0f, painted %.0f×%.0f", box.w, box.h,
                 paint.w, paint.h);
        optics_ui_label(ui, &(optics_ui_label_opts){.text = buf, .size = 12.0f});
    }
}

typedef struct inspector_a11y_rows {
    const optics_ui_semantics *sem[12];
    optics_gfx_rect bounds[12];
    uint32_t count;
} inspector_a11y_rows;

static void a11y_collect(const optics_ui_semantics *s, optics_gfx_rect bounds, optics_ui_id id,
                         optics_ui_id parent, void *user) {
    (void)id;
    (void)parent;
    inspector_a11y_rows *rows = user;
    if (rows->count >= 12)
        return;
    rows->sem[rows->count] = s;
    rows->bounds[rows->count] = bounds;
    rows->count++;
}

static void panel_a11y(optics_ui *ui) {
    inspector_a11y_rows rows = {};
    optics_ui_accessibility_walk(ui, a11y_collect, &rows);
    if (rows.count == 0) {
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "no semantic nodes presented yet"});
        return;
    }
    for (uint32_t i = 0; i < rows.count; ++i) {
        const optics_ui_semantics *s = rows.sem[i];
        char buf[112];
        snprintf(buf, sizeof(buf), "%s  %.0f,%.0f", s->name ? s->name : "(unnamed)",
                 rows.bounds[i].x, rows.bounds[i].y);
        optics_ui_label(ui, &(optics_ui_label_opts){.text = buf, .size = 12.0f});
    }
}

static void panel_frame(optics_ui *ui, const optics_ui_inspector_metrics *m) {
    optics_ui_stats st = {};
    const bool have_stats = optics_ui_get_stats(ui, &st);

    char buf[64];
    if (m->cpu_frame_ms > 0.0f)
        snprintf(buf, sizeof(buf), "%.2f ms", m->cpu_frame_ms);
    else
        snprintf(buf, sizeof(buf), "n/a");
    stat_row(ui, "cpu frame", buf);
    if (m->gpu_frame_ms > 0.0f)
        snprintf(buf, sizeof(buf), "%.2f ms", m->gpu_frame_ms);
    else
        snprintf(buf, sizeof(buf), "n/a");
    stat_row(ui, "gpu frame", buf);
    stat_u32(ui, "draw commands", m->draw_commands, m->draw_commands > 0);
    stat_u32(ui, "passes", m->passes, m->passes > 0);
    stat_u32(ui, "damage regions", m->damage_count, m->damage != nullptr);
    stat_u32(ui, "text glyphs", m->text_glyphs, m->text_glyphs > 0);
    stat_u64(ui, "resident bytes", (uint64_t)m->bytes_resident, m->bytes_resident > 0);

    optics_ui_separator(ui, nullptr);
    if (!have_stats) {
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "stats unavailable"});
        return;
    }
    stat_u32(ui, "live nodes", st.live_nodes, true);
    stat_u32(ui, "node capacity", st.node_capacity, true);
    stat_u32(ui, "damage (ui)", st.damage_rects, true);
    stat_u32(ui, "open overlays", st.open_overlays, true);
    stat_u32(ui, "announcements", st.pending_announcements, true);
    stat_u32(ui, "style depth", st.style_depth, true);
    snprintf(buf, sizeof(buf), "%zu / %zu", st.arena_used, st.arena_capacity);
    stat_row(ui, "arena", buf);
    stat_u64(ui, "generation", st.generation, true);
    stat_u64(ui, "presented", st.presented_generation, true);
    stat_row(ui, "overflowed", st.overflowed ? "yes" : "no");
    stat_row(ui, "duplicate ids", st.duplicate_ids ? "yes" : "no");
}

/* ---- inspector ---------------------------------------------------- */

OPTICS_UI_API bool optics_ui_inspector(optics_ui *ui, const optics_ui_inspector_opts *opts) {
    if (!ui || !opts || !opts->open)
        return false;

    if (key_pressed_once(ui, OPTICS_UI_KEY_F12))
        *opts->open = !*opts->open;
    if (!*opts->open) {
        ui->inspect_style = false;
        return false;
    }

    optics_ui_id selected = opts->selected ? *opts->selected : 0;
    optics_ui_inspector_panel panel =
        (opts->panel && *opts->panel < OPTICS_UI_INSPECTOR_PANEL_COUNT) ? *opts->panel
                                                                        : OPTICS_UI_INSPECTOR_TREE;

    optics_ui_push_id(ui, opts->id ? opts->id : "inspector");
    const optics_ui_id panel_id = optics_ui_current_id(ui, "panel");

    /* Picker: the next primary press selects what was under it on the frame
     * the user saw. The inspector's own subtree is never a target. */
    if (opts->picking && *opts->picking && ui->input.mouse_pressed[OPTICS_UI_MOUSE_LEFT]) {
        optics_ui_node *hit = optics_ui_node_at(ui, ui->input.cursor);
        if (hit && !is_inside(hit, panel_id)) {
            selected = optics_ui_node_id(hit);
            if (opts->selected)
                *opts->selected = selected;
        }
        *opts->picking = false;
    }

    /* The probe captures the selected node on the NEXT build (the application's
     * widgets were already emitted this frame), so the style panel is one frame
     * behind the selection by construction. */
    ui->inspect_style = true;
    ui->inspect_selected = selected;

    const float width = opts->width > 0.0f ? opts->width : INSPECTOR_DEFAULT_WIDTH;
    const optics_gfx_rect dock = {
        .x = ui->input.display_size.x - width,
        .y = 0.0f,
        .w = width,
        .h = ui->input.display_size.y,
    };

    if (!optics_ui_place_begin(ui, &(optics_ui_place_opts){
                                       .box = {.id = "panel"},
                                       .band = OPTICS_UI_BAND_NOTIFY,
                                       .mode = OPTICS_UI_PLACE_EXACT,
                                       .rect = dock,
                                       .interactive = true,
                                       .layout = {.box = {.id = "panel", .flex = 1.0f},
                                                  .gap = 6.0f,
                                                  .padding = optics_ui_insets_all(8.0f),
                                                  .bg = ui->theme.color_surface,
                                                  .border = ui->theme.color_border,
                                                  .border_width = ui->theme.border_width},
                                   })) {
        optics_ui_pop_id(ui);
        return false;
    }

    /* Title row: close affordance, picker, and the frame's identity. */
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.box = {.flex = 1.0f}, .gap = 6.0f});
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "Optics Inspector", .size = 13.0f});
    optics_ui_spacer(ui, 0.0f);
    if (optics_ui_selectable(ui,
                             &(optics_ui_selectable_opts){
                                 .box = {.id = "pick"},
                                 .label = "pick",
                                 .selected = opts->picking && *opts->picking,
                             })
            .clicked) {
        if (opts->picking)
            *opts->picking = !*opts->picking;
    }
    if (optics_ui_selectable(ui, &(optics_ui_selectable_opts){.box = {.id = "close"}, .label = "×"})
            .clicked)
        *opts->open = false;
    optics_ui_row_end(ui);

    static const char *const titles[OPTICS_UI_INSPECTOR_PANEL_COUNT] = {"Tree", "Layout", "Damage",
                                                                        "A11y", "Frame"};
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.box = {.flex = 1.0f}, .gap = 2.0f});
    for (uint32_t i = 0; i < OPTICS_UI_INSPECTOR_PANEL_COUNT; ++i) {
        optics_ui_push_id(ui, titles[i]);
        if (optics_ui_selectable(ui,
                                 &(optics_ui_selectable_opts){
                                     .box = {.flex = 1.0f},
                                     .label = titles[i],
                                     .selected = panel == (optics_ui_inspector_panel)i,
                                 })
                .clicked)
            panel = (optics_ui_inspector_panel)i;
        optics_ui_pop_id(ui);
    }
    optics_ui_row_end(ui);
    optics_ui_separator(ui, nullptr);

    if (optics_ui_scroll_begin(ui,
                               &(optics_ui_scroll_opts){.box = {.id = "scroll", .flex = 1.0f}})) {
        switch (panel) {
        case OPTICS_UI_INSPECTOR_TREE:
            panel_tree(ui, panel_id, &selected);
            break;
        case OPTICS_UI_INSPECTOR_LAYOUT:
            panel_layout(ui, selected);
            break;
        case OPTICS_UI_INSPECTOR_DAMAGE:
            panel_damage(ui, &opts->metrics, selected);
            break;
        case OPTICS_UI_INSPECTOR_A11Y:
            panel_a11y(ui);
            break;
        case OPTICS_UI_INSPECTOR_FRAME:
            panel_frame(ui, &opts->metrics);
            break;
        case OPTICS_UI_INSPECTOR_PANEL_COUNT:
            break;
        }
        optics_ui_scroll_end(ui);
    }

    optics_ui_place_end(ui);
    optics_ui_pop_id(ui);

    if (opts->selected)
        *opts->selected = selected;
    if (opts->panel)
        *opts->panel = panel;
    return *opts->open;
}
