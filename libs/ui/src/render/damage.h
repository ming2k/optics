#ifndef OPTICS_UI_RENDER_DAMAGE_H
#define OPTICS_UI_RENDER_DAMAGE_H

#include <optics/ui.h>

/* Mark visual revisions after layout and text fitting, before ghost capture. */
void optics_ui__mark_dirty(optics_ui *ui);

/* Cache regional damage once ghost lifetimes and generation have advanced. */
void optics_ui__cache_damage(optics_ui *ui);

#endif
