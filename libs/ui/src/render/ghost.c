/* ghost.c — leave-animation snapshots and their replay (ADR-0078). */

#include "ghost.h"
#include "../internal.h"
#include "../layout/geometry.h"
#include "../layout/scroll.h"
#include "../store/store.h"
#include "replay.h"
#include <math.h>
#include <string.h>

#define OPTICS_UI_GHOST_MAX_FRAMES 64

static bool ghost_wants(const optics_ui *ui, optics_ui_id id);

/* ---- deep clone into optics_ui__alloc memory -------------------------------- */

static void free_snapshot(optics_ui *ui, optics_ui_ghost_node *g);

static optics_ui_ghost_node *snapshot_node(optics_ui *ui, optics_ui_node *n) {
    optics_ui_ghost_node *g = optics_ui__alloc(ui, sizeof *g);
    if (!g) {
        optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_MEMORY);
        return nullptr;
    }
    memset(g, 0, sizeof *g);
    g->final_rect =
        (n->final_rect.w > 0.0f && n->final_rect.h > 0.0f) ? n->final_rect : n->prev_rect;
    g->is_scroll = n->is_scroll;
    g->opacity = n->opacity;
    g->scroll_gutter = n->scroll_gutter;
    g->place_bounds = n->place_bounds;
    g->has_place_bounds = n->has_place_bounds;
    g->has_frame_clip = n->has_frame_clip;
    g->frame_clip = n->frame_clip;

    if (n->cmd_count) {
        g->cmds = optics_ui__alloc(ui, (size_t)n->cmd_count * sizeof *g->cmds);
        if (!g->cmds) {
            optics_ui__free(ui, g);
            optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_MEMORY);
            return nullptr;
        }
        for (uint32_t i = 0; i < n->cmd_count; i++) {
            optics_ui_draw_cmd *c = &n->cmds[i];
            g->cmds[i] = *c;
            g->cmd_count++;
            if (c->kind == OPTICS_UI_DRAW_IMAGE)
                g->cmds[i].image = optics_gfx_image_retain(c->image);
            if (c->kind == OPTICS_UI_DRAW_DISPLAY_LIST && c->display_list)
                g->cmds[i].display_list =
                    optics_gfx_display_list_retain((optics_gfx_display_list *)c->display_list);
            if (c->kind == OPTICS_UI_DRAW_TEXT && c->text) {
                size_t len = strlen(c->text) + 1;
                char *copy = optics_ui__alloc(ui, len);
                if (copy) {
                    memcpy(copy, c->text, len);
                    g->cmds[i].text = copy;
                } else {
                    g->cmds[i].text = nullptr;
                    free_snapshot(ui, g);
                    optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_MEMORY);
                    return nullptr;
                }
            }
        }
    }

    /* Tail-pointer append: `next` always points at a real link slot
     * (either &g->first_child or &prev->next_sibling), so the "is this
     * the first child" branch disappears and the analyzer's flow
     * sensitivity isn't load-bearing for memory safety. */
    optics_ui_ghost_node **next = &g->first_child;
    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        optics_ui_ghost_node *cg = snapshot_node(ui, c);
        if (!cg) {
            free_snapshot(ui, g);
            optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_MEMORY);
            return nullptr;
        }
        *next = cg;
        next = &cg->next_sibling;
    }
    return g;
}

static void free_snapshot(optics_ui *ui, optics_ui_ghost_node *g) {
    while (g) {
        optics_ui_ghost_node *next = g->next_sibling;
        if (g->first_child)
            free_snapshot(ui, g->first_child);
        if (g->cmds) {
            for (uint32_t i = 0; i < g->cmd_count; i++) {
                if (g->cmds[i].kind == OPTICS_UI_DRAW_IMAGE)
                    optics_gfx_image_release(g->cmds[i].image);
                if (g->cmds[i].kind == OPTICS_UI_DRAW_DISPLAY_LIST && g->cmds[i].display_list)
                    optics_gfx_display_list_release(
                        (optics_gfx_display_list *)g->cmds[i].display_list);
                const char *t = g->cmds[i].text;
                if (g->cmds[i].kind == OPTICS_UI_DRAW_TEXT && t)
                    optics_ui__free(ui, (void *)t);
            }
            optics_ui__free(ui, g->cmds);
        }
        optics_ui__free(ui, g);
        g = next;
    }
}

static uint32_t snapshot_cmd_count(const optics_ui_node *n) {
    uint32_t count = n->cmd_count;
    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling)
        count += snapshot_cmd_count(c);
    return count;
}

/* ---- capture (optics_ui_end, after mark_dirty) ----------------------------- */

void optics_ui__ghost_capture(optics_ui *ui) {
    if (!ui)
        return;
    uint32_t cursor = ui->store.live_head;
    optics_ui_node *n;
    while ((n = optics_ui__store_next(&ui->store, &cursor))) {
        if (!ghost_wants(ui, n->id))
            continue;

        /* If already captured in a ghost, update alpha and refresh */
        bool already = false;
        for (uint32_t g = 0; g < ui->ghost_count; g++) {
            if (ui->ghosts[g]->root_id == n->id) {
                ui->ghosts[g]->refreshed_this_frame = true;
                for (uint32_t p = 0; p < ui->ghost_pin_count; p++) {
                    if (ui->ghost_pins[p] == n->id) {
                        ui->ghosts[g]->alpha = ui->ghost_pin_alphas[p];
                        break;
                    }
                }
                already = true;
                break;
            }
        }
        if (already)
            continue;

        bool enclosed = false;
        for (optics_ui_node *p = n->parent; p; p = p->parent) {
            if (ghost_wants(ui, p->id)) {
                enclosed = true;
                break;
            }
        }
        if (enclosed || ui->ghost_count >= OPTICS_UI_GHOST_MAX)
            continue;
        optics_gfx_rect rect =
            (n->final_rect.w > 0.0f && n->final_rect.h > 0.0f) ? n->final_rect : n->prev_rect;
        if (rect.w <= 0.0f || rect.h <= 0.0f || snapshot_cmd_count(n) == 0u)
            continue;

        optics_ui_ghost *gh = optics_ui__alloc(ui, sizeof *gh);
        if (!gh) {
            optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_MEMORY);
            continue;
        }
        memset(gh, 0, sizeof *gh);
        gh->root_id = n->id;
        gh->band = n->band;
        gh->frames_left = OPTICS_UI_GHOST_MAX_FRAMES;
        gh->alpha = 1.0f;
        for (uint32_t p = 0; p < ui->ghost_pin_count; p++) {
            if (ui->ghost_pins[p] == n->id) {
                gh->alpha = ui->ghost_pin_alphas[p];
                break;
            }
        }
        gh->root = snapshot_node(ui, n);
        if (!gh->root) {
            optics_ui__free(ui, gh);
            continue;
        }
        gh->refreshed_this_frame = true;
        ui->ghosts[ui->ghost_count++] = gh;
    }
}

/* ---- lifecycle (frame boundaries) --------------------------------------- */

void optics_ui__ghost_begin_frame(optics_ui *ui) {
    if (!ui)
        return;
    for (uint32_t i = 0; i < ui->ghost_count; i++)
        ui->ghosts[i]->refreshed_this_frame = false;
    ui->ghost_pin_count = 0;
}

void optics_ui__ghost_end_frame(optics_ui *ui) {
    if (!ui)
        return;
    uint32_t w = 0;
    for (uint32_t i = 0; i < ui->ghost_count; i++) {
        optics_ui_ghost *g = ui->ghosts[i];
        if (g->refreshed_this_frame) {
            g->frames_left = OPTICS_UI_GHOST_MAX_FRAMES;
            ui->ghosts[w++] = g;
        } else if (g->frames_left > 1) {
            g->frames_left--;
            ui->ghosts[w++] = g;
        } else {
            free_snapshot(ui, g->root);
            optics_ui__free(ui, g);
        }
    }
    ui->ghost_count = w;
}

/* ---- public API (optics_ui_set_ghost) ---------------------------------------- */

static void ghost_pin(optics_ui *ui, optics_ui_id id, float alpha) {
    if (!ui || id == 0)
        return;
    alpha = alpha < 0.0f ? 0.0f : (alpha > 1.0f ? 1.0f : alpha);

    for (uint32_t i = 0; i < ui->ghost_count; i++) {
        if (ui->ghosts[i]->root_id == id) {
            ui->ghosts[i]->alpha = alpha;
            ui->ghosts[i]->refreshed_this_frame = true;
            return;
        }
    }

    for (uint32_t i = 0; i < ui->ghost_pin_count; i++) {
        if (ui->ghost_pins[i] == id) {
            ui->ghost_pin_alphas[i] = alpha;
            return;
        }
    }
    if (ui->ghost_pin_count < OPTICS_UI_GHOST_MAX) {
        ui->ghost_pins[ui->ghost_pin_count] = id;
        ui->ghost_pin_alphas[ui->ghost_pin_count] = alpha;
        ui->ghost_pin_count++;
    }
}

/* Ghost replay (ADR-0078): the public pin. */
void optics_ui_set_ghost(optics_ui *ui, const optics_ui_set_ghost_opts *opts) {
    if (!opts)
        return;
    float alpha = opts->alpha;
    if (!isfinite(alpha) || alpha < 0.0f)
        alpha = 0.0f;
    else if (alpha > 1.0f)
        alpha = 1.0f;
    ghost_pin(ui, opts->subtree_root, alpha);
}

static bool ghost_wants(const optics_ui *ui, optics_ui_id id) {
    if (!ui)
        return false;
    for (uint32_t i = 0; i < ui->ghost_pin_count; i++)
        if (ui->ghost_pins[i] == id)
            return true;
    for (uint32_t i = 0; i < ui->ghost_count; i++)
        if (ui->ghosts[i]->root_id == id)
            return true;
    return false;
}

bool optics_ui__ghost_active(const optics_ui *ui) {
    return ui && ui->ghost_count > 0;
}

/* ---- render ------------------------------------------------------------- */

static optics_gfx_result compile_ghost_node(optics_ui *ui, optics_gfx_encoder *encoder,
                                            const optics_ui_ghost_node *g, optics_gfx_rect clip,
                                            float ghost_alpha) {
    optics_gfx_rect box = g->final_rect;
    if (box.w <= 0.0f || box.h <= 0.0f)
        return OPTICS_GFX_OK;
    if (g->has_frame_clip)
        clip = optics_ui__rect_intersect(clip, g->frame_clip);
    if (clip.w <= 0.0f || clip.h <= 0.0f)
        return OPTICS_GFX_OK;
    bool pushed_frame_clip = false;
    if (g->has_frame_clip) {
        optics_gfx_encoder_save(encoder);
        optics_gfx_encoder_clip_rect(encoder, clip);
        pushed_frame_clip = true;
    }
    optics_gfx_result result = optics_ui__compile_commands(ui, encoder,
                                                           &(optics_ui_replay_batch){
                                                               .box = box,
                                                               .clip = clip,
                                                               .cmds = g->cmds,
                                                               .count = g->cmd_count,
                                                               .alpha = ghost_alpha * g->opacity,
                                                           });
    if (result != OPTICS_GFX_OK) {
        if (pushed_frame_clip)
            optics_gfx_encoder_restore(encoder);
        return result;
    }
    bool pushed = g->is_scroll && g->first_child;
    if (pushed) {
        optics_gfx_rect viewport = optics_ui__scroll_clip_rect(box, g->scroll_gutter);
        clip = optics_ui__rect_intersect(clip, viewport);
        if (clip.w <= 0 || clip.h <= 0) {
            if (pushed_frame_clip)
                optics_gfx_encoder_restore(encoder);
            return OPTICS_GFX_OK;
        }
        optics_gfx_encoder_save(encoder);
        optics_gfx_encoder_clip_rect(encoder, clip);
    }
    for (const optics_ui_ghost_node *c = g->first_child; c; c = c->next_sibling) {
        result = compile_ghost_node(ui, encoder, c, clip, ghost_alpha);
        if (result != OPTICS_GFX_OK) {
            if (pushed)
                optics_gfx_encoder_restore(encoder);
            if (pushed_frame_clip)
                optics_gfx_encoder_restore(encoder);
            return result;
        }
    }
    if (pushed)
        optics_gfx_encoder_restore(encoder);
    if (pushed_frame_clip)
        optics_gfx_encoder_restore(encoder);
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_ui__ghost_compile(optics_ui *ui, optics_gfx_encoder *encoder) {
    optics_gfx_rect no_clip = {-1e6f, -1e6f, 2e6f, 2e6f};
    for (optics_ui_band b = OPTICS_UI_BAND_BASE; b < OPTICS_UI_BAND_COUNT; b++) {
        for (uint32_t i = 0; i < ui->ghost_count; i++) {
            optics_ui_ghost *gh = ui->ghosts[i];
            if (gh->band != b || !gh->root || gh->alpha <= 0.0f)
                continue;
            optics_ui_node *live = optics_ui__store_find(ui, gh->root_id);
            if (live && live->phase != OPTICS_UI_NODE_LEAVING)
                continue;
            optics_gfx_rect clip = gh->root->has_place_bounds ? gh->root->place_bounds : no_clip;
            optics_gfx_encoder_save(encoder);
            optics_gfx_encoder_clip_rect(encoder, clip);
            optics_gfx_result result = compile_ghost_node(ui, encoder, gh->root, clip, gh->alpha);
            if (result != OPTICS_GFX_OK)
                return result;
            optics_gfx_encoder_restore(encoder);
        }
    }
    return OPTICS_GFX_OK;
}

void optics_ui__ghost_destroy(optics_ui *ui) {
    if (!ui)
        return;
    for (uint32_t i = 0; i < ui->ghost_count; i++) {
        free_snapshot(ui, ui->ghosts[i]->root);
        optics_ui__free(ui, ui->ghosts[i]);
    }
    ui->ghost_count = 0;
}
