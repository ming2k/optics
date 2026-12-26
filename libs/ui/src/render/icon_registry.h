#ifndef OPTICS_UI_RENDER_ICON_REGISTRY_H
#define OPTICS_UI_RENDER_ICON_REGISTRY_H

#include <optics/ui.h>

/* Upper bound on the paint runs one icon may resolve to. */
#define OPTICS_UI_ICON_MAX_RUNS 64u

/* Per-context registered vector icon slot (icon_registry.c). */
typedef struct optics_ui__icon_slot {
    uint32_t generation;
    bool occupied;
    optics_ui_icon_cmd *cmds;
    optics_ui_icon_run *runs;
    optics_ui_icon_desc desc;
} optics_ui__icon_slot;

void optics_ui__icon_registry_init(optics_ui *ui);
void optics_ui__icon_registry_destroy(optics_ui *ui);
bool optics_ui__icon_valid(const optics_ui *ui, optics_ui_icon_id id);
const optics_ui_icon_desc *optics_ui__icon_desc(const optics_ui *ui, optics_ui_icon_id id);

#endif
