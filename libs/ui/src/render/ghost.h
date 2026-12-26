#ifndef OPTICS_UI_RENDER_GHOST_H
#define OPTICS_UI_RENDER_GHOST_H

#include <optics/ui.h>

/* ------------------------------------------------------------------ */
/*  Ghost replay (ADR-0078)                                           */
/*                                                                    */
/*  A leaving subtree's pixels come from a deep snapshot taken at its  */
/*  last live optics_ui_end (cmds + geometry, copied out of the per-frame   */
/*  arena into optics_ui__alloc memory so it survives the reset). The host  */
/*  re-pins it each frame with optics_ui_set_ghost(id, alpha); unrefreshed  */
/*  ghosts count down and expire. Ghosts paint after live content in   */
/*  their band, never hit-test/focus/a11y, and never create canvas     */
/*  display-list records.                                              */
/* ------------------------------------------------------------------ */

typedef struct optics_ui_ghost_node {
    optics_gfx_rect final_rect;
    bool is_scroll;
    float scroll_gutter;
    float opacity;
    optics_gfx_rect place_bounds;
    bool has_place_bounds;
    bool has_frame_clip;
    optics_gfx_rect frame_clip;
    struct optics_ui_draw_cmd *cmds; /* owned deep copy */
    uint32_t cmd_count;
    struct optics_ui_ghost_node *first_child;
    struct optics_ui_ghost_node *next_sibling;
} optics_ui_ghost_node;

typedef struct optics_ui_ghost {
    optics_ui_id root_id;
    optics_ui_band band;
    uint32_t frames_left;
    float alpha;
    bool refreshed_this_frame;
    optics_ui_ghost_node *root; /* NULL = slot unused */
} optics_ui_ghost;

/* optics_ui_end (after mark_dirty): capture leaving subtrees. Called with the
 * store walk complete; snapshots roots whose subtree had commands. */
void optics_ui__ghost_capture(optics_ui *ui);

/* optics_ui_begin: clear the per-frame refresh marks (ghosts survive the arena
 * reset; the countdown/expiry runs at optics_ui_end). */
void optics_ui__ghost_begin_frame(optics_ui *ui);

/* optics_ui_end tail: expire ghosts the host did not refresh this frame. */
void optics_ui__ghost_end_frame(optics_ui *ui);

/* render: paint ghosts in band order after the live tree. */
optics_gfx_result optics_ui__ghost_compile(optics_ui *ui, optics_gfx_encoder *encoder);

/* destroy: free every snapshot. */
void optics_ui__ghost_destroy(optics_ui *ui);

/* True while any ghost exists — repaint-pending for hosts. */
bool optics_ui__ghost_active(const optics_ui *ui);

#endif
