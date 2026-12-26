#ifndef OPTICS_UI_LAYOUT_SOLVE_H
#define OPTICS_UI_LAYOUT_SOLVE_H

#include <optics/ui.h>

/* layout strategies: 1D flex (flex.c) and 2D grid (grid.c) */
void optics_ui__layout_solve(optics_ui *ui);
void optics_ui__scroll_clamp(optics_ui *ui);
void optics_ui__arrange_node(optics_ui_node *n, optics_gfx_rect rect);
optics_gfx_rect optics_ui__resolve_abs_rect(const optics_ui *ui, const optics_ui_node *n);
optics_gfx_point optics_ui__flex_measure(optics_ui_node *n);
void optics_ui__flex_arrange(optics_ui_node *n, optics_gfx_rect inner);
optics_gfx_point optics_ui__grid_measure(optics_ui_node *n);
void optics_ui__grid_arrange(optics_ui_node *n, optics_gfx_rect inner);
optics_gfx_point optics_ui__stack_measure(optics_ui_node *n);
void optics_ui__stack_arrange(optics_ui_node *n, optics_gfx_rect inner);

void optics_ui__label_reflow(optics_ui_node *n, float avail_w);

#endif
