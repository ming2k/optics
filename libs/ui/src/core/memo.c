/*
 * memo.c — retained subtree memoization for immediate-mode UI frames.
 *
 * Allows a caller to wrap a subtree in `optics_ui_memo_begin` /
 * `optics_ui_memo_end` keyed by a caller-supplied `version`. On cache hit,
 * the caller's build closure is skipped completely and the cached pre-order
 * subtree snapshot is replayed directly into `ui->store` and `ui->arena` with
 * zero steady-state heap allocations.
 */

#include "../internal.h"
#include "../render/drawlist.h"
#include "../store/node.h"

#define OPTICS_UI_MEMO_STR_NONE UINT32_MAX

typedef struct optics_ui__memo_node {
    optics_ui_id id;
    int32_t parent_idx; /* -1 = direct child of memo container */

    /* Layout inputs */
    bool is_container;
    bool is_scroll;
    bool scroll_anchor_end;
    bool is_grid;
    bool is_stack;
    bool wrap;
    optics_ui_button_join button_join;
    float row_gap;
    optics_ui_place place;
    optics_ui_band band;
    optics_ui_place_mode mode;
    optics_ui_align place_align;
    optics_gfx_rect place_rect;
    optics_gfx_rect place_bounds;
    bool has_place_bounds;
    bool place_unclamped;
    bool transient;
    bool interactive;
    optics_ui_axis axis;
    float gap;
    optics_ui_insets pad;
    optics_ui_align cross;
    optics_ui_align align;
    bool space_between;
    bool fit;
    bool box_disabled;
    uint32_t grid_columns;
    float grid_row_gap;
    float grid_row_height;
    uint32_t col_span;
    uint32_t row_span;
    int32_t grid_col;
    int32_t grid_row;
    float flex_grow;
    float fixed_w, fixed_h;
    float min_w, max_w;
    float min_h, max_h;
    float scroll_x, scroll_y;
    float scroll_gutter;
    float opacity;
    bool has_frame_clip;
    optics_gfx_rect frame_clip;
    optics_ui_cursor_hint cursor_hint;
    bool has_cursor_hint;
    optics_gfx_point measured;

    /* Draw command slice in memo->cmds */
    uint32_t cmd_start;
    uint32_t cmd_count;

    /* Accessibility semantics (strings stored as offsets into memo->strings) */
    optics_ui_semantics semantics;
    uint32_t sem_name_off;
    uint32_t sem_value_off;
    uint32_t sem_desc_off;
} optics_ui__memo_node;

struct optics_ui__memo_cache {
    bool valid;
    uint64_t version;
    float scale;
    float text_scale;
    float opacity;
    int text_family;
    uint32_t font_epoch;
    optics_ui_cursor_policy control_cursor_policy;
    uint64_t theme_hash;

    optics_ui__memo_node *nodes;
    uint32_t node_count;
    uint32_t node_cap;

    optics_ui_draw_cmd *cmds;
    uint32_t *cmd_text_off;
    uint32_t cmd_count;
    uint32_t cmd_cap;

    char *strings;
    uint32_t str_len;
    uint32_t str_cap;
};

static void fnv1a_mix(uint64_t *h, const void *data, size_t n) {
    const unsigned char *p = (const unsigned char *)data;
    uint64_t v = *h;
    for (size_t i = 0; i < n; i++) {
        v ^= p[i];
        v *= 1099511628211ull;
    }
    *h = v;
}

#define MEMO_HASH_FIELD(h, f) fnv1a_mix(&(h), &(f), sizeof(f))

static uint64_t hash_theme(const optics_ui_theme *t) {
    uint64_t h = 14695981039346656037ull;
    MEMO_HASH_FIELD(h, t->color_bg);
    MEMO_HASH_FIELD(h, t->color_fg);
    MEMO_HASH_FIELD(h, t->color_accent);
    MEMO_HASH_FIELD(h, t->color_border);
    MEMO_HASH_FIELD(h, t->color_hover);
    MEMO_HASH_FIELD(h, t->color_active);
    MEMO_HASH_FIELD(h, t->color_disabled);
    MEMO_HASH_FIELD(h, t->color_error);
    MEMO_HASH_FIELD(h, t->color_surface);
    MEMO_HASH_FIELD(h, t->color_surface_sunken);
    MEMO_HASH_FIELD(h, t->color_surface_elevated);
    MEMO_HASH_FIELD(h, t->padding);
    MEMO_HASH_FIELD(h, t->gap);
    MEMO_HASH_FIELD(h, t->corner_radius);
    MEMO_HASH_FIELD(h, t->border_width);
    MEMO_HASH_FIELD(h, t->font);
    MEMO_HASH_FIELD(h, t->font_size);
    MEMO_HASH_FIELD(h, t->icon_size);
    MEMO_HASH_FIELD(h, t->font_size_title);
    MEMO_HASH_FIELD(h, t->font_size_h1);
    MEMO_HASH_FIELD(h, t->font_size_h2);
    MEMO_HASH_FIELD(h, t->font_size_h3);
    MEMO_HASH_FIELD(h, t->font_weight);
    MEMO_HASH_FIELD(h, t->font_weight_bold);
    MEMO_HASH_FIELD(h, t->scrollbar_width);
    MEMO_HASH_FIELD(h, t->scrollbar_radius);
    MEMO_HASH_FIELD(h, t->scrollbar_min_thumb_h);
    MEMO_HASH_FIELD(h, t->scrollbar_edge_inset);
    MEMO_HASH_FIELD(h, t->scrollbar_content_gap);
    MEMO_HASH_FIELD(h, t->color_scrollbar_track);
    MEMO_HASH_FIELD(h, t->color_scrollbar_thumb);
    MEMO_HASH_FIELD(h, t->color_scrollbar_thumb_hover);
    MEMO_HASH_FIELD(h, t->color_scrollbar_thumb_active);
    MEMO_HASH_FIELD(h, t->scrollbar_auto_hide);
    MEMO_HASH_FIELD(h, t->slider_track_thickness);
    MEMO_HASH_FIELD(h, t->slider_knob_size);
    MEMO_HASH_FIELD(h, t->color_slider_track);
    MEMO_HASH_FIELD(h, t->color_slider_fill);
    MEMO_HASH_FIELD(h, t->color_slider_knob);
    MEMO_HASH_FIELD(h, t->color_success);
    MEMO_HASH_FIELD(h, t->color_warning);
    MEMO_HASH_FIELD(h, t->shadow_overlay);
    MEMO_HASH_FIELD(h, t->focus_ring_width);
    return h;
}

#undef MEMO_HASH_FIELD

static void memo_release_refs(optics_ui__memo_cache *m) {
    if (!m || !m->cmds)
        return;
    for (uint32_t i = 0; i < m->cmd_count; i++) {
        const optics_ui_draw_cmd *c = &m->cmds[i];
        if (c->kind == OPTICS_UI_DRAW_IMAGE && c->image)
            optics_gfx_image_release(c->image);
        else if (c->kind == OPTICS_UI_DRAW_DISPLAY_LIST && c->display_list)
            optics_gfx_display_list_release((optics_gfx_display_list *)c->display_list);
    }
}

void optics_ui__memo_free(optics_ui *ui, optics_ui__memo_cache *m) {
    if (!m)
        return;
    memo_release_refs(m);
    optics_ui__free(ui, m->nodes);
    optics_ui__free(ui, m->cmds);
    optics_ui__free(ui, m->cmd_text_off);
    optics_ui__free(ui, m->strings);
    optics_ui__free(ui, m);
}

static uint32_t memo_grow_cap(uint32_t cur, uint32_t initial, uint32_t need) {
    uint32_t cap = cur ? cur : initial;
    while (cap < need) {
        if (cap > UINT32_MAX / 2u)
            return need;
        cap *= 2u;
    }
    return cap;
}

static bool memo_ensure_nodes(optics_ui *ui, optics_ui__memo_cache *m, uint32_t need) {
    if (need <= m->node_cap)
        return true;
    uint32_t cap = memo_grow_cap(m->node_cap, 16u, need);
    optics_ui__memo_node *buf = optics_ui__alloc(ui, (size_t)cap * sizeof *buf);
    if (!buf)
        return false;
    if (m->nodes && m->node_count)
        memcpy(buf, m->nodes, (size_t)m->node_count * sizeof *buf);
    optics_ui__free(ui, m->nodes);
    m->nodes = buf;
    m->node_cap = cap;
    return true;
}

static bool memo_ensure_cmds(optics_ui *ui, optics_ui__memo_cache *m, uint32_t need) {
    if (need <= m->cmd_cap)
        return true;
    uint32_t cap = memo_grow_cap(m->cmd_cap, 32u, need);
    optics_ui_draw_cmd *cmds = optics_ui__alloc(ui, (size_t)cap * sizeof *cmds);
    uint32_t *offs = optics_ui__alloc(ui, (size_t)cap * sizeof *offs);
    if (!cmds || !offs) {
        optics_ui__free(ui, cmds);
        optics_ui__free(ui, offs);
        return false;
    }
    if (m->cmds && m->cmd_count)
        memcpy(cmds, m->cmds, (size_t)m->cmd_count * sizeof *cmds);
    if (m->cmd_text_off && m->cmd_count)
        memcpy(offs, m->cmd_text_off, (size_t)m->cmd_count * sizeof *offs);
    optics_ui__free(ui, m->cmds);
    optics_ui__free(ui, m->cmd_text_off);
    m->cmds = cmds;
    m->cmd_text_off = offs;
    m->cmd_cap = cap;
    return true;
}

static uint32_t memo_intern_str(optics_ui *ui, optics_ui__memo_cache *m, const char *s, bool *ok) {
    if (!s)
        return OPTICS_UI_MEMO_STR_NONE;
    size_t len = strlen(s) + 1u;
    if (len > UINT32_MAX - m->str_len) {
        *ok = false;
        return OPTICS_UI_MEMO_STR_NONE;
    }
    uint32_t need = m->str_len + (uint32_t)len;
    if (need > m->str_cap) {
        uint32_t cap = memo_grow_cap(m->str_cap, 256u, need);
        char *buf = optics_ui__alloc(ui, cap);
        if (!buf) {
            *ok = false;
            return OPTICS_UI_MEMO_STR_NONE;
        }
        if (m->strings && m->str_len)
            memcpy(buf, m->strings, m->str_len);
        optics_ui__free(ui, m->strings);
        m->strings = buf;
        m->str_cap = cap;
    }
    uint32_t off = m->str_len;
    memcpy(m->strings + off, s, len);
    m->str_len = need;
    return off;
}

static bool memo_capture_node(optics_ui *ui, optics_ui__memo_cache *m, const optics_ui_node *n,
                              int32_t parent_idx) {
    if (!memo_ensure_nodes(ui, m, m->node_count + 1u))
        return false;
    uint32_t idx = m->node_count++;
    optics_ui__memo_node *dst = &m->nodes[idx];
    *dst = (optics_ui__memo_node){
        .id = n->id,
        .parent_idx = parent_idx,
        .is_container = n->is_container,
        .is_scroll = n->is_scroll,
        .scroll_anchor_end = n->scroll_anchor_end,
        .is_grid = n->is_grid,
        .is_stack = n->is_stack,
        .wrap = n->wrap,
        .button_join = n->button_join,
        .row_gap = n->row_gap,
        .place = n->place,
        .band = n->band,
        .mode = n->mode,
        .place_align = n->place_align,
        .place_rect = n->place_rect,
        .place_bounds = n->place_bounds,
        .has_place_bounds = n->has_place_bounds,
        .place_unclamped = n->place_unclamped,
        .transient = n->transient,
        .interactive = n->interactive,
        .axis = n->axis,
        .gap = n->gap,
        .pad = n->pad,
        .cross = n->cross,
        .align = n->align,
        .space_between = n->space_between,
        .fit = n->fit,
        .box_disabled = n->box_disabled,
        .grid_columns = n->grid_columns,
        .grid_row_gap = n->grid_row_gap,
        .grid_row_height = n->grid_row_height,
        .col_span = n->col_span,
        .row_span = n->row_span,
        .grid_col = n->grid_col,
        .grid_row = n->grid_row,
        .flex_grow = n->flex_grow,
        .fixed_w = n->fixed_w,
        .fixed_h = n->fixed_h,
        .min_w = n->min_w,
        .max_w = n->max_w,
        .min_h = n->min_h,
        .max_h = n->max_h,
        .scroll_x = n->scroll_x,
        .scroll_y = n->scroll_y,
        .scroll_gutter = n->scroll_gutter,
        .opacity = n->opacity,
        .has_frame_clip = n->has_frame_clip,
        .frame_clip = n->frame_clip,
        .cursor_hint = n->cursor_hint,
        .has_cursor_hint = n->has_cursor_hint,
        .measured = n->measured,
        .cmd_start = m->cmd_count,
        .cmd_count = n->cmd_count,
        .semantics = n->semantics,
        .sem_name_off = OPTICS_UI_MEMO_STR_NONE,
        .sem_value_off = OPTICS_UI_MEMO_STR_NONE,
        .sem_desc_off = OPTICS_UI_MEMO_STR_NONE,
    };

    bool ok = true;
    dst->sem_name_off = memo_intern_str(ui, m, n->semantics.name, &ok);
    dst->sem_value_off = memo_intern_str(ui, m, n->semantics.value, &ok);
    dst->sem_desc_off = memo_intern_str(ui, m, n->semantics.description, &ok);
    if (!ok)
        return false;
    /* Clear raw pointers inside the cached semantics copy; replay resolves offsets. */
    dst->semantics.name = nullptr;
    dst->semantics.value = nullptr;
    dst->semantics.description = nullptr;

    if (n->cmd_count > 0) {
        if (!memo_ensure_cmds(ui, m, m->cmd_count + n->cmd_count))
            return false;
        for (uint32_t i = 0; i < n->cmd_count; i++) {
            optics_ui_draw_cmd c = n->cmds[i];
            uint32_t text_off = OPTICS_UI_MEMO_STR_NONE;
            if (c.kind == OPTICS_UI_DRAW_TEXT && c.text) {
                text_off = memo_intern_str(ui, m, c.text, &ok);
                if (!ok)
                    return false;
                c.text = nullptr;
            } else if (c.kind == OPTICS_UI_DRAW_IMAGE && c.image) {
                if (optics_gfx_image_retain(c.image) != OPTICS_GFX_OK)
                    return false;
            } else if (c.kind == OPTICS_UI_DRAW_DISPLAY_LIST && c.display_list) {
                if (optics_gfx_display_list_retain((optics_gfx_display_list *)c.display_list) !=
                    OPTICS_GFX_OK) {
                    return false;
                }
            }
            m->cmds[m->cmd_count] = c;
            m->cmd_text_off[m->cmd_count] = text_off;
            m->cmd_count++;
        }
    }

    /* Recurse through children in order. Re-fetch `idx` as parent_idx (safe
     * even if `m->nodes` reallocates during recursion). */
    for (const optics_ui_node *ch = n->first_child; ch; ch = ch->next_sibling) {
        if (!memo_capture_node(ui, m, ch, (int32_t)idx))
            return false;
    }
    return true;
}

static bool point_in_rect(optics_gfx_point p, optics_gfx_rect r) {
    return r.w > 0.0f && r.h > 0.0f && p.x >= r.x && p.x <= r.x + r.w && p.y >= r.y &&
           p.y <= r.y + r.h;
}

static bool memo_can_hit(const optics_ui *ui, const optics_ui_node *m_node,
                         const optics_ui_memo_opts *opts, uint64_t theme_hash) {
    const optics_ui__memo_cache *m = m_node->memo;
    if (!m || !m->valid || opts->force_rebuild)
        return false;
    if (m->version != opts->version)
        return false;
    if (m->scale != ui->scale || m->text_scale != ui->text_scale || m->opacity != ui->opacity ||
        m->control_cursor_policy != ui->control_cursor_policy ||
        m->text_family != ui->text_family || m->font_epoch != ui->font_epoch ||
        m->theme_hash != theme_hash) {
        return false;
    }
    /* Bypass cache when pointer is inside the memoized bounds (activated
     * prev_rect, or last compiled render_rect before first activate) or when
     * focus/active/ease state lives inside the memoized subtree so interaction
     * and exit animations remain 100% live. */
    if (m_node->has_prev && point_in_rect(ui->input.cursor, m_node->prev_rect))
        return false;
    if (!m_node->has_prev && m_node->has_render_rect &&
        point_in_rect(ui->input.cursor, m_node->render_rect)) {
        return false;
    }
    if (ui->focused_id == m_node->id || ui->active_id == m_node->id)
        return false;
    if (m_node->hover_t > 0.0f || m_node->active_t > 0.0f)
        return false;

    for (uint32_t i = 0; i < m->node_count; i++) {
        optics_ui_id cid = m->nodes[i].id;
        if (ui->focused_id == cid || ui->active_id == cid)
            return false;
        const optics_ui_node *existing = optics_ui__store_find(ui, cid);
        if (!existing)
            return false;
        if (existing->hover_t > 0.0f || existing->active_t > 0.0f)
            return false;
    }
    return true;
}

static void memo_link_direct(optics_ui_node *parent, optics_ui_node *child) {
    child->parent = parent;
    child->next_sibling = nullptr;
    if (parent->last_child)
        parent->last_child->next_sibling = child;
    else
        parent->first_child = child;
    parent->last_child = child;
    parent->child_count++;
    parent->child_hash = parent->child_hash * 31u + (uint32_t)(child->id ^ (child->id >> 32));
}

static void memo_replay(optics_ui *ui, optics_ui_node *m_node, const optics_ui__memo_cache *m) {
    if (m->node_count == 0)
        return;
    optics_ui_node **replayed =
        optics_gfx_arena_alloc(&ui->arena, (size_t)m->node_count * sizeof *replayed);
    if (!replayed) {
        optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ARENA);
        return;
    }

    for (uint32_t i = 0; i < m->node_count; i++) {
        const optics_ui__memo_node *src = &m->nodes[i];
        optics_ui_node *n = optics_ui__store_touch(ui, src->id);
        replayed[i] = n;
        if (!n)
            continue;

        n->is_container = src->is_container;
        n->is_scroll = src->is_scroll;
        n->scroll_anchor_end = src->scroll_anchor_end;
        n->is_grid = src->is_grid;
        n->is_stack = src->is_stack;
        n->wrap = src->wrap;
        n->button_join = src->button_join;
        n->row_gap = src->row_gap;
        n->place = src->place;
        n->band = src->band;
        n->mode = src->mode;
        n->place_align = src->place_align;
        n->place_rect = src->place_rect;
        n->place_bounds = src->place_bounds;
        n->has_place_bounds = src->has_place_bounds;
        n->place_unclamped = src->place_unclamped;
        n->transient = src->transient;
        n->interactive = src->interactive;
        n->axis = src->axis;
        n->gap = src->gap;
        n->pad = src->pad;
        n->cross = src->cross;
        n->align = src->align;
        n->space_between = src->space_between;
        n->fit = src->fit;
        n->box_disabled = src->box_disabled;
        n->grid_columns = src->grid_columns;
        n->grid_row_gap = src->grid_row_gap;
        n->grid_row_height = src->grid_row_height;
        n->col_span = src->col_span;
        n->row_span = src->row_span;
        n->grid_col = src->grid_col;
        n->grid_row = src->grid_row;
        n->flex_grow = src->flex_grow;
        n->fixed_w = src->fixed_w;
        n->fixed_h = src->fixed_h;
        n->min_w = src->min_w;
        n->max_w = src->max_w;
        n->min_h = src->min_h;
        n->max_h = src->max_h;
        n->scroll_x = src->scroll_x;
        n->scroll_y = src->scroll_y;
        n->scroll_gutter = src->scroll_gutter;
        n->opacity = src->opacity;
        n->has_frame_clip = src->has_frame_clip;
        n->frame_clip = src->frame_clip;
        n->cursor_hint = src->cursor_hint;
        n->has_cursor_hint = src->has_cursor_hint;
        n->measured = src->measured;

        n->semantics = src->semantics;
        if (src->sem_name_off != OPTICS_UI_MEMO_STR_NONE) {
            const char *s = m->strings + src->sem_name_off;
            n->semantics.name = optics_ui__arena_strndup(ui, s, strlen(s));
        }
        if (src->sem_value_off != OPTICS_UI_MEMO_STR_NONE) {
            const char *s = m->strings + src->sem_value_off;
            n->semantics.value = optics_ui__arena_strndup(ui, s, strlen(s));
        }
        if (src->sem_desc_off != OPTICS_UI_MEMO_STR_NONE) {
            const char *s = m->strings + src->sem_desc_off;
            n->semantics.description = optics_ui__arena_strndup(ui, s, strlen(s));
        }

        optics_ui_node *parent = src->parent_idx < 0 ? m_node : replayed[src->parent_idx];
        if (parent)
            memo_link_direct(parent, n);

        for (uint32_t j = 0; j < src->cmd_count; j++) {
            uint32_t ci = src->cmd_start + j;
            optics_ui_draw_cmd c = m->cmds[ci];
            if (c.kind == OPTICS_UI_DRAW_TEXT && m->cmd_text_off[ci] != OPTICS_UI_MEMO_STR_NONE) {
                c.text = m->strings + m->cmd_text_off[ci];
            }
            optics_ui__drawlist_push(ui, n, c);
        }
    }
}

bool optics_ui_memo_begin(optics_ui *ui, const optics_ui_memo_opts *opts) {
    if (!ui || !ui->building)
        return false;
    optics_ui_memo_opts o = opts ? *opts : (optics_ui_memo_opts){};
    optics_ui_id id = optics_ui__gen_id(ui, o.id, o.label, "memo");
    optics_ui_node *n = optics_ui__store_touch(ui, id);
    if (!n)
        return false;

    optics_ui__link_child(ui, n);
    n->is_container = true;
    n->axis = OPTICS_UI_COLUMN;
    n->cross = OPTICS_UI_STRETCH;
    n->fit = true;

    uint64_t theme_hash = hash_theme(&ui->theme);
    if (memo_can_hit(ui, n, &o, theme_hash)) {
        memo_replay(ui, n, n->memo);
        return false;
    }

    if (!n->memo) {
        n->memo = optics_ui__alloc(ui, sizeof *n->memo);
        if (n->memo) {
            memset(n->memo, 0, sizeof *n->memo);
            n->memo_free = optics_ui__memo_free;
        } else {
            optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_MEMORY);
        }
    }
    if (n->memo) {
        n->memo->valid = false;
        n->memo->version = o.version;
        n->memo->scale = ui->scale;
        n->memo->text_scale = ui->text_scale;
        n->memo->opacity = ui->opacity;
        n->memo->text_family = ui->text_family;
        n->memo->font_epoch = ui->font_epoch;
        n->memo->control_cursor_policy = ui->control_cursor_policy;
        n->memo->theme_hash = theme_hash;
    }

    optics_ui__open_container_push(ui, n);
    return true;
}

void optics_ui_memo_end(optics_ui *ui) {
    if (!ui || !ui->building)
        return;
    optics_ui_node *n = optics_ui__open_container(ui);
    if (!n || !n->memo)
        return;
    optics_ui__open_container_pop(ui);

    optics_ui__memo_cache *m = n->memo;
    memo_release_refs(m);
    m->node_count = 0;
    m->cmd_count = 0;
    m->str_len = 0;

    bool ok = true;
    for (const optics_ui_node *ch = n->first_child; ch; ch = ch->next_sibling) {
        if (!memo_capture_node(ui, m, ch, -1)) {
            ok = false;
            break;
        }
    }
    if (!ok) {
        memo_release_refs(m);
        m->node_count = 0;
        m->cmd_count = 0;
        m->str_len = 0;
        m->valid = false;
        optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_MEMORY);
        return;
    }
    m->valid = true;
}
