/* Linux startup queries. Live changes come from theme_watch_portal.c. */
#include <optics/window/theme.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef OPTICS_WINDOW_HAVE_PORTAL_WATCH
#include "portal_settings.h"
#endif

OPTICS_WINDOW_API optics_window_color_scheme optics_window_query_system_color_scheme(void) {
#ifdef OPTICS_WINDOW_HAVE_PORTAL_WATCH
    sd_bus *bus = portal_settings_open();
    if (bus) {
        portal_value value;
        bool ok = portal_settings_read(bus, PORTAL_SCHEME, &value);
        sd_bus_unref(bus);
        if (ok)
            return portal_scheme(value.number);
    }
#endif
    FILE *fp = popen("gsettings get org.gnome.desktop.interface color-scheme 2>/dev/null", "r");
    if (fp) {
        char buf[128];
        const bool read_value = fgets(buf, sizeof buf, fp) != nullptr;
        if (pclose(fp) == 0 && read_value) {
            buf[strcspn(buf, "\n")] = '\0';
            if (strcmp(buf, "'prefer-light'") == 0)
                return OPTICS_WINDOW_COLOR_SCHEME_PREFER_LIGHT;
            if (strcmp(buf, "'prefer-dark'") == 0)
                return OPTICS_WINDOW_COLOR_SCHEME_PREFER_DARK;
            return OPTICS_WINDOW_COLOR_SCHEME_NO_PREFERENCE;
        }
    }
    return OPTICS_WINDOW_COLOR_SCHEME_PREFER_DARK;
}

OPTICS_WINDOW_API bool optics_window_system_prefers_dark(void) {
    optics_window_color_scheme s = optics_window_query_system_color_scheme();
    return s == OPTICS_WINDOW_COLOR_SCHEME_PREFER_DARK ||
           s == OPTICS_WINDOW_COLOR_SCHEME_NO_PREFERENCE;
}

OPTICS_WINDOW_API size_t optics_window_query_system_locale(char *out_buf, size_t out_cap) {
    if (!out_buf || out_cap < 2)
        return 0;
    static const char *const k_vars[] = {"LC_ALL", "LC_MESSAGES", "LANGUAGE", "LANG"};
    const char *raw = nullptr;
    for (size_t i = 0; i < sizeof k_vars / sizeof k_vars[0]; i++) {
        const char *v = getenv(k_vars[i]);
        if (v && v[0] != '\0') {
            raw = v;
            break;
        }
    }
    if (!raw)
        return 0;
    /* Normalize POSIX locale (e.g. "zh_CN.UTF-8", "zh_CN:en_US", "sr_RS@latin")
     * to a clean BCP-47 tag ("zh-CN", "sr-RS"). */
    size_t n = 0;
    for (const char *p = raw; *p != '\0' && n + 1 < out_cap; p++) {
        char c = *p;
        if (c == ':' || c == '.' || c == '@' || c == ' ' || c == '\t')
            break;
        out_buf[n++] = (c == '_') ? '-' : c;
    }
    out_buf[n] = '\0';
    return n;
}
