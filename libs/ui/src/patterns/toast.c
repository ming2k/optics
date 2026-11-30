/* toast.c — bounded notification queue and its BAND_NOTIFY stack (ADR-0188). */

#include "../internal.h"
#include <optics/ui/patterns.h>

#include <stdio.h>
#include <string.h>

#define TOAST_DEFAULT_S 4.0f
#define TOAST_CARD_H 46.0f
#define TOAST_GAP 8.0f

static optics_gfx_color toast_accent(const optics_ui *ui, optics_ui_toast_level level) {
    switch (level) {
    case OPTICS_UI_TOAST_SUCCESS:
        return optics_gfx_color_rgba(0x3f, 0xb9, 0x50, 0xff); /* signal green */
    case OPTICS_UI_TOAST_WARNING:
        return optics_gfx_color_rgba(0xd2, 0x99, 0x22, 0xff); /* signal amber */
    case OPTICS_UI_TOAST_ERROR:
        return ui->theme.color_error;
    case OPTICS_UI_TOAST_INFO:
        break;
    }
    return ui->theme.color_accent;
}

OPTICS_UI_API void optics_ui_toast_push(optics_ui_toast_queue *queue,
                                        const optics_ui_toast_desc *desc) {
    if (!queue || !desc || !desc->text || !desc->text[0])
        return;

    if (queue->count >= OPTICS_UI_TOAST_CAPACITY) {
        /* Drop the oldest: the newest message is the one the user has not
         * had a chance to read yet. */
        memmove(&queue->items[0], &queue->items[1],
                (OPTICS_UI_TOAST_CAPACITY - 1) * sizeof queue->items[0]);
        queue->count = OPTICS_UI_TOAST_CAPACITY - 1;
    }

    optics_ui_toast_item *t = &queue->items[queue->count++];
    memset(t, 0, sizeof *t);
    const size_t n = strlen(desc->text);
    const size_t keep = n < OPTICS_UI_TOAST_TEXT_MAX - 1u ? n : OPTICS_UI_TOAST_TEXT_MAX - 1u;
    memcpy(t->text, desc->text, keep);
    t->text[keep] = '\0';
    t->level = desc->level;
    t->remaining_s = desc->duration_s > 0.0f ? desc->duration_s : TOAST_DEFAULT_S;
    t->serial = queue->serial++;
}

OPTICS_UI_API uint32_t optics_ui_toast(optics_ui *ui, const optics_ui_toast_opts *opts) {
    if (!ui || !opts || !opts->queue)
        return 0;
    optics_ui_toast_queue *q = opts->queue;

    /* Age and compact: an expired toast is gone before it is laid out, so the
     * stack never shows a card that is already over. */
    const float dt = ui->input.dt_seconds > 0.0f ? ui->input.dt_seconds : 0.0f;
    uint32_t keep = 0;
    for (uint32_t i = 0; i < q->count; i++) {
        q->items[i].remaining_s -= dt;
        if (q->items[i].remaining_s > 0.0f)
            q->items[keep++] = q->items[i];
    }
    q->count = keep;
    if (q->count == 0)
        return 0;

    const float width = opts->width > 0.0f ? opts->width : 320.0f;
    const float margin = opts->margin > 0.0f ? opts->margin : 16.0f;
    const float stack_h = (float)q->count * TOAST_CARD_H + (float)(q->count - 1u) * TOAST_GAP;

    const optics_gfx_point display = ui->input.display_size;
    const optics_gfx_rect dock = {
        .x = display.x - margin - width,
        .y = display.y - margin - stack_h,
        .w = width,
        .h = stack_h,
    };

    optics_ui_push_id(ui, opts->id ? opts->id : "toasts");
    if (!optics_ui_place_begin(ui, &(optics_ui_place_opts){
                                       .box = {.id = "stack"},
                                       .band = OPTICS_UI_BAND_NOTIFY,
                                       .mode = OPTICS_UI_PLACE_EXACT,
                                       .rect = dock,
                                       .interactive = true,
                                       .layout = {.box = {.id = "stack_body", .flex = 1.0f},
                                                  .gap = TOAST_GAP,
                                                  .cross = OPTICS_UI_STRETCH},
                                   })) {
        optics_ui_pop_id(ui);
        return q->count;
    }

    int32_t dismiss = -1;
    for (uint32_t i = 0; i < q->count; i++) {
        optics_ui_toast_item *t = &q->items[i];
        char card_id[48];
        snprintf(card_id, sizeof card_id, "card_%u", t->serial);
        optics_ui_push_id(ui, card_id);
        optics_ui_row_begin(
            ui, &(optics_ui_layout_opts){
                    .box = {.id = "card", .flex = 1.0f, .height = TOAST_CARD_H},
                    .gap = 8.0f,
                    .cross = OPTICS_UI_CENTER,
                    .padding = optics_ui_insets_xy(12.0f, 8.0f),
                    .bg = ui->theme.color_surface_elevated,
                    /* Level is the leading edge, not the whole card: a filled
                     * red card reads as an error dialog, not a transient. */
                    .border = toast_accent(ui, t->level),
                    .border_width = 3.0f,
                    .border_edges = OPTICS_UI_EDGE_LEFT,
                    .corner_radii = optics_gfx_corner_radii_uniform(ui->theme.corner_radius),
                    .shadow = {.offset_y = 4.0f,
                               .blur = 12.0f,
                               .color = optics_gfx_color_rgba(0, 0, 0, 0x2e)},
                });
        optics_ui_label(ui, &(optics_ui_label_opts){
                                .box = {.flex = 1.0f},
                                .text = t->text,
                                .wrap = true,
                                .overflow = OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS,
                            });
        if (optics_ui_selectable(ui,
                                 &(optics_ui_selectable_opts){
                                     .label = "\xc3\x97", /* × */
                                     .cursor = OPTICS_UI_CURSOR_POLICY_POINTER,
                                 })
                .clicked)
            dismiss = (int32_t)i;
        optics_ui_row_end(ui);
        optics_ui_pop_id(ui);
    }

    optics_ui_place_end(ui);
    optics_ui_pop_id(ui);

    if (dismiss >= 0) {
        memmove(&q->items[dismiss], &q->items[dismiss + 1],
                (size_t)(q->count - (uint32_t)dismiss - 1u) * sizeof q->items[0]);
        q->count--;
    }
    return q->count;
}
