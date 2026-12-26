/* linux/file_dialog_portal.c — synchronous wrapper around the asynchronous
 * xdg-desktop-portal FileChooser request.
 *
 * The public window API is deliberately blocking, but the portal protocol is
 * not: OpenFile returns a Request object path and the selection arrives in a
 * later Response signal. Keep both operations on one sd-bus connection so the
 * request remains alive, and pump that connection until the user accepts or
 * cancels. No command shell is involved, so arbitrary UTF-8 titles are safe.
 *
 * While the modal picker is open the wait loop ALSO pumps the platform event
 * sources — the Wayland display fd (so xdg_wm_base pings keep being answered
 * and the compositor does not mark the window unresponsive) and the AT-SPI
 * bus fd (so screen readers keep being served). Without that, opening a
 * picker froze the whole app until the user dismissed it. The picker's
 * parent_window is passed as the xdg-foreign handle when the compositor
 * exported one, so the dialog stays modal to our window.
 *
 * Supports open / open-multiple / open-folder / save modes, plus filters
 * (name + glob), an initial URI, and a default save name (SaveFile mode).
 */

#include "picker.h"
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* mode: 0 = OpenFile (single), 1 = OpenFile (multiple), 2 = OpenFile (folder), 3 = SaveFile
 * Defined outside the OPTICS_WINDOW_HAVE_PORTAL_WATCH gate: the stub pick_uri below
 * uses the same type. */
typedef enum : uint32_t {
    PICK_OPEN,
    PICK_OPEN_MULTI,
    PICK_FOLDER,
    PICK_SAVE,
} pick_mode;

#ifdef OPTICS_WINDOW_HAVE_PORTAL_WATCH
#include "a11y/a11y_internal.h"

#include <poll.h>
#include <systemd/sd-bus.h>

#ifdef OPTICS_WINDOW_BACKEND_WAYLAND
#include <wayland-client.h>

/* Implemented by wayland/state.c (hidden visibility within liboptics_window). */
struct wl_display *optics_window_wayland__display(void);
const char *optics_window_wayland__foreign_handle(void);
#endif

typedef struct optics_window_picker_response {
    picker_selection selection;
    bool done;
    int result;
} optics_window_picker_response;

/* FileChooser takes a NUL-terminated local path (ay), including for SaveFile. */
static int append_folder_option(sd_bus_message *message, const char *uri) {
    const size_t cap = strlen(uri) + 1;
    char *path = malloc(cap);
    if (!path)
        return -ENOMEM;
    const optics_window_file_uri_to_path_opts opts = {.uri = uri, .out_path = path, .out_cap = cap};
    if (optics_window_file_uri_to_path(&opts) != 0) {
        free(path);
        return 0; /* Ignore an unusable optional hint. */
    }
    int rc = sd_bus_message_open_container(message, SD_BUS_TYPE_DICT_ENTRY, "sv");
    if (rc >= 0)
        rc = sd_bus_message_append(message, "s", "current_folder");
    if (rc >= 0)
        rc = sd_bus_message_open_container(message, SD_BUS_TYPE_VARIANT, "ay");
    if (rc >= 0)
        rc = sd_bus_message_append_array(message, SD_BUS_TYPE_BYTE, path, strlen(path) + 1);
    free(path);
    if (rc >= 0)
        rc = sd_bus_message_close_container(message);
    if (rc >= 0)
        rc = sd_bus_message_close_container(message);
    return rc;
}

/* Append the "filters" option as a(sa(us)) — see the FileChooser portal spec. */
static int append_filters_option(sd_bus_message *message,
                                 const optics_window_file_filter *filters) {
    if (!filters)
        return 0;
    int rc = sd_bus_message_open_container(message, SD_BUS_TYPE_DICT_ENTRY, "sv");
    if (rc < 0)
        return rc;
    rc = sd_bus_message_append(message, "s", "filters");
    if (rc >= 0)
        rc = sd_bus_message_open_container(message, SD_BUS_TYPE_VARIANT, "a(sa(us))");
    if (rc >= 0)
        rc = sd_bus_message_open_container(message, SD_BUS_TYPE_ARRAY, "(sa(us))");
    while (rc >= 0 && filters->name) {
        rc = sd_bus_message_open_container(message, SD_BUS_TYPE_STRUCT, "sa(us)");
        if (rc < 0)
            break;
        rc = sd_bus_message_append(message, "s", filters->name);
        if (rc >= 0)
            rc = sd_bus_message_open_container(message, SD_BUS_TYPE_ARRAY, "(us)");
        /* Parse the semicolon-separated glob list into individual (us) pairs. */
        if (rc >= 0 && (!filters->pattern || !*filters->pattern)) {
            rc = sd_bus_message_append(message, "(us)", 0u, "*");
        } else if (rc >= 0) {
            const char *p = filters->pattern;
            while (rc >= 0 && *p) {
                const char *semi = strchr(p, ';');
                size_t len = semi ? (size_t)(semi - p) : strlen(p);
                if (len > 0) {
                    rc = sd_bus_message_open_container(message, SD_BUS_TYPE_STRUCT, "us");
                    if (rc >= 0)
                        rc = sd_bus_message_append(message, "u", 0u);
                    char *pattern = nullptr;
                    if (rc >= 0)
                        rc = sd_bus_message_append_string_space(message, len, &pattern);
                    if (rc >= 0)
                        memcpy(pattern, p, len);
                    if (rc >= 0)
                        rc = sd_bus_message_close_container(message);
                }
                if (!semi)
                    break;
                p = semi + 1;
            }
        }
        if (rc >= 0)
            rc = sd_bus_message_close_container(message); /* (us) array */
        if (rc >= 0)
            rc = sd_bus_message_close_container(message); /* struct     */
        ++filters;
    }
    if (rc >= 0)
        rc = sd_bus_message_close_container(message); /* array       */
    if (rc >= 0)
        rc = sd_bus_message_close_container(message); /* variant     */
    if (rc >= 0)
        rc = sd_bus_message_close_container(message); /* dict entry  */
    return rc;
}

static int on_picker_response(sd_bus_message *message, void *userdata, sd_bus_error *error) {
    (void)error;
    optics_window_picker_response *response = userdata;
    response->done = true;
    uint32_t portal_result;
    if (sd_bus_message_read(message, "u", &portal_result) <= 0)
        return 0;
    if (portal_result != 0) {
        if (portal_result == 1)
            response->result = OPTICS_WINDOW_PICK_CANCELLED;
        return 0;
    }

    if (sd_bus_message_enter_container(message, SD_BUS_TYPE_ARRAY, "{sv}") <= 0)
        return 0;
    while (sd_bus_message_enter_container(message, SD_BUS_TYPE_DICT_ENTRY, "sv") > 0) {
        const char *key = nullptr;
        if (sd_bus_message_read(message, "s", &key) <= 0)
            return 0;
        if (strcmp(key, "uris") == 0) {
            if (sd_bus_message_enter_container(message, SD_BUS_TYPE_VARIANT, "as") <= 0 ||
                sd_bus_message_enter_container(message, SD_BUS_TYPE_ARRAY, "s") <= 0)
                return 0;
            const char *uri = nullptr;
            int rc;
            while ((rc = sd_bus_message_read(message, "s", &uri)) > 0)
                picker_append(&response->selection, uri);
            if (rc == 0)
                response->result = picker_finish(&response->selection);
            return 0;
        }
        if (sd_bus_message_skip(message, "v") < 0 || sd_bus_message_exit_container(message) < 0)
            return 0;
    }
    return 0;
}

static int pick_uri(const optics_window_file_dialog_opts *opts, pick_mode mode) {
    if (!opts || !opts->out_path || !opts->out_cap)
        return OPTICS_WINDOW_PICK_UNAVAILABLE;
    opts->out_path[0] = '\0';

    const char *title;
    const char *method;
    switch (mode) {
    case PICK_OPEN_MULTI:
        title = (opts->title) ? opts->title : "Open Files";
        method = "OpenFile";
        break;
    case PICK_FOLDER:
        title = (opts->title) ? opts->title : "Open Folder";
        method = "OpenFile";
        break;
    case PICK_SAVE:
        title = (opts->title) ? opts->title : "Save As";
        method = "SaveFile";
        break;
    case PICK_OPEN:
    default:
        title = (opts->title) ? opts->title : "Open File";
        method = "OpenFile";
        break;
    }

    sd_bus *bus = nullptr;
    sd_bus_message *call = nullptr;
    sd_bus_message *reply = nullptr;
    sd_bus_slot *slot = nullptr;
    sd_bus_error error = SD_BUS_ERROR_NULL;
    int result = OPTICS_WINDOW_PICK_UNAVAILABLE; /* bus/portal setup failures */

    int rc = sd_bus_open_user(&bus);
    if (rc < 0)
        goto cleanup;
    rc = sd_bus_message_new_method_call(bus, &call, "org.freedesktop.portal.Desktop",
                                        "/org/freedesktop/portal/desktop",
                                        "org.freedesktop.portal.FileChooser", method);
    if (rc < 0)
        goto cleanup;
    /* parent_window: "wayland:<xdg-foreign handle>" when the compositor
     * exported one (wayland/state.c); empty means "no parent" — the picker is
     * then not modal to us, which some portals render as a free window. */
    char parent[128] = "";
#ifdef OPTICS_WINDOW_BACKEND_WAYLAND
    const char *foreign = optics_window_wayland__foreign_handle();
    if (foreign)
        (void)snprintf(parent, sizeof parent, "wayland:%s", foreign);
#endif
    rc = sd_bus_message_append(call, "ss", parent, title);
    if (rc < 0)
        goto cleanup;
    rc = sd_bus_message_open_container(call, SD_BUS_TYPE_ARRAY, "{sv}");
    if (rc < 0)
        goto cleanup;

    struct timespec now = {};
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    char token[64];
    (void)snprintf(token, sizeof token, "optics_%ld_%ld", (long)now.tv_sec, now.tv_nsec);
    rc = sd_bus_message_append(call, "{sv}", "handle_token", "s", token);
    if (rc >= 0 && mode != PICK_SAVE && (mode == PICK_FOLDER || opts->directory_only))
        rc = sd_bus_message_append(call, "{sv}", "directory", "b", 1);
    if (rc >= 0 && mode == PICK_OPEN_MULTI)
        rc = sd_bus_message_append(call, "{sv}", "multiple", "b", 1);
    if (rc >= 0 && opts->filters)
        rc = append_filters_option(call, opts->filters);
    if (rc >= 0 && opts->initial_uri)
        rc = append_folder_option(call, opts->initial_uri);
    if (rc >= 0 && mode == PICK_SAVE && opts->default_name)
        rc = sd_bus_message_append(call, "{sv}", "current_name", "s", opts->default_name);
    if (rc >= 0)
        rc = sd_bus_message_close_container(call);
    if (rc < 0)
        goto cleanup;

    optics_window_picker_response response = {
        .selection = {.opts = opts, .multiple = mode == PICK_OPEN_MULTI},
        .result = OPTICS_WINDOW_PICK_UNAVAILABLE,
    };
    /* Register before sending the request. A fast portal implementation is
     * allowed to emit Response immediately, before the method reply reaches
     * us. This dedicated bus connection has only this one picker request, so
     * matching any Request.Response path is both safe and race-free. */
    rc = sd_bus_match_signal(bus, &slot, "org.freedesktop.portal.Desktop", nullptr,
                             "org.freedesktop.portal.Request", "Response", on_picker_response,
                             &response);
    if (rc < 0)
        goto cleanup;

    rc = sd_bus_call(bus, call, 0, &error, &reply);
    if (rc < 0)
        goto cleanup;
    const char *request_path = nullptr;
    rc = sd_bus_message_read(reply, "o", &request_path);
    if (rc < 0 || !request_path)
        goto cleanup;

    /* Wait for the Response signal. The wait pumps THREE event sources so
     * the app stays alive while the modal picker is open:
     *   - the portal bus fd (the answer we are waiting for),
     *   - the Wayland display fd — the compositor pings xdg_wm_base while a
     *     modal dialog is up; not answering marks the window unresponsive
     *     (the audit's "file dialog freezes the app" defect),
     *   - the AT-SPI bus fd — screen readers keep being served.
     * The 250 ms cap only keeps the sd-bus poll masks fresh. */
    while (!response.done) {
        do {
            rc = sd_bus_process(bus, nullptr);
        } while (rc > 0 && !response.done);
        if (rc < 0)
            goto cleanup;
        if (response.done)
            break;

        struct pollfd pfds[3];
        int n = 0;
        int a11y_idx = -1;
        int bus_fd = sd_bus_get_fd(bus);
        if (bus_fd < 0)
            goto cleanup;
        pfds[n++] = (struct pollfd){.fd = bus_fd, .events = (short)sd_bus_get_events(bus)};

#ifdef OPTICS_WINDOW_BACKEND_WAYLAND
        int wl_idx = -1;
        struct wl_display *wl = optics_window_wayland__display();
        if (wl) {
            /* Flush + drain anything already queued, then watch for more. */
            if (wl_display_dispatch_pending(wl) < 0)
                goto cleanup;
            if (wl_display_flush(wl) < 0 && errno != EAGAIN)
                goto cleanup;
            wl_idx = n;
            pfds[n++] = (struct pollfd){.fd = wl_display_get_fd(wl), .events = POLLIN};
        }
#endif
        int afd = optics_window_a11y__fd();
        short aev = optics_window_a11y__poll_events();
        if (afd >= 0 && aev != 0) {
            a11y_idx = n;
            pfds[n++] = (struct pollfd){.fd = afd, .events = aev};
        }

        if (poll(pfds, n, 250) < 0) {
            if (errno == EINTR)
                continue;
            goto cleanup;
        }

#ifdef OPTICS_WINDOW_BACKEND_WAYLAND
        if (wl_idx >= 0) {
            short events = pfds[wl_idx].revents;
            if (events & (POLLERR | POLLHUP | POLLNVAL))
                goto cleanup;
            /* The event-loop thread owns dispatch during this modal wait. */
            if ((events & POLLIN) && wl_display_dispatch(wl) < 0)
                goto cleanup;
        }
#endif
        if (a11y_idx >= 0 && pfds[a11y_idx].revents)
            optics_window_a11y__pump();
    }
    result = response.result;

cleanup:
    sd_bus_error_free(&error);
    sd_bus_slot_unref(slot);
    sd_bus_message_unref(reply);
    sd_bus_message_unref(call);
    sd_bus_unref(bus);
    return result;
}

#else

static int pick_uri(const optics_window_file_dialog_opts *opts, pick_mode mode) {
    (void)mode;
    if (opts && opts->out_path && opts->out_cap)
        opts->out_path[0] = '\0';
    return OPTICS_WINDOW_PICK_UNAVAILABLE;
}

#endif

OPTICS_WINDOW_API int optics_window_pick_file(const optics_window_file_dialog_opts *opts) {
    return pick_uri(opts, PICK_OPEN);
}

OPTICS_WINDOW_API int optics_window_pick_folder(const optics_window_file_dialog_opts *opts) {
    return pick_uri(opts, PICK_FOLDER);
}

OPTICS_WINDOW_API int optics_window_pick_save_path(const optics_window_file_dialog_opts *opts) {
    return pick_uri(opts, PICK_SAVE);
}

OPTICS_WINDOW_API int optics_window_pick_files(const optics_window_file_dialog_opts *opts) {
    return pick_uri(opts, PICK_OPEN_MULTI);
}
