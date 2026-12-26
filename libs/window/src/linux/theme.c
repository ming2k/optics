/* linux/theme.c — system colour-scheme query (Linux).
 *
 * Strategy (in priority order):
 *   1. gsettings: org.gnome.desktop.interface color-scheme
 *      GNOME 42+, Cinnamon, MATE, Unity — covers most desktops that ship gsettings.
 *   2. org.freedesktop.portal.Settings via gdbus (works on any portal-aware DE:
 *      KDE Plasma 5.27+, GNOME via portal backend, etc.). Skipped for now —
 *      gsettings covers the dominant case and subprocess fork is faster than a
 *      full D-Bus round-trip.
 *   3. GTK_THEME env var (legacy hint, prefix "dark:" or ":dark" suffix).
 *   4. Fall back to OPTICS_WINDOW_COLOR_SCHEME_PREFER_DARK — a UI library defaulting
 *      to dark is safer than defaulting to light (dark is the lower-glare
 *      choice when the user's preference is unknown).
 *
 * Startup queries only; live watching is provided by linux/theme_watch_portal.c
 * (see theme_watch_internal.h).
 */

/* _GNU_SOURCE is provided by the build system (add_project_arguments). */
#include <optics/window/state.h>
#include <optics/window/theme.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __linux__
static int query_gsettings_color_scheme(char *buf, size_t cap) {
    /* gsettings returns the value in single quotes, e.g. 'prefer-dark'.
     * Empty value (which gsettings returns for "default") is ''. */
    FILE *fp = popen("gsettings get org.gnome.desktop.interface color-scheme 2>/dev/null", "r");
    if (!fp)
        return -1;
    size_t n = fread(buf, 1, cap - 1, fp);
    pclose(fp);
    if (n == 0)
        return -1;
    buf[n] = '\0';
    return 0;
}

static int query_gtk_theme_env(char *buf, size_t cap) {
    const char *t = getenv("GTK_THEME");
    if (!t || !*t)
        return -1;
    strncpy(buf, t, cap - 1);
    buf[cap - 1] = '\0';
    return 0;
}
#endif /* __linux__ */

OPTICS_WINDOW_API optics_window_color_scheme optics_window_query_system_color_scheme(void) {
#ifdef __linux__
    char buf[128];

    if (query_gsettings_color_scheme(buf, sizeof buf) == 0) {
        if (strstr(buf, "prefer-dark"))
            return OPTICS_WINDOW_COLOR_SCHEME_PREFER_DARK;
        if (strstr(buf, "prefer-light"))
            return OPTICS_WINDOW_COLOR_SCHEME_PREFER_LIGHT;
        /* "default" / empty → no preference. */
        return OPTICS_WINDOW_COLOR_SCHEME_NO_PREFERENCE;
    }

    if (query_gtk_theme_env(buf, sizeof buf) == 0) {
        /* "dark" appears as a prefix (dark:Foo) or a suffix (Foo:dark). */
        for (char *p = buf; *p; ++p) {
            if (strncasecmp(p, "dark", 4) == 0)
                return OPTICS_WINDOW_COLOR_SCHEME_PREFER_DARK;
        }
    }
#else
    /* On non-Linux platforms today's window has no backend at all; fall
     * through to the dark default. */
#endif

    /* Safe default: dark (lower glare for unknown environments). */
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
