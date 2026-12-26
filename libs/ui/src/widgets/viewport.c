/* viewport.c — embedded immutable gfx display-list viewport widget (ADR-0181).
 *
 * Bridges host-recorded vector/text scenes directly into optics-ui's retained
 * scene graph so layout, clipping, focus, cursor hints, and regional damage
 * tracking operate identically on chrome and custom-rendered surfaces.
 *
 * The list is always clipped to the solved viewport rect: that rect is the
 * command's paint extent, so damage tracking and culling describe exactly the
 * pixels the list can touch. Lifetime is owned by the frame reference ledger
 * (optics_ui__drawlist_push retains the list), never by the caller. */

#include "../input/input.h"
#include "../internal.h"
#include "../render/drawlist.h"

optics_ui_response optics_ui_viewport(optics_ui *ui, const optics_ui_viewport_opts *opts) {
    optics_ui_viewport_opts default_opts = {};
    if (!opts)
        opts = &default_opts;

    optics_ui__apply_box(ui, opts->box);
    bool disabled = ui->next_disabled;
    for (optics_ui_node *parent = optics_ui__open_container(ui); parent; parent = parent->parent)
        disabled = disabled || parent->box_disabled;
    ui->next_disabled = false;
    ui->next_error = false;

    optics_ui_id id = optics_ui__gen_id(ui, opts->box.id, nullptr, "viewport");
    optics_ui_node *n = optics_ui__store_touch(ui, id);
    if (!n)
        return (optics_ui_response){};

    optics_ui__link_child(ui, n);
    optics_ui__node_box(ui, n, &opts->box);
    n->is_container = false;

    float w = n->fixed_w > 0.0f ? n->fixed_w : (n->min_w > 0.0f ? n->min_w : 0.0f);
    float h = n->fixed_h > 0.0f ? n->fixed_h : (n->min_h > 0.0f ? n->min_h : 0.0f);
    n->measured = (optics_gfx_point){w, h};

    optics_ui_response r = optics_ui__interact(ui, n, opts->focusable, opts->focusable, disabled);
    if (!disabled && opts->cursor != OPTICS_UI_CURSOR_DEFAULT) {
        optics_ui__node_set_cursor(n, opts->cursor);
    }

    uint32_t sem_flags =
        (r.focused ? OPTICS_UI_A11Y_FOCUSED : 0u) | (disabled ? OPTICS_UI_A11Y_DISABLED : 0u);
    optics_ui__node_semantics(ui, n, OPTICS_UI_ROLE_GROUP, opts->box.id ? opts->box.id : "viewport",
                              nullptr, sem_flags);

    if ((opts->bg >> 24) != 0) {
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_RECT,
                                                      .rel = {0, 0, 0, 0},
                                                      .color = opts->bg,
                                                      .corner_radii = opts->corner_radii,
                                                      .corner_curvature = opts->corner_curvature});
    }

    if (opts->list) {
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){
                                     .kind = OPTICS_UI_DRAW_DISPLAY_LIST,
                                     .rel = {0, 0, 0, 0},
                                     .corner_radii = opts->corner_radii,
                                     .corner_curvature = opts->corner_curvature,
                                     .display_list = opts->list,
                                     .display_list_revision = opts->revision,
                                 });
    }

    if ((opts->border >> 24) != 0 && opts->border_width > 0.0f) {
        optics_ui__drawlist_push(ui, n,
                                 (optics_ui_draw_cmd){.kind = OPTICS_UI_DRAW_BORDER,
                                                      .rel = {0, 0, 0, 0},
                                                      .color = opts->border,
                                                      .corner_radii = opts->corner_radii,
                                                      .corner_curvature = opts->corner_curvature,
                                                      .width = opts->border_width,
                                                      .border_edges = opts->border_edges});
    }

    ui->last_response = r;
    return r;
}
