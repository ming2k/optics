#ifndef OPTICS_WINDOW_PORTAL_SETTINGS_H
#define OPTICS_WINDOW_PORTAL_SETTINGS_H

#include <optics/window/theme.h>
#include <systemd/sd-bus.h>

typedef enum portal_setting : uint8_t {
    PORTAL_SCHEME,
    PORTAL_ANIMATIONS,
    PORTAL_CONTRAST,
    PORTAL_HIGH_CONTRAST,
    PORTAL_TEXT_SCALE,
    PORTAL_UNKNOWN,
} portal_setting;

typedef union portal_value {
    int boolean;
    uint32_t number;
    double scale;
} portal_value;

sd_bus *portal_settings_open(void);
bool portal_settings_read(sd_bus *bus, portal_setting setting, portal_value *value);
portal_setting portal_settings_change(sd_bus_message *message, portal_value *value);

static inline optics_window_color_scheme portal_scheme(uint32_t value) {
    return value <= OPTICS_WINDOW_COLOR_SCHEME_PREFER_LIGHT
               ? (optics_window_color_scheme)value
               : OPTICS_WINDOW_COLOR_SCHEME_NO_PREFERENCE;
}

#endif
