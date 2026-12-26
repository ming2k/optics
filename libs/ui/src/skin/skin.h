#ifndef OPTICS_UI_SKIN_SKIN_H
#define OPTICS_UI_SKIN_SKIN_H

#include <optics/ui.h>

/* skins (skin/, ADR-0059) — the emission phase of migrated widgets.
 * optics_ui__skin_emit runs the context override (optics_ui_set_skin), else the
 * built-in default. The optics_ui__skin_* set is the built-in default table
 * behind optics_ui_default_skin. */
void optics_ui__skin_emit(optics_ui *ui, optics_ui_node *n, const optics_ui_widget_record *rec);

void optics_ui__skin_label(optics_ui *ui, optics_ui_node *n, const optics_ui_widget_record *rec);
void optics_ui__skin_icon(optics_ui *ui, optics_ui_node *n, const optics_ui_widget_record *rec);
void optics_ui__skin_image(optics_ui *ui, optics_ui_node *n, const optics_ui_widget_record *rec);
void optics_ui__skin_separator(optics_ui *ui, optics_ui_node *n,
                               const optics_ui_widget_record *rec);
void optics_ui__skin_button(optics_ui *ui, optics_ui_node *n, const optics_ui_widget_record *rec);
void optics_ui__skin_checkbox(optics_ui *ui, optics_ui_node *n, const optics_ui_widget_record *rec);
void optics_ui__skin_selectable(optics_ui *ui, optics_ui_node *n,
                                const optics_ui_widget_record *rec);
void optics_ui__skin_slider(optics_ui *ui, optics_ui_node *n, const optics_ui_widget_record *rec);
void optics_ui__skin_textedit(optics_ui *ui, optics_ui_node *n, const optics_ui_widget_record *rec);

/* scrollbar chrome (skin/scrollbar.c, ADR-0059) — the drawlist-finalize
 * walk that emits scrollbars for solved scroll containers (placed
 * subtrees included: they live in the one tree now, ADR-0060). Runs in
 * optics_ui_end after layout and placement, before damage tracking; also
 * persists the thumb geometry next frame's thumb hit-testing reads. */
void optics_ui__scrollbars_emit(optics_ui *ui);

#endif
