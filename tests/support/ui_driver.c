/* ui_driver.c — semantic UI automation driver implementation. */

#include "ui_driver.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

optics_gfx_result optics_driver_open(optics_driver *d, const optics_app_headless_opts *opts) {
    if (!d || !opts)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *d = (optics_driver){};
    d->scale = (isfinite(opts->scale) && opts->scale > 0.0f) ? opts->scale : 1.0f;

    optics_gfx_result res = optics_app_headless_create(opts, &d->app);
    if (res != OPTICS_GFX_OK)
        return res;
    d->win = optics_app_headless_window(d->app);

    /* Render initial layout frame so bounds & semantic tree are live immediately. */
    res = optics_app_headless_step(d->app, 0.0f);
    if (res != OPTICS_GFX_OK) {
        optics_driver_close(d);
        return res;
    }
    return OPTICS_GFX_OK;
}

void optics_driver_close(optics_driver *d) {
    if (!d)
        return;
    optics_app_headless_destroy(d->app);
    *d = (optics_driver){};
}

optics_gfx_result optics_driver_step(optics_driver *d, float dt_seconds) {
    if (!d || !d->app)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    return optics_app_headless_step(d->app, dt_seconds);
}

typedef struct find_ctx {
    optics_window_role role;
    const char *name;
    bool found;
    optics_driver_node node;
} find_ctx;

static void find_visitor(const optics_window_semantics *s, optics_gfx_rect bounds,
                         optics_window_node_id id, optics_window_node_id parent, void *user) {
    find_ctx *ctx = user;
    if (ctx->found || !s)
        return;
    if (ctx->role != OPTICS_WINDOW_ROLE_NONE && s->role != ctx->role)
        return;
    if (ctx->name && (!s->name || strcmp(s->name, ctx->name) != 0))
        return;

    ctx->found = true;
    ctx->node = (optics_driver_node){
        .id = id,
        .parent = parent,
        .role = s->role,
        .flags = s->flags,
        .bounds = bounds,
    };
    if (s->name) {
        strncpy(ctx->node.name, s->name, sizeof ctx->node.name - 1u);
        ctx->node.name[sizeof ctx->node.name - 1u] = '\0';
    }
    if (s->value) {
        strncpy(ctx->node.value, s->value, sizeof ctx->node.value - 1u);
        ctx->node.value[sizeof ctx->node.value - 1u] = '\0';
    }
}

bool optics_driver_find(const optics_driver *d, optics_window_role role, const char *name,
                        optics_driver_node *out) {
    if (!d || !d->win)
        return false;
    find_ctx ctx = {.role = role, .name = name};
    optics_window_headless_a11y_walk(d->win, find_visitor, &ctx);
    if (ctx.found && out)
        *out = ctx.node;
    return ctx.found;
}

static void count_visitor(const optics_window_semantics *s, optics_gfx_rect bounds,
                          optics_window_node_id id, optics_window_node_id parent, void *user) {
    (void)s;
    (void)bounds;
    (void)id;
    (void)parent;
    uint32_t *count = user;
    (*count)++;
}

uint32_t optics_driver_a11y_count(const optics_driver *d) {
    if (!d || !d->win)
        return 0u;
    uint32_t count = 0u;
    optics_window_headless_a11y_walk(d->win, count_visitor, &count);
    return count;
}

optics_gfx_result optics_driver_click_at(optics_driver *d, float x, float y) {
    if (!d || !d->win)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;

    optics_window_headless_push_event(d->win, &(optics_window_event){
                                                  .type = OPTICS_WINDOW_EVENT_POINTER_MOVE,
                                                  .pointer = {.x = x, .y = y},
                                              });
    optics_window_headless_push_event(
        d->win,
        &(optics_window_event){
            .type = OPTICS_WINDOW_EVENT_POINTER_BUTTON,
            .button = {.x = x, .y = y, .button = OPTICS_WINDOW_BUTTON_LEFT, .pressed = true},
        });
    optics_gfx_result res = optics_driver_step(d, 0.0f);
    if (res != OPTICS_GFX_OK)
        return res;

    optics_window_headless_push_event(
        d->win,
        &(optics_window_event){
            .type = OPTICS_WINDOW_EVENT_POINTER_BUTTON,
            .button = {.x = x, .y = y, .button = OPTICS_WINDOW_BUTTON_LEFT, .pressed = false},
        });
    return optics_driver_step(d, 0.0f);
}

optics_gfx_result optics_driver_click(optics_driver *d, optics_window_role role, const char *name) {
    optics_driver_node node = {};
    if (!optics_driver_find(d, role, name, &node))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (node.bounds.w <= 0.0f || node.bounds.h <= 0.0f)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    const float cx = node.bounds.x + node.bounds.w * 0.5f;
    const float cy = node.bounds.y + node.bounds.h * 0.5f;
    return optics_driver_click_at(d, cx, cy);
}

optics_gfx_result optics_driver_type_into(optics_driver *d, optics_window_role role,
                                          const char *name, const char *utf8) {
    if (!utf8)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_result res = optics_driver_click(d, role, name);
    if (res != OPTICS_GFX_OK)
        return res;

    optics_window_headless_push_event(d->win, &(optics_window_event){
                                                  .type = OPTICS_WINDOW_EVENT_TEXT_COMMIT,
                                                  .text = {.utf8 = utf8, .len = strlen(utf8)},
                                              });
    return optics_driver_step(d, 0.0f);
}

optics_gfx_result optics_driver_press_key(optics_driver *d, int key, uint32_t mods) {
    if (!d || !d->win)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;

    optics_window_headless_push_event(d->win,
                                      &(optics_window_event){
                                          .type = OPTICS_WINDOW_EVENT_KEY,
                                          .keyboard = {.key = key, .pressed = true, .mods = mods},
                                      });
    optics_gfx_result res = optics_driver_step(d, 0.0f);
    if (res != OPTICS_GFX_OK)
        return res;

    optics_window_headless_push_event(d->win,
                                      &(optics_window_event){
                                          .type = OPTICS_WINDOW_EVENT_KEY,
                                          .keyboard = {.key = key, .pressed = false, .mods = mods},
                                      });
    return optics_driver_step(d, 0.0f);
}

optics_gfx_result optics_driver_activate(optics_driver *d, optics_window_role role,
                                         const char *name) {
    optics_driver_node node = {};
    if (!optics_driver_find(d, role, name, &node))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_window_headless_a11y_activate(d->win, node.id);
    return optics_driver_step(d, 0.0f);
}

optics_gfx_result optics_driver_resize(optics_driver *d, uint32_t width, uint32_t height) {
    if (!d || !d->win)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_window_headless_push_event(d->win, &(optics_window_event){
                                                  .type = OPTICS_WINDOW_EVENT_RESIZE,
                                                  .resize = {.width = width, .height = height},
                                              });
    return optics_driver_step(d, 0.0f);
}

optics_gfx_result optics_driver_set_scale(optics_driver *d, float scale) {
    if (!d || !d->win || !isfinite(scale) || scale <= 0.0f)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    d->scale = scale;
    optics_window_headless_push_event(d->win, &(optics_window_event){
                                                  .type = OPTICS_WINDOW_EVENT_SCALE,
                                                  .scale = {.scale = scale},
                                              });
    return optics_driver_step(d, 0.0f);
}

optics_gfx_result optics_driver_capture_alloc(const optics_driver *d, uint8_t **out_rgba,
                                              uint32_t *out_w, uint32_t *out_h) {
    if (!d || !d->win || !out_rgba)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    uint32_t w = 0u, h = 0u;
    if (!optics_window_headless_pixel_size(d->win, &w, &h) || w == 0u || h == 0u)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    const size_t bytes = (size_t)w * (size_t)h * 4u;
    uint8_t *buf = malloc(bytes);
    if (!buf)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    optics_gfx_result res = optics_window_headless_read_pixels(d->win, buf, bytes);
    if (res != OPTICS_GFX_OK) {
        free(buf);
        return res;
    }
    *out_rgba = buf;
    if (out_w)
        *out_w = w;
    if (out_h)
        *out_h = h;
    return OPTICS_GFX_OK;
}

size_t optics_driver_diff_rect(const optics_driver *d, const uint8_t *a, const uint8_t *b,
                               optics_gfx_rect logical_rect, int threshold) {
    if (!d || !d->win || !a || !b)
        return 0u;
    uint32_t w = 0u, h = 0u;
    if (!optics_window_headless_pixel_size(d->win, &w, &h))
        return 0u;

    const float sc = d->scale > 0.0f ? d->scale : 1.0f;
    int x0 = (int)floorf(logical_rect.x * sc);
    int y0 = (int)floorf(logical_rect.y * sc);
    int x1 = (int)ceilf((logical_rect.x + logical_rect.w) * sc);
    int y1 = (int)ceilf((logical_rect.y + logical_rect.h) * sc);
    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;
    if (x1 > (int)w)
        x1 = (int)w;
    if (y1 > (int)h)
        y1 = (int)h;

    size_t diff = 0u;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const size_t off = ((size_t)y * (size_t)w + (size_t)x) * 4u;
            const int l1 = abs((int)a[off + 0] - (int)b[off + 0]) +
                           abs((int)a[off + 1] - (int)b[off + 1]) +
                           abs((int)a[off + 2] - (int)b[off + 2]);
            if (l1 > threshold)
                diff++;
        }
    }
    return diff;
}
