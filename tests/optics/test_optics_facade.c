/*
 * test_optics_facade.c — verification of the unified Optics C23 facade (ADR-0160).
 *
 * Verifies that:
 *   1. Including <optics/optics.h> alone provides full visibility into all engine
 *      layers without macro collisions or missing typedefs.
 *   2. Header-only motion vocabulary functions execute correctly.
 *   3. Core mathematical and geometric structures from gfx are accessible.
 * Version macros and runtime accessors are checked by test_version_lockstep.c.
 */

#include <optics/optics.h>

#include "optics_test.h"

#if !defined(OPTICS_HAVE_TEXT) || !defined(OPTICS_HAVE_UI) || !defined(OPTICS_HAVE_APP)
#error "The full desktop facade must advertise text, ui and app"
#endif

int main(void) {
    (void)optics_gfx_site_label(OPTICS_GFX_SITE_NONE);

    /* Public gfx geometry. */
    optics_gfx_vec2 v = {.x = 10.0f, .y = 20.0f};
    OT_EXPECT(v.x == 10.0f && v.y == 20.0f);

    optics_gfx_rect r = {.x = 0.0f, .y = 0.0f, .w = 1920.0f, .h = 1080.0f};
    OT_EXPECT(r.w == 1920.0f && r.h == 1080.0f);

    /* Header-only UI motion vocabulary. */
    optics_ui_spring spring = {.value = 0.0f, .velocity = 0.0f};
    optics_ui_spring_params params = {.stiffness = 180.0f, .damping = 1.0f};
    float next_val = optics_ui_spring_advance(&spring, 1.0f, params, 0.016f, false);
    OT_EXPECT(next_val > 0.0f && next_val <= 1.0f);

    float eased = optics_ui_ease_in_out_cubic(0.5f);
    OT_EXPECT(eased == 0.5f);

    return OT_REPORT();
}
