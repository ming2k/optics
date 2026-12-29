#include "portal_settings.h"
#include <string.h>

/* Startup queries and SettingChanged signals share the same wire types. */
static const struct {
    const char *ns;
    const char *key;
    char type;
} settings[PORTAL_UNKNOWN] = {
    [PORTAL_SCHEME] = {"org.freedesktop.appearance", "color-scheme", 'u'},
    [PORTAL_ANIMATIONS] = {"org.gnome.desktop.interface", "enable-animations", 'b'},
    [PORTAL_CONTRAST] = {"org.freedesktop.appearance", "contrast", 'u'},
    [PORTAL_HIGH_CONTRAST] = {"org.gnome.desktop.a11y.interface", "high-contrast", 'b'},
    [PORTAL_TEXT_SCALE] = {"org.gnome.desktop.interface", "text-scaling-factor", 'd'},
};

sd_bus *portal_settings_open(void) {
    sd_bus *bus = nullptr;
    if (sd_bus_open_user(&bus) < 0)
        return nullptr;
    if (sd_bus_set_method_call_timeout(bus, 50000) < 0)
        return sd_bus_unref(bus);
    return bus;
}

static bool read_value(sd_bus_message *m, portal_setting setting, portal_value *value) {
    switch (settings[setting].type) {
    case 'b':
        return sd_bus_message_read(m, "v", "b", &value->boolean) > 0;
    case 'u':
        return sd_bus_message_read(m, "v", "u", &value->number) > 0;
    case 'd':
        return sd_bus_message_read(m, "v", "d", &value->scale) > 0;
    default:
        return false;
    }
}

bool portal_settings_read(sd_bus *bus, portal_setting setting, portal_value *value) {
    sd_bus_message *reply = nullptr;
    const char *ns = settings[setting].ns;
    const char *key = settings[setting].key;
    int rc = sd_bus_call_method(
        bus, "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
        "org.freedesktop.portal.Settings", "ReadOne", nullptr, &reply, "ss", ns, key);
    bool ok;
    if (rc < 0) {
        /* The original Read method wraps the value in an extra variant. */
        rc = sd_bus_call_method(
            bus, "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
            "org.freedesktop.portal.Settings", "Read", nullptr, &reply, "ss", ns, key);
        ok = rc >= 0 && sd_bus_message_enter_container(reply, 'v', "v") > 0 &&
             read_value(reply, setting, value);
    } else {
        ok = read_value(reply, setting, value);
    }
    sd_bus_message_unref(reply);
    return ok;
}

portal_setting portal_settings_change(sd_bus_message *message, portal_value *value) {
    const char *ns, *key;
    if (sd_bus_message_read(message, "ss", &ns, &key) <= 0)
        return PORTAL_UNKNOWN;
    for (portal_setting i = PORTAL_SCHEME; i < PORTAL_UNKNOWN; ++i)
        if (strcmp(ns, settings[i].ns) == 0 && strcmp(key, settings[i].key) == 0 &&
            read_value(message, i, value))
            return i;
    return PORTAL_UNKNOWN;
}
