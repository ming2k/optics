#ifndef OPTICS_UI_DEVTOOLS_PANELS_H
#define OPTICS_UI_DEVTOOLS_PANELS_H

#include <optics/ui/devtools.h>

static inline optics_gfx_corner_radii dt_radii(float r) {
    return optics_gfx_corner_radii_all(r, r, r, r);
}

/* ---- Theme-adaptive palette --------------------------------------- */

typedef struct dt_palette {
    optics_gfx_color surface;
    optics_gfx_color header;
    optics_gfx_color card;
    optics_gfx_color well;
    optics_gfx_color border;
    optics_gfx_color text;
    optics_gfx_color text_dim;
    optics_gfx_color text_muted;
    optics_gfx_color blue;
    optics_gfx_color blue_soft;
    optics_gfx_color cyan;
    optics_gfx_color amber;
    optics_gfx_color amber_soft;
    optics_gfx_color green;
    optics_gfx_color green_soft;
    optics_gfx_color red;
} dt_palette;

static inline bool dt_is_inside(optics_ui_node *node, optics_ui_id ancestor) {
    if (!ancestor)
        return false;
    for (optics_ui_node *n = node; n; n = optics_ui_node_parent(n)) {
        if (optics_ui_node_id(n) == ancestor)
            return true;
    }
    return false;
}

const char *optics_ui__devtools_role_name(optics_ui_role role);
void optics_ui__devtools_section_header(optics_ui *ui, const dt_palette *p, const char *title);
void optics_ui__devtools_card_begin(optics_ui *ui, const dt_palette *p, const char *id);
void optics_ui__devtools_kv_row(optics_ui *ui, const dt_palette *p, const char *key,
                                const char *val);
void optics_ui__devtools_elements(optics_ui *ui, const dt_palette *p, optics_ui_devtools_state *st,
                                  optics_gfx_rect panel_rect, bool focus_selection);
void optics_ui__devtools_rendering(optics_ui *ui, const dt_palette *p, optics_ui_devtools_state *st,
                                   const optics_ui_devtools_metrics *m);
void optics_ui__devtools_frame(optics_ui *ui, const dt_palette *p,
                               const optics_ui_devtools_state *st,
                               const optics_ui_devtools_metrics *m);
void optics_ui__devtools_input_a11y(optics_ui *ui, const dt_palette *p,
                                    optics_ui_devtools_state *st);

#endif
