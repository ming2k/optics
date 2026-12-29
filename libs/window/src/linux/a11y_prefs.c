#include <optics/window/a11y_prefs.h>
#ifdef OPTICS_WINDOW_HAVE_PORTAL_WATCH
#include "portal_settings.h"
#endif

OPTICS_WINDOW_API optics_window_a11y_prefs optics_window_a11y_prefs_query(void) {
    optics_window_a11y_prefs prefs = {.text_scale = 1.0f};
#ifdef OPTICS_WINDOW_HAVE_PORTAL_WATCH
    sd_bus *session = portal_settings_open();
    if (!session)
        return prefs;

    portal_value value;
    if (portal_settings_read(session, PORTAL_ANIMATIONS, &value))
        prefs.reduced_motion = !value.boolean;
    if (portal_settings_read(session, PORTAL_CONTRAST, &value))
        prefs.high_contrast = value.number == 1;
    else if (portal_settings_read(session, PORTAL_HIGH_CONTRAST, &value))
        prefs.high_contrast = value.boolean != 0;
    if (portal_settings_read(session, PORTAL_TEXT_SCALE, &value) && value.scale > 0.0 &&
        value.scale <= 10.0 && (float)value.scale > 0.0f)
        prefs.text_scale = (float)value.scale;
    sd_bus_unref(session);
#endif
    return prefs;
}
