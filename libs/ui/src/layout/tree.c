/* tree.c — container stack, child wiring, and the layout-input setters. */

#include "../input/input.h"
#include "../internal.h"
#include "../render/drawlist.h"
#include "../style/style.h"
#include "../text/seam.h"
#include "geometry.h"

optics_ui_node *optics_ui__open_container(optics_ui *ui) {
    return ui->cont_top ? ui->cont_stack[ui->cont_top - 1] : nullptr;
}

void optics_ui__link_child(optics_ui *ui, optics_ui_node *n) {
    optics_ui_node *parent = optics_ui__open_container(ui);
    if (!parent || !n || n == parent)
        return;
    ui->last_node = n; /* optics_ui_a11y target */
    if (n->parent != nullptr && n->last_seen == ui->frame) {
        /* Reusing one retained id twice in the same frame (whether under the
         * same parent or across different parents) would corrupt sibling lists
         * and visit the node twice during snapshot capture. Surface the caller
         * error for frame diagnostics instead. */
        if (ui->duplicate_count++ == 0) {
            ui->duplicate_id = n->id;
            ui->duplicate_parent_id = parent->id;
        }
        return;
    }
    n->parent = parent;
    n->next_sibling = nullptr;
    if (parent->last_child)
        parent->last_child->next_sibling = n;
    else
        parent->first_child = n;
    parent->last_child = n;
    parent->child_count++;
    /* Fold the child id sequence into a per-frame hash so the damage pass
     * (render/damage.c) notices removed/reordered children even
     * when every remaining child is individually unchanged — otherwise a
     * stale display-list record would replay ghost content. */
    parent->child_hash = parent->child_hash * 31 + (uint32_t)(n->id ^ (n->id >> 32));

    /* apply any pending per-widget modifiers */
    if (ui->have_next_flex) {
        n->flex_grow = ui->next_flex;
        ui->have_next_flex = false;
    }
    if (ui->have_next_size) {
        n->fixed_w = ui->next_w;
        n->fixed_h = ui->next_h;
        ui->have_next_size = false;
    }
    if (ui->have_next_col_span) {
        n->col_span = ui->next_col_span;
        ui->have_next_col_span = false;
    }
    if (ui->have_next_row_span) {
        n->row_span = ui->next_row_span;
        ui->have_next_row_span = false;
    }
    if (ui->have_next_grid_pos) {
        n->grid_col = ui->next_grid_col;
        n->grid_row = ui->next_grid_row;
        ui->have_next_grid_pos = false;
    }
}

void optics_ui__open_container_push(optics_ui *ui, optics_ui_node *n) {
    /* Internal contract: callers pass a live context and a stored node.
     * The guards are analyzer teeth, not error handling — a NULL here is
     * a library bug, and the overflow path keeps the diagnostic. */
    if (!ui || !n)
        return;
    if (ui->cont_top < OPTICS_UI_CONTAINER_STACK_MAX)
        ui->cont_stack[ui->cont_top++] = n;
    else
        optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_CONTAINER_STACK);
    if (ui->id_top < OPTICS_UI_ID_STACK_MAX)
        ui->id_stack[ui->id_top++] = n->id; /* children scope under it */
    else
        optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ID_STACK);
}

void optics_ui__open_container_pop(optics_ui *ui) {
    if (!ui)
        return;
    if (ui->cont_top > 1)
        ui->cont_top--; /* never pop the root */
    if (ui->id_top > 1)
        ui->id_top--;
}

/* ---- public container API ---- */

static void emit_container_surface(optics_ui *ui, optics_ui_node *n, optics_gfx_color bg,
                                   optics_gfx_corner_radii corner_radii, float corner_curvature,
                                   optics_gfx_color border, float border_width,
                                   uint32_t border_edges, optics_ui_shadow shadow) {
    if (shadow.blur > 0.0f && (shadow.color >> 24) != 0) {
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_SHADOW,
                                                      .rel = {0, 0, 0, 0},
                                                      .corner_radii = corner_radii,
                                                      .corner_curvature = corner_curvature,
                                                      .shadow = shadow});
    }
    if ((bg >> 24) != 0) {
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                                                      .rel = {0, 0, 0, 0},
                                                      .color = bg,
                                                      .corner_radii = corner_radii,
                                                      .corner_curvature = corner_curvature});
    }
    if ((border >> 24) != 0 && border_width > 0.0f) {
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_BORDER,
                                                      .rel = {0, 0, 0, 0},
                                                      .color = border,
                                                      .corner_radii = corner_radii,
                                                      .corner_curvature = corner_curvature,
                                                      .width = border_width,
                                                      .border_edges = border_edges});
    }
}

/* A container's own surface. `optics_ui_layout_opts.bg` / `.border` /
 * `.border_width` / `.corner_radii` are the direct parameters and win when
 * set; the per-call style atoms in `box.style` are the fallback layer. That
 * makes the documented contract on `optics_ui_layout_opts.box` ("sole source
 * of geometry, constraints, identity, style") true: a container built with
 * only `box.style.bg` / `.border` / `.corner_radius` paints that surface
 * instead of silently rendering nothing.
 *
 * Style atoms on a container are NOT a scope for its children — that is what
 * optics_ui_push_style is for. Only the container's own surface reads them. */
static void container_surface_atoms(const optics_ui_box *box, optics_gfx_color *bg,
                                    optics_gfx_color *border, float *border_width,
                                    optics_gfx_corner_radii *corner_radii) {
    uint32_t f = box->style.fields;
    if ((*bg >> 24) == 0 && (f & OPTICS_UI_STYLE_BG))
        *bg = box->style.bg;
    if ((*border >> 24) == 0 && (f & OPTICS_UI_STYLE_BORDER))
        *border = box->style.border;
    if (*border_width <= 0.0f && (f & OPTICS_UI_STYLE_BORDER_WIDTH))
        *border_width = box->style.border_width;
    bool no_radii = corner_radii->tl <= 0.0f && corner_radii->tr <= 0.0f &&
                    corner_radii->br <= 0.0f && corner_radii->bl <= 0.0f;
    if (no_radii && (f & OPTICS_UI_STYLE_CORNER_RADIUS) && box->style.corner_radius > 0.0f)
        *corner_radii = optics_gfx_corner_radii_uniform(box->style.corner_radius);
}

static optics_ui_node *open_flex(optics_ui *ui, optics_ui_axis axis, optics_ui_layout_opts opts) {
    if (!ui)
        return nullptr;
    /* Explicit box.id gives the container a stable, label-independent
     * identity; otherwise fall back to the sibling-sequence id. */
    optics_ui_id id =
        optics_ui__gen_id(ui, opts.box.id, nullptr, axis == OPTICS_UI_ROW ? "row" : "col");
    optics_ui_node *n = optics_ui__store_touch(ui, id);
    if (!n)
        return nullptr;
    optics_ui__link_child(ui, n); /* link into parent BEFORE pushing */
    optics_ui__node_box(ui, n, &opts.box);
    n->is_container = true;
    n->axis = axis;
    n->align = opts.align;
    n->gap = opts.gap;
    n->pad = optics_ui__insets_sanitize(opts.padding);
    n->cross = opts.cross;
    n->wrap = opts.wrap;
    n->row_gap = opts.row_gap > 0.0f ? opts.row_gap : opts.gap;

    optics_gfx_color bg = opts.bg;
    optics_gfx_color border = opts.border;
    float border_width = opts.border_width;
    optics_gfx_corner_radii radii = opts.corner_radii;
    container_surface_atoms(&opts.box, &bg, &border, &border_width, &radii);
    emit_container_surface(ui, n, bg, radii, opts.corner_curvature, border, border_width,
                           opts.border_edges, opts.shadow);

    optics_ui__open_container_push(ui, n);
    return n;
}

void optics_ui_row_begin(optics_ui *ui, const optics_ui_layout_opts *opts) {
    optics_ui_layout_opts default_opts = {.gap = ui ? ui->theme.gap : 0,
                                          .cross = OPTICS_UI_STRETCH};
    open_flex(ui, OPTICS_UI_ROW, opts ? *opts : default_opts);
}
void optics_ui_row_end(optics_ui *ui) {
    optics_ui__open_container_pop(ui);
}
void optics_ui_column_begin(optics_ui *ui, const optics_ui_layout_opts *opts) {
    optics_ui_layout_opts default_opts = {.gap = ui ? ui->theme.gap : 0,
                                          .cross = OPTICS_UI_STRETCH};
    open_flex(ui, OPTICS_UI_COLUMN, opts ? *opts : default_opts);
}
void optics_ui_column_end(optics_ui *ui) {
    optics_ui__open_container_pop(ui);
}

void optics_ui_wrap_begin(optics_ui *ui, const optics_ui_layout_opts *opts) {
    optics_ui_layout_opts default_opts = {
        .gap = ui ? ui->theme.gap : 0, .cross = OPTICS_UI_START, .wrap = true};
    optics_ui_layout_opts o = opts ? *opts : default_opts;
    o.wrap = true;
    open_flex(ui, OPTICS_UI_ROW, o);
}
void optics_ui_wrap_end(optics_ui *ui) {
    optics_ui__open_container_pop(ui);
}

static optics_ui_node *open_stack(optics_ui *ui, optics_ui_layout_opts opts) {
    if (!ui)
        return nullptr;
    optics_ui_id id = optics_ui__gen_id(ui, opts.box.id, nullptr, "stack");
    optics_ui_node *n = optics_ui__store_touch(ui, id);
    if (!n)
        return nullptr;
    optics_ui__link_child(ui, n);
    optics_ui__node_box(ui, n, &opts.box);
    n->is_container = true;
    n->is_stack = true;
    n->align = opts.align;
    n->cross = opts.cross;
    n->pad = optics_ui__insets_sanitize(opts.padding);

    optics_gfx_color bg = opts.bg;
    optics_gfx_color border = opts.border;
    float border_width = opts.border_width;
    optics_gfx_corner_radii radii = opts.corner_radii;
    container_surface_atoms(&opts.box, &bg, &border, &border_width, &radii);
    emit_container_surface(ui, n, bg, radii, opts.corner_curvature, border, border_width,
                           opts.border_edges, opts.shadow);

    optics_ui__open_container_push(ui, n);
    return n;
}

void optics_ui_stack_begin(optics_ui *ui, const optics_ui_layout_opts *opts) {
    /* Stack layers wrap their intrinsic content by default (Start) so overlays
     * such as badges and HUD pills do not stretch across the underlying canvas;
     * callers wanting full-bleed layers pass explicit dimensions or Stretch. */
    optics_ui_layout_opts default_opts = {.cross = OPTICS_UI_START};
    open_stack(ui, opts ? *opts : default_opts);
}
void optics_ui_stack_end(optics_ui *ui) {
    optics_ui__open_container_pop(ui);
}

static optics_ui_node *open_grid(optics_ui *ui, optics_ui_grid_opts opts) {
    if (!ui)
        return nullptr;
    optics_ui_id id = optics_ui__gen_id(ui, opts.box.id, nullptr, "grid");
    optics_ui_node *n = optics_ui__store_touch(ui, id);
    if (!n)
        return nullptr;
    optics_ui__link_child(ui, n);
    optics_ui__node_box(ui, n, &opts.box);
    n->is_container = true;
    n->is_grid = true;
    n->grid_columns = opts.columns > 0 ? (uint32_t)opts.columns : 1;
    n->gap = opts.col_gap >= 0.0f ? opts.col_gap : 0.0f;
    n->grid_row_gap = opts.row_gap >= 0.0f ? opts.row_gap : 0.0f;
    n->grid_row_height = opts.row_height >= 0.0f ? opts.row_height : 0.0f;
    n->pad = optics_ui__insets_sanitize(opts.padding);
    n->align = opts.align;
    n->cross = opts.cross != 0 ? opts.cross : OPTICS_UI_STRETCH;

    optics_gfx_color bg = opts.bg;
    optics_gfx_color border = opts.border;
    float border_width = opts.border_width;
    optics_gfx_corner_radii radii = opts.corner_radii;
    container_surface_atoms(&opts.box, &bg, &border, &border_width, &radii);
    emit_container_surface(ui, n, bg, radii, opts.corner_curvature, border, border_width,
                           opts.border_edges, opts.shadow);

    optics_ui__open_container_push(ui, n);
    return n;
}

void optics_ui_grid_begin(optics_ui *ui, const optics_ui_grid_opts *opts) {
    optics_ui_grid_opts default_opts = {
        .columns = 1,
        .col_gap = ui ? ui->theme.gap : 0,
        .row_gap = ui ? ui->theme.gap : 0,
        .cross = OPTICS_UI_STRETCH,
    };
    open_grid(ui, opts ? *opts : default_opts);
}
void optics_ui_grid_end(optics_ui *ui) {
    optics_ui__open_container_pop(ui);
}

void optics_ui_close(optics_ui *ui) {
    optics_ui__open_container_pop(ui);
}

optics_ui_response optics_ui_pressable_begin(optics_ui *ui, const optics_ui_pressable_opts *opts) {
    optics_ui_response empty = {};
    if (!ui)
        return empty;

    optics_ui_pressable_opts default_opts = {};
    if (!opts)
        opts = &default_opts;

    optics_ui_layout_opts lopts = opts->layout;

    optics_ui_node *n =
        open_flex(ui, opts->axis == OPTICS_UI_COLUMN ? OPTICS_UI_COLUMN : OPTICS_UI_ROW, lopts);
    if (!n)
        return empty;

    bool disabled = lopts.box.disabled;
    for (optics_ui_node *parent = n->parent; parent; parent = parent->parent)
        disabled = disabled || parent->box_disabled;
    optics_ui_response r = optics_ui__interact(ui, n, true, !opts->skip_tab, disabled);
    if (opts->mouse_button == OPTICS_UI_MOUSE_RIGHT)
        r.clicked = r.right_clicked;
    else if (opts->mouse_button == OPTICS_UI_MOUSE_MIDDLE)
        r.clicked = r.middle_clicked;
    uint32_t sem_flags =
        (r.focused ? OPTICS_UI_A11Y_FOCUSED : 0) | (disabled ? OPTICS_UI_A11Y_DISABLED : 0);
    optics_ui__node_semantics(ui, n, OPTICS_UI_ROLE_BUTTON, opts->label ? opts->label : "", nullptr,
                              sem_flags);

    /* Wash and ring colours honour explicitly set style atoms (scope stack,
     * then the per-call box style) so a caller can suppress them; unset
     * atoms keep the theme tokens. The box style is read, not drained. */
    optics_ui_style scope = optics_ui__style_scope_merged(ui);
    optics_ui_style eff = optics_ui__style_merge(&scope, &lopts.box.style);
    optics_gfx_color hover_col =
        (eff.fields & OPTICS_UI_STYLE_BG_HOVER) ? eff.bg_hover : ui->theme.color_hover;
    optics_gfx_color pressed_col =
        (eff.fields & OPTICS_UI_STYLE_BG_PRESSED) ? eff.bg_pressed : ui->theme.color_active;
    optics_gfx_color ring_col =
        (eff.fields & OPTICS_UI_STYLE_ACCENT) ? eff.accent : ui->theme.color_accent;
    /* Pointer focus (a click) leaves no wash or ring behind; only keyboard
     * traversal marks the focused pressable (ADR-0058). */
    bool focus_visible = (r.state & OPTICS_UI_STATE_FOCUS_VISIBLE) != 0;

    if (!disabled) {
        float dt = ui->input.dt_seconds;
        n->hover_t = optics_ui__approach(ui, n->hover_t, (r.hovered || focus_visible) ? 1.0f : 0.0f,
                                         dt, 14.0f);
        n->active_t =
            optics_ui__approach(ui, n->active_t, (ui->active_id == n->id) ? 1.0f : 0.0f, dt, 18.0f);
    }

    if (n->hover_t > 0.001f || n->active_t > 0.001f) {
        optics_gfx_color transparent = optics_gfx_color_rgba(0, 0, 0, 0);
        optics_gfx_color hover_wash =
            optics_ui__lerp_color(transparent, hover_col, n->hover_t * 0.72f);
        optics_gfx_color wash = optics_ui__lerp_color(hover_wash, pressed_col, n->active_t);
        if ((wash >> 24) != 0) {
            optics_ui__drawlist_push(
                ui, n,
                (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                                     .rel = {0, 0, 0, 0},
                                     .color = wash,
                                     .corner_radii = lopts.corner_radii,
                                     .corner_curvature = lopts.corner_curvature});
        }
    }
    if (focus_visible && (ring_col >> 24) != 0) {
        float bw = ui->theme.border_width > 0.0f ? ui->theme.border_width : 1.5f;
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_BORDER,
                                                      .rel = {0, 0, 0, 0},
                                                      .color = ring_col,
                                                      .corner_radii = lopts.corner_radii,
                                                      .corner_curvature = lopts.corner_curvature,
                                                      .width = bw});
    }

    r.hover_t = n->hover_t;
    r.active_t = n->active_t;
    ui->last_response = r;
    return r;
}

void optics_ui_pressable_end(optics_ui *ui) {
    if (ui)
        optics_ui_close(ui);
}

/* Record the frame's hovered tooltip intent. The actual placed node is built
 * once at optics_ui_end (optics_ui__tooltip_emit) in OPTICS_UI_BAND_TOOLTIP
 * so only the winning hovered widget advances dwell and all tooltips
 * flow through the single placement tree
 * (ADR-0060, ADR-0229). */
static void optics_ui__tooltip_arm(optics_ui *ui, optics_ui_node *anchor_node, const char *text) {
    ui->tooltip.active = true;
    ui->tooltip.text = optics_ui__arena_strndup(ui, text, strlen(text));
    ui->tooltip.anchor_node = anchor_node;
    ui->tooltip.opacity = ui->opacity;
    ui->tooltip.has_frame_clip = ui->clip_depth > 0;
    ui->tooltip.frame_clip = ui->clip;
    ui->tooltip.text_family = ui->text_family;
}

void optics_ui__tooltip_emit(optics_ui *ui) {
    if (!ui)
        return;
    ui->tooltip.node = nullptr;
    if (!ui->tooltip.active || !ui->tooltip.text || !ui->tooltip.text[0]) {
        ui->tooltip_dwell = (typeof(ui->tooltip_dwell)){};
        return;
    }

    /* The first delta predates entry. Sample the pointer only on reveal, even
     * when multiple nested boxes offered a tooltip during this build. */
    const uint64_t owner = ui->tooltip.anchor_node->incarnation;
    if (ui->tooltip_dwell.owner != owner) {
        ui->tooltip_dwell = (typeof(ui->tooltip_dwell)){.owner = owner};
        return;
    }
    if (ui->tooltip_dwell.elapsed < OPTICS_UI_TOOLTIP_DELAY) {
        const float dt = ui->input.dt_seconds;
        if (isfinite(dt) && dt > 0.0f)
            ui->tooltip_dwell.elapsed += dt;
        if (ui->tooltip_dwell.elapsed < OPTICS_UI_TOOLTIP_DELAY)
            return;
        ui->tooltip_dwell.cursor = ui->input.cursor;
    }

    /* Isolate build state so dangling caller scopes/modifiers never corrupt
     * the synthesized tooltip and the tooltip never alters caller queries. */
    const uint32_t saved_id_top = ui->id_top;
    const uint32_t saved_style_top = ui->style_top;
    const float saved_opacity = ui->opacity;
    const optics_gfx_rect saved_clip = ui->clip;
    const uint32_t saved_clip_depth = ui->clip_depth;
    const uint32_t saved_clip_overflow = ui->clip_overflow;
    const int saved_text_family = ui->text_family;
    const bool saved_feedback_suppressed = ui->feedback_suppressed;
    optics_ui_node *const saved_last_node = ui->last_node;
    const optics_ui_response saved_last_response = ui->last_response;
    const bool saved_have_flex = ui->have_next_flex;
    const bool saved_have_size = ui->have_next_size;
    const bool saved_have_col_span = ui->have_next_col_span;
    const bool saved_have_row_span = ui->have_next_row_span;
    const bool saved_have_grid_pos = ui->have_next_grid_pos;
    const bool saved_next_disabled = ui->next_disabled;
    const bool saved_next_error = ui->next_error;
    const char *const saved_next_placeholder = ui->next_placeholder;
    const optics_ui_style saved_next_style = ui->next_style;

    ui->id_top = 1;
    ui->style_top = 0;
    ui->opacity = ui->tooltip.opacity;
    ui->text_family = ui->tooltip.text_family;
    ui->feedback_suppressed = true;
    ui->have_next_flex = ui->have_next_size = false;
    ui->have_next_col_span = ui->have_next_row_span = ui->have_next_grid_pos = false;
    ui->next_disabled = false;
    ui->next_error = false;
    ui->next_placeholder = nullptr;
    ui->next_style = optics_ui_style_init();
    ui->clip_overflow = 0;
    if (ui->tooltip.has_frame_clip) {
        ui->clip_depth = 1;
        ui->clip = ui->tooltip.frame_clip;
    } else {
        ui->clip_depth = 0;
    }

    /* Stay in BAND_TOOLTIP (above MODAL, below NOTIFY), unless the anchor
     * itself lives inside a higher band (such as BAND_NOTIFY for toasts or
     * DevTools), in which case promote so the tooltip paints above its owner
     * while remaining hit-transparent via OPTICS_UI_PLACE_TOOLTIP. */
    optics_ui_band band = OPTICS_UI_BAND_TOOLTIP;
    for (const optics_ui_node *p = ui->tooltip.anchor_node; p; p = p->parent) {
        if (p->place == OPTICS_UI_PLACE_ABS) {
            if (p->band > band)
                band = p->band;
            break;
        }
    }

    const float pad_x = 8.0f;
    const float pad_y = 5.0f;
    float avail_w = ui->input.display_size.x;
    if (ui->tooltip.has_frame_clip && ui->tooltip.frame_clip.w > 0.0f) {
        avail_w =
            avail_w > 0.0f ? fminf(avail_w, ui->tooltip.frame_clip.w) : ui->tooltip.frame_clip.w;
    }
    float box_max_w = OPTICS_UI_TOOLTIP_MAX_WIDTH;
    if (avail_w > 0.0f) {
        const float budget = avail_w - 2.0f * OPTICS_UI_TOOLTIP_MARGIN;
        if (budget > 0.0f && budget < box_max_w)
            box_max_w = budget;
        else if (budget <= 0.0f && avail_w < box_max_w)
            box_max_w = avail_w;
    }
    const float label_max_w = fmaxf(box_max_w - 2.0f * pad_x, 1.0f);

    const optics_ui_theme *t = &ui->theme;
    const optics_gfx_color bg = t->color_surface_elevated ? t->color_surface_elevated : t->color_bg;
    optics_ui_shadow shadow = {};
    if (t->shadow_overlay.blur > 0.0f && (t->shadow_overlay.color >> 24) != 0) {
        shadow = (optics_ui_shadow){
            .offset_x = t->shadow_overlay.offset_x * 0.5f,
            .offset_y = t->shadow_overlay.offset_y * 0.5f,
            .blur = t->shadow_overlay.blur * 0.5f,
            .spread = t->shadow_overlay.spread * 0.5f,
            .color = t->shadow_overlay.color,
        };
    }

    const optics_ui_place_opts po = {
        .band = band,
        .mode = OPTICS_UI_PLACE_TOOLTIP,
        .anchor_align = OPTICS_UI_START,
        /* The solver adds its usual gap on either side of this exclusion zone. */
        .rect = {.x = ui->tooltip_dwell.cursor.x + OPTICS_UI_TOOLTIP_OFFSET_X,
                 .y = ui->tooltip_dwell.cursor.y -
                      (OPTICS_UI_TOOLTIP_OFFSET_Y - OPTICS_UI_TOOLTIP_GAP),
                 .h = 2.0f * (OPTICS_UI_TOOLTIP_OFFSET_Y - OPTICS_UI_TOOLTIP_GAP)},
        .bounds = ui->tooltip.has_frame_clip ? ui->tooltip.frame_clip : (optics_gfx_rect){},
        .transient = false,
        .interactive = false,
        .layout =
            {
                .box = {.id = "##optics_tooltip"},
                .padding = optics_ui_insets_xy(pad_x, pad_y),
                .cross = OPTICS_UI_START,
                .bg = bg,
                .corner_radii = optics_gfx_corner_radii_uniform(t->corner_radius),
                .border = t->color_border,
                .border_width = t->border_width,
                .shadow = shadow,
            },
    };
    if (optics_ui_place_begin(ui, &po)) {
        optics_ui_node *panel = optics_ui__open_container(ui);
        if (panel) {
            panel->pinned = true;
            panel->semantics = (optics_ui_semantics){};
            ui->tooltip.node = panel;
        }
        const float font_size = t->font_size > 0.0f ? t->font_size * 0.85f : 12.0f;
        (void)optics_ui_label(ui,
                              &(optics_ui_label_opts){
                                  .box = {.id = "##optics_tooltip_text", .max_width = label_max_w},
                                  .text = ui->tooltip.text,
                                  .size = font_size,
                                  .wrap = true,
                              });
        if (ui->last_node && ui->last_node != panel) {
            ui->last_node->pinned = true;
            ui->last_node->semantics = (optics_ui_semantics){};
        }
        optics_ui_place_end(ui);
    }

    ui->id_top = saved_id_top;
    ui->style_top = saved_style_top;
    ui->opacity = saved_opacity;
    ui->clip = saved_clip;
    ui->clip_depth = saved_clip_depth;
    ui->clip_overflow = saved_clip_overflow;
    ui->text_family = saved_text_family;
    ui->feedback_suppressed = saved_feedback_suppressed;
    ui->last_node = saved_last_node;
    ui->last_response = saved_last_response;
    ui->have_next_flex = saved_have_flex;
    ui->have_next_size = saved_have_size;
    ui->have_next_col_span = saved_have_col_span;
    ui->have_next_row_span = saved_have_row_span;
    ui->have_next_grid_pos = saved_have_grid_pos;
    ui->next_disabled = saved_next_disabled;
    ui->next_error = saved_next_error;
    ui->next_placeholder = saved_next_placeholder;
    ui->next_style = saved_next_style;
}

void optics_ui__node_box(optics_ui *ui, optics_ui_node *n, const optics_ui_box *box) {
    n->min_w = box->min_width;
    n->max_w = box->max_width;
    n->min_h = box->min_height;
    n->max_h = box->max_height;
    if (box->col_span > 0)
        n->col_span = (uint32_t)box->col_span;
    if (box->row_span > 0)
        n->row_span = (uint32_t)box->row_span;
    if (box->grid_col > 0)
        n->grid_col = box->grid_col;
    if (box->grid_row > 0)
        n->grid_row = box->grid_row;
    if (box->align != 0)
        n->align = box->align;
    if (box->cross != 0)
        n->cross = box->cross;
    n->box_disabled = box->disabled;
    if (isfinite(box->flex) && box->flex > 0.0f)
        n->flex_grow = box->flex;
    if (box->width > 0)
        n->fixed_w = box->width;
    if (box->height > 0)
        n->fixed_h = box->height;
    if (box->tooltip && box->tooltip[0]) {
        if (!n->semantics.description)
            optics_ui__node_describe(ui, n, box->tooltip);
        if (!ui->tooltip.suppressed && n->has_prev &&
            optics_ui__point_in(ui->input.cursor, n->prev_rect) &&
            !optics_ui__point_clipped_by_scroll(n, ui->input.cursor) &&
            !optics_ui__widget_occluded(ui, n)) {
            optics_ui__tooltip_arm(ui, n, box->tooltip);
        }
    }
}

void optics_ui_space_between(optics_ui *ui) {
    optics_ui_node *n = ui ? optics_ui__open_container(ui) : nullptr;
    if (n)
        n->space_between = true;
}

void optics_ui_fit(optics_ui *ui) {
    optics_ui_node *n = ui ? optics_ui__open_container(ui) : nullptr;
    if (n)
        n->fit = true;
}

/* Positional layout hints for the next node (widget or container). */
void optics_ui_flex(optics_ui *ui, float grow) {
    if (!ui)
        return;
    ui->next_flex = grow;
    ui->have_next_flex = true;
}
void optics_ui_size(optics_ui *ui, float w, float h) {
    if (!ui)
        return;
    ui->next_w = w;
    ui->next_h = h;
    ui->have_next_size = true;
}
void optics_ui_col_span(optics_ui *ui, uint32_t span) {
    if (!ui)
        return;
    ui->next_col_span = span > 0 ? span : 1;
    ui->have_next_col_span = true;
}
void optics_ui_row_span(optics_ui *ui, uint32_t span) {
    if (!ui)
        return;
    ui->next_row_span = span > 0 ? span : 1;
    ui->have_next_row_span = true;
}
void optics_ui_grid_at(optics_ui *ui, int32_t col, int32_t row) {
    if (!ui)
        return;
    ui->next_grid_col = col;
    ui->next_grid_row = row;
    ui->have_next_grid_pos = true;
}

void optics_ui__apply_box(optics_ui *ui, optics_ui_box box) {
    if (box.flex != 0.0f) {
        if (isfinite(box.flex) && box.flex > 0.0f) {
            ui->next_flex = box.flex;
            ui->have_next_flex = true;
        }
    }
    if (box.width != 0.0f || box.height != 0.0f) {
        float w = isfinite(box.width) && box.width > 0.0f ? box.width : 0.0f;
        float h = isfinite(box.height) && box.height > 0.0f ? box.height : 0.0f;
        ui->next_w = w;
        ui->next_h = h;
        ui->have_next_size = (w > 0.0f || h > 0.0f);
    }
    if (box.col_span > 0) {
        ui->next_col_span = (uint32_t)box.col_span;
        ui->have_next_col_span = true;
    }
    if (box.row_span > 0) {
        ui->next_row_span = (uint32_t)box.row_span;
        ui->have_next_row_span = true;
    }
    if (box.grid_col > 0 || box.grid_row > 0) {
        ui->next_grid_col = box.grid_col;
        ui->next_grid_row = box.grid_row;
        ui->have_next_grid_pos = true;
    }
    if (box.disabled)
        ui->next_disabled = true;
    if (box.error)
        ui->next_error = true;
    /* Per-call style atoms (ADR-0061): staged unconditionally; a zero
     * fields mask is a no-op in the cascade merge, so the box's zeroed
     * default needs no guard flag. Drained by optics_ui__style_effective. */
    ui->next_style = box.style;
}

void optics_ui_spacer(optics_ui *ui, float size) {
    if (!ui)
        return;
    /* a leaf with a fixed main-axis extent and no draw commands */
    optics_ui_node *parent = optics_ui__open_container(ui);
    optics_ui_id id = optics_ui__gen_container_id(ui, "spacer"); /* sibling-seq unique */
    optics_ui_node *n = optics_ui__store_touch(ui, id);
    if (!n)
        return;
    optics_ui__link_child(ui, n);
    n->is_container = false;
    bool row = parent && parent->axis == OPTICS_UI_ROW;
    n->fixed_w = row ? size : 0;
    n->fixed_h = row ? 0 : size;
    n->measured = (optics_gfx_point){n->fixed_w, n->fixed_h};
}
