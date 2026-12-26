/* Compile the resolved tree into an immutable graphics display list. */
#include "replay.h"
#include "../internal.h"
#include "../layout/geometry.h"
#include "../layout/scroll.h"
#include "ghost.h"

static inline bool rect_equal(optics_gfx_rect a, optics_gfx_rect b) {
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

void optics_ui__node_release_cache(optics_ui *ui, optics_ui_node *n) {
    (void)ui;
    optics_gfx_display_list_release(n->cached_dl);
    n->cached_dl = nullptr;
}

static optics_gfx_result optics_ui__compile_node(optics_ui *ui, optics_gfx_encoder *enc,
                                                 optics_ui_node *n, optics_gfx_rect clip);

static optics_gfx_result optics_ui__compile_node_body(optics_ui *ui, optics_gfx_encoder *enc,
                                                      optics_ui_node *n, optics_gfx_rect clip) {
    optics_gfx_rect box = n->final_rect;
    bool pushed_frame_clip = false;
    if (n->has_frame_clip) {
        if (clip.w <= 0.0f || clip.h <= 0.0f) {
            return OPTICS_GFX_OK;
        }
        optics_gfx_encoder_save(enc);
        optics_gfx_encoder_clip_rect(enc, clip);
        pushed_frame_clip = true;
    }

    optics_gfx_result result = optics_ui__compile_commands(ui, enc,
                                                           &(optics_ui_replay_batch){
                                                               .box = box,
                                                               .clip = clip,
                                                               .cmds = n->cmds,
                                                               .count = n->cmd_count,
                                                               .alpha = n->opacity,
                                                           });
    if (result != OPTICS_GFX_OK) {
        if (pushed_frame_clip)
            optics_gfx_encoder_restore(enc);
        return result;
    }

    bool pushed_clip = false;
    if (n->is_scroll && n->first_child) {
        optics_gfx_rect viewport = optics_ui__scroll_clip_rect(box, n->scroll_gutter);
        clip = optics_ui__rect_intersect(clip, viewport);
        if (clip.w <= 0.0f || clip.h <= 0.0f) {
            if (pushed_frame_clip)
                optics_gfx_encoder_restore(enc);
            return OPTICS_GFX_OK;
        }
        optics_gfx_encoder_save(enc);
        optics_gfx_encoder_clip_rect(enc, clip);
        pushed_clip = true;
    }

    for (optics_ui_node *c = n->first_child; c; c = c->next_sibling) {
        if (c->place == OPTICS_UI_PLACE_ABS)
            continue;
        result = optics_ui__compile_node(ui, enc, c, clip);
        if (result != OPTICS_GFX_OK) {
            if (pushed_clip)
                optics_gfx_encoder_restore(enc);
            if (pushed_frame_clip)
                optics_gfx_encoder_restore(enc);
            return result;
        }
    }

    if (pushed_clip)
        optics_gfx_encoder_restore(enc);
    if (pushed_frame_clip)
        optics_gfx_encoder_restore(enc);
    return OPTICS_GFX_OK;
}

static optics_gfx_result optics_ui__compile_node(optics_ui *ui, optics_gfx_encoder *enc,
                                                 optics_ui_node *n, optics_gfx_rect clip) {
    if (!n || (n->final_rect.w <= 0.0f && n->final_rect.h <= 0.0f))
        return OPTICS_GFX_OK;
    /* A scoped frame clip follows the node into its placement band, so it is
     * applied after the caller's place/ancestor clip rather than being lost
     * when an ABS node escapes its parent's viewport. */
    if (n->has_frame_clip)
        clip = optics_ui__rect_intersect(clip, n->frame_clip);
    if (clip.w <= 0.0f || clip.h <= 0.0f)
        return OPTICS_GFX_OK;
    if (n->cached_dl && n->cached_revision == n->visual_revision && n->cached_scale == ui->scale &&
        rect_equal(n->cached_clip, clip))
        return optics_gfx_encoder_draw_display_list(enc, n->cached_dl);

    optics_gfx_encoder *sub_enc = nullptr;
    optics_gfx_result result = optics_gfx_encoder_create(nullptr, &sub_enc);
    if (result != OPTICS_GFX_OK)
        return result;
    optics_gfx_display_list *replacement = nullptr;
    result = optics_ui__compile_node_body(ui, sub_enc, n, clip);
    if (result == OPTICS_GFX_OK)
        result = optics_gfx_encoder_finish(sub_enc, &replacement);
    optics_gfx_encoder_destroy(sub_enc);
    if (result != OPTICS_GFX_OK)
        return result;

    result = optics_gfx_encoder_draw_display_list(enc, replacement);
    if (result == OPTICS_GFX_OK) {
        optics_gfx_display_list_release(n->cached_dl);
        n->cached_dl = replacement;
        n->cached_clip = clip;
        n->cached_revision = n->visual_revision;
        n->cached_scale = ui->scale;
    } else {
        optics_gfx_display_list_release(replacement);
    }
    return result;
}

optics_gfx_result optics_ui__compile_visuals(optics_ui *ui, optics_gfx_display_list **out_list) {
    *out_list = nullptr;
    /* Only an exhausted arena leaves the frame's draw data incomplete. The
     * depth limits drop a push but keep every recorded command intact, so a
     * too-deep style or clip scope must not make the frame unpresentable. */
    if (ui->overflow & OPTICS_UI_OVERFLOW_ARENA)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    size_t arena_mark = ui->arena.used;
    optics_gfx_encoder *enc = nullptr;
    optics_gfx_result r = optics_gfx_encoder_create(nullptr, &enc);
    if (r != OPTICS_GFX_OK)
        return r;

    bool scaled = ui->scale > 0.0f && ui->scale != 1.0f;
    if (scaled) {
        optics_gfx_encoder_save(enc);
        optics_gfx_encoder_scale(
            enc, &(optics_gfx_encoder_scale_opts){.sx = ui->scale, .sy = ui->scale});
    }
    /* Batch every text run's newly rasterised glyphs into a single per-page
     * GPU atlas upload when compilation finishes (ADR-0193). */
    const bool text_batched = ui->text != nullptr;
    if (text_batched)
        optics_text_begin_batch(ui->text);
    optics_gfx_rect no_clip = {-1e6f, -1e6f, 2e6f, 2e6f};

    for (uint32_t i = 0; i < ui->band_counts[OPTICS_UI_BAND_BACKDROP]; ++i) {
        optics_ui_node *n = ui->bands[OPTICS_UI_BAND_BACKDROP][i];
        r = optics_ui__compile_node(ui, enc, n, n->has_place_bounds ? n->place_bounds : no_clip);
        if (r != OPTICS_GFX_OK)
            goto done;
    }

    if (ui->root) {
        r = optics_ui__compile_node(ui, enc, ui->root, no_clip);
        if (r != OPTICS_GFX_OK)
            goto done;
    }

    for (optics_ui_band b = OPTICS_UI_BAND_CHROME; b < OPTICS_UI_BAND_COUNT; b++) {
        for (uint32_t i = 0; i < ui->band_counts[b]; ++i) {
            optics_ui_node *n = ui->bands[b][i];
            r = optics_ui__compile_node(ui, enc, n,
                                        n->has_place_bounds ? n->place_bounds : no_clip);
            if (r != OPTICS_GFX_OK)
                goto done;
        }
    }

    r = optics_ui__ghost_compile(ui, enc);
    if (r != OPTICS_GFX_OK)
        goto done;

    const optics_ui_tooltip_visual *tip = &ui->current_tooltip;
    if (tip->active) {
        const float pad = 4.0f;
        const float x = tip->box.x;
        const float y = tip->box.y;
        optics_gfx_geometry g_bg = optics_gfx_geom_rect(tip->box);
        optics_gfx_brush b_bg = optics_gfx_brush_solid(tip->bg);
        optics_gfx_encoder_draw_geometry(
            enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &g_bg, .brush = &b_bg});

        if (tip->stroke > 0.0f) {
            optics_gfx_geometry g_border = optics_gfx_geom_rect(tip->box);
            g_border.stroke.width = tip->stroke;
            optics_gfx_brush b_border = optics_gfx_brush_solid(tip->border);
            optics_gfx_encoder_draw_geometry(enc, &(optics_gfx_encoder_draw_geometry_opts){
                                                      .geom = &g_border, .brush = &b_border});
        }

        if (ui->text) {
            optics_text_style ts = {.size_px = tip->size, .color = tip->fg};
            r = optics_text_record(ui->text,
                                   &(optics_text_record_opts){.encoder = enc,
                                                              .x = x + pad,
                                                              .y = y + pad,
                                                              .utf8 = ui->tooltip.text,
                                                              .len = strlen(ui->tooltip.text),
                                                              .style = ts});
            if (r != OPTICS_GFX_OK)
                goto done;
        }
    }

#if OPTICS_DEVTOOLS_ENABLED
    /* Zero-damage visual overlays (ADR-0195): encoded into the snapshot's
     * immutable display list after optics_ui_end has resolved damage. */
    if (ui->devtools_overlay_state)
        optics_ui__devtools_encode_overlay(ui, ui->devtools_overlay_state, enc);
#endif

    if (scaled)
        optics_gfx_encoder_restore(enc);

    if (text_batched) {
        optics_gfx_result br = optics_text_end_batch(ui->text);
        if (r == OPTICS_GFX_OK)
            r = br;
    }

    if (r == OPTICS_GFX_OK)
        r = optics_gfx_encoder_finish(enc, out_list);
    goto finish;
done:
    if (text_batched)
        (void)optics_text_end_batch(ui->text);
finish:
    ui->arena.used = arena_mark;
    optics_gfx_encoder_destroy(enc);
    if (r != OPTICS_GFX_OK)
        return r;

    return OPTICS_GFX_OK;
}
