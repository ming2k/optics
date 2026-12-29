/* One portal connection serves both preference families. The watcher decodes
 * signals and posts delivery to the window main thread. */
#include "theme_watch_internal.h"

#ifdef OPTICS_WINDOW_HAVE_PORTAL_WATCH

/* _GNU_SOURCE is provided by the build system (add_project_arguments). */
#include "fd_observe.h"
#include "platform_wakeup.h"

#include "a11y/a11y_prefs_internal.h"

#include "portal_settings.h"
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>

/* Single watcher per process — sufficient for one running app. */
static sd_bus *g_bus = nullptr; /* owned/pumped by g_thread while running */
static pthread_t g_thread;
static bool g_thread_running = false;
static int g_stop_pipe[2] = {-1, -1}; /* written by unwatch, polled by g_thread */

/* Two registrations share the one watcher thread: the host's public slot
 * (optics_window_color_scheme_watch) and the platform backend's internal slot
 * (optics_window_theme__watch_backend) — see theme_watch_internal.h for why they
 * must not overwrite each other. Both are touched on the window main thread
 * only (watch/unwatch/delivery shim), per the public threading contract. */
static optics_window_color_scheme_changed_fn g_cb = nullptr;
static void *g_user = nullptr;
static optics_window_color_scheme_changed_fn g_backend_cb = nullptr;
static void *g_backend_user = nullptr;

static optics_window_a11y_prefs_changed_fn g_a11y_cb = nullptr;
static void *g_a11y_user = nullptr;
static optics_window_a11y_prefs_changed_fn g_a11y_backend_cb = nullptr;
static void *g_a11y_backend_user = nullptr;

/* Runs on the window main thread (via optics_window_platform_wakeup_drain). */
static void deliver_scheme(void *user) {
    optics_window_color_scheme scheme = *(const optics_window_color_scheme *)user;
    if (g_cb)
        g_cb(scheme, g_user);
    if (g_backend_cb)
        g_backend_cb(scheme, g_backend_user);
}

static void deliver_prefs(void *user) {
    (void)user;
    if (g_a11y_cb || g_a11y_backend_cb) {
        optics_window_a11y_prefs prefs = optics_window_a11y_prefs_query();
        if (g_a11y_cb)
            g_a11y_cb(&prefs, g_a11y_user);
        if (g_a11y_backend_cb)
            g_a11y_backend_cb(&prefs, g_a11y_backend_user);
    }
}

static int on_setting_changed(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
    (void)userdata;
    (void)ret_error;
    portal_value value;
    portal_setting setting = portal_settings_change(m, &value);
    if (setting == PORTAL_SCHEME) {
        /* Stable payloads remain valid even when the loop drops a queued job. */
        static optics_window_color_scheme schemes[] = {OPTICS_WINDOW_COLOR_SCHEME_NO_PREFERENCE,
                                                       OPTICS_WINDOW_COLOR_SCHEME_PREFER_DARK,
                                                       OPTICS_WINDOW_COLOR_SCHEME_PREFER_LIGHT};
        (void)optics_window_platform_wakeup_post(deliver_scheme,
                                                 &schemes[portal_scheme(value.number)]);
    } else if (setting != PORTAL_UNKNOWN) {
        (void)optics_window_platform_wakeup_post(deliver_prefs, nullptr);
    }
    return 0;
}

/* Pump loop: block in poll on the bus fd (mask + timeout as sd-bus
 * requests — sd-bus sockets are level-triggered and MUST be polled with
 * sd_bus_get_events, never a hard-coded POLLIN) and the stop pipe. */
static void *watch_thread_main(void *arg) {
    sd_bus *bus = arg;
    for (;;) {
        for (;;) {
            int rc = sd_bus_process(bus, nullptr);
            if (rc < 0)
                return nullptr; /* connection lost; unwatch still joins us */
            if (rc == 0)
                break;
        }

        int fd = sd_bus_get_fd(bus);
        int events = sd_bus_get_events(bus);
        uint64_t deadline;
        if (fd < 0 || events < 0 || sd_bus_get_timeout(bus, &deadline) < 0)
            return nullptr;

        /* sd-bus returns an absolute monotonic deadline. poll takes a duration. */
        int timeout_ms = -1;
        if (deadline != UINT64_MAX) {
            struct timespec now;
            if (clock_gettime(CLOCK_MONOTONIC, &now) < 0)
                return nullptr;
            uint64_t usec = (uint64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
            uint64_t remaining = deadline > usec ? deadline - usec : 0;
            timeout_ms = remaining / 1000 >= INT_MAX ? INT_MAX : (int)((remaining + 999) / 1000);
        }

        struct pollfd pfds[2] = {
            {.fd = fd, .events = (short)events},
            {.fd = g_stop_pipe[0], .events = POLLIN},
        };
        if (poll(pfds, 2, timeout_ms) < 0) {
            if (errno == EINTR)
                continue;
            return nullptr;
        }
        if (pfds[1].revents & POLLIN)
            return nullptr; /* stop requested */
    }
}

/* Start the watcher thread if it is not already running. Returns 0 on
 * success. Main thread only. */
static int watch_start(void) {
    if (g_thread_running)
        return 0;

    int rc = sd_bus_open_user(&g_bus);
    if (rc < 0) {
        g_bus = nullptr;
        return -1;
    }

    /* Match only the SettingChanged signal on the portal Settings iface.
     * The path is /org/freedesktop/portal/desktop; sender is the portal. */
    rc = sd_bus_match_signal(g_bus, nullptr, "org.freedesktop.portal.Desktop", /* sender */
                             "/org/freedesktop/portal/desktop", /* object path       */
                             "org.freedesktop.portal.Settings", /* interface         */
                             "SettingChanged",                  /* member            */
                             on_setting_changed, nullptr);

    if (rc < 0 || pipe(g_stop_pipe) != 0) {
        sd_bus_unref(g_bus);
        g_bus = nullptr;
        return -1;
    }
    /* Process-scope descriptors (ADR-0129). This watcher's stop pipe is
     * created and destroyed on its own lifecycle, independent of any
     * optics_gfx_device, so it belongs in the process ledger — which is also the
     * only ledger that outlives every device. */
    optics_window_fd_open_record(g_stop_pipe[0], "fd_watch_pipe");
    optics_window_fd_open_record(g_stop_pipe[1], "fd_watch_pipe");

    if (pthread_create(&g_thread, nullptr, watch_thread_main, g_bus) != 0) {
        optics_window_fd_close_record(g_stop_pipe[0], "fd_watch_pipe");
        optics_window_fd_close_record(g_stop_pipe[1], "fd_watch_pipe");
        g_stop_pipe[0] = g_stop_pipe[1] = -1;
        sd_bus_unref(g_bus);
        g_bus = nullptr;
        return -1;
    }

    g_thread_running = true;
    return 0;
}

/* Stop the watcher thread (if running) and release the bus. Returns after
 * the thread has exited. Main thread only. */
static void stop_if_unused(void) {
    if (!g_thread_running || g_cb || g_backend_cb || g_a11y_cb || g_a11y_backend_cb)
        return;

    /* Wake the pump thread out of poll and wait for it to exit before
     * releasing the bus it uses. */
    while (write(g_stop_pipe[1], "x", 1) < 0 && errno == EINTR) {
    }
    pthread_join(g_thread, nullptr);
    g_thread_running = false;

    optics_window_fd_close_record(g_stop_pipe[0], "fd_watch_pipe");
    optics_window_fd_close_record(g_stop_pipe[1], "fd_watch_pipe");
    g_stop_pipe[0] = g_stop_pipe[1] = -1;

    sd_bus_unref(g_bus);
    g_bus = nullptr;
}

OPTICS_WINDOW_API int optics_window_color_scheme_watch(optics_window_color_scheme_changed_fn cb,
                                                       void *user) {
    if (!cb)
        return -1;
    if (watch_start() != 0)
        return -1;
    g_cb = cb;
    g_user = user;
    return 0;
}

OPTICS_WINDOW_API void optics_window_color_scheme_unwatch(void) {
    /* Clear the registration first so a change already sitting in the
     * wakeup queue is dropped by deliver_change instead of calling a dead
     * registration (drain and unwatch both run on the main thread, so this
     * is serialized with delivery). */
    g_cb = nullptr;
    g_user = nullptr;
    /* The watcher thread keeps running while any other slot is live. */
    stop_if_unused();
}

int optics_window_theme__watch_backend(optics_window_color_scheme_changed_fn cb, void *user) {
    if (!cb)
        return -1;
    if (watch_start() != 0)
        return -1;
    g_backend_cb = cb;
    g_backend_user = user;
    return 0;
}

void optics_window_theme__unwatch_backend(void) {
    g_backend_cb = nullptr;
    g_backend_user = nullptr;
    stop_if_unused();
}

/* ---- a11y preferences (same pump, same match rule) ------------------- */

OPTICS_WINDOW_API int optics_window_a11y_prefs_watch(optics_window_a11y_prefs_changed_fn cb,
                                                     void *user) {
    if (!cb)
        return -1;
    if (watch_start() != 0)
        return -1;
    g_a11y_cb = cb;
    g_a11y_user = user;
    return 0;
}

OPTICS_WINDOW_API void optics_window_a11y_prefs_unwatch(void) {
    g_a11y_cb = nullptr;
    g_a11y_user = nullptr;
    stop_if_unused();
}

int optics_window_a11y_prefs__watch_backend(optics_window_a11y_prefs_changed_fn cb, void *user) {
    if (!cb)
        return -1;
    if (watch_start() != 0)
        return -1;
    g_a11y_backend_cb = cb;
    g_a11y_backend_user = user;
    return 0;
}

void optics_window_a11y_prefs__unwatch_backend(void) {
    g_a11y_backend_cb = nullptr;
    g_a11y_backend_user = nullptr;
    stop_if_unused();
}

#endif /* OPTICS_WINDOW_HAVE_PORTAL_WATCH */
