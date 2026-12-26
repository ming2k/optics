#ifndef OPTICS_UI_RENDER_REPLAY_H
#define OPTICS_UI_RENDER_REPLAY_H

#include "drawlist.h"

/* Both live and frozen commands are relative to their node's box. */
typedef struct optics_ui_replay_batch {
    optics_gfx_rect box, clip;
    const optics_ui_draw_cmd *cmds;
    uint32_t count;
    float alpha;
} optics_ui_replay_batch;

optics_gfx_result optics_ui__compile_commands(optics_ui *ui, optics_gfx_encoder *encoder,
                                              const optics_ui_replay_batch *batch);
optics_gfx_result optics_ui__compile_visuals(optics_ui *ui, optics_gfx_display_list **out_list);

#endif
