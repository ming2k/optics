/* progress.c — determinate progress bar (ADR-0188 components).
 *
 * One node carries both rects: the track fills its box, the value fills a
 * fraction of it. A single node keeps the a11y record (ROLE_PROGRESS) and the
 * paint extent on the same identity, so damage and DevTools see one
 * widget rather than a container plus an anonymous child.
 */

#include "../internal.h"
#include "../store/node.h"
#include <optics/ui/patterns.h>

#include <math.h>
#include <stdio.h>

typedef struct progress_state {
    float phase; /* 0..1 position of the indeterminate segment */
} progress_state;

OPTICS_UI_API optics_ui_response optics_ui_progress(optics_ui *ui,
                                                    const optics_ui_progress_opts *opts) {
    if (!ui)
        return (optics_ui_response){};
    optics_ui_progress_opts default_opts = {};
    if (!opts)
        opts = &default_opts;

    float v = opts->value;
    if (!(v > 0.0f))
        v = 0.0f;
    if (v > 1.0f)
        v = 1.0f;

    const float default_h =
        ui->theme.slider_track_thickness > 0.0f ? ui->theme.slider_track_thickness : 6.0f;
    const float h = opts->box.height > 0.0f
                        ? opts->box.height
                        : (opts->thickness > 0.0f ? opts->thickness : default_h);
    const float default_w = opts->box.width > 0.0f ? opts->box.width : 200.0f;
    const optics_gfx_corner_radii round = optics_gfx_corner_radii_uniform(h * 0.5f);

    /* Leave width unfixed when the caller did not specify one so the progress
     * bar stretches inside OPTICS_UI_STRETCH columns and honours flex, matching
     * slider and textedit. */
    optics_ui_box track = opts->box;
    track.height = h;

    /* An empty label is the leaf node the rects are pushed onto; its own text
     * emission is empty and costs nothing. */
    const optics_ui_response r =
        optics_ui_label(ui, &(optics_ui_label_opts){.box = track, .text = ""});
    optics_ui_node *n = optics_ui_find(ui, r.id);
    if (n) {
        if (opts->box.width <= 0.0f)
            n->measured.x = default_w;
        const float w = opts->box.width > 0.0f
                            ? opts->box.width
                            : (n->has_prev && n->prev_rect.w > 0.0f ? n->prev_rect.w : default_w);
        optics_gfx_color track_col = ui->theme.color_slider_track ? ui->theme.color_slider_track
                                                                  : ui->theme.color_surface_sunken;
        optics_ui_skin_rect(ui, &(optics_ui_skin_rect_opts){
                                    .node = n,
                                    .rel = {0, 0, w, h},
                                    .color = track_col,
                                    .corner_radii = round,
                                });
        if (opts->indeterminate) {
            progress_state *ps = (progress_state *)optics_ui_node_state(n, sizeof *ps, nullptr);
            float phase = 0.0f;
            if (ps) {
                ps->phase += ui->input.dt_seconds * 0.6f;
                if (ps->phase > 1.0f)
                    ps->phase -= floorf(ps->phase);
                phase = ps->phase;
            }
            const float seg = w * 0.30f;
            optics_ui_skin_rect(ui, &(optics_ui_skin_rect_opts){
                                        .node = n,
                                        .rel = {phase * (w - seg), 0, seg, h},
                                        .color = ui->theme.color_accent,
                                        .corner_radii = round,
                                    });
            /* Keep the cadence alive while the bar is busy: this is the
             * documented host signal (optics_ui_anim_pending). */
            ui->anim_pending = true;
        } else if (v > 0.0f) {
            optics_ui_skin_rect(ui, &(optics_ui_skin_rect_opts){
                                        .node = n,
                                        .rel = {0, 0, v * w, h},
                                        .color = ui->theme.color_accent,
                                        .corner_radii = round,
                                    });
        }
    }

    char percent[32];
    snprintf(percent, sizeof percent, "%d%%", (int)(v * 100.0f + 0.5f));
    optics_ui_a11y(ui,
                   &(optics_ui_a11y_desc){
                       .role = OPTICS_UI_ROLE_PROGRESS,
                       .name = opts->label ? opts->label : "Progress",
                       .value = opts->value_text ? opts->value_text
                                                 : (opts->indeterminate ? "in progress" : percent),
                       .flags = OPTICS_UI_A11Y_READONLY,
                   });

    ui->last_response = r;
    return r;
}
