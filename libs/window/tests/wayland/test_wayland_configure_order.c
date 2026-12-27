/* Force the interleaving of a slow GPU frame and a resize configure.
 * Hold an already acquired old-size frame in the actual presenter until
 * the event thread handles the new size. The companion checks wire order. */
#include "optics_test.h"
#include <optics/window.h>

#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

struct optics_window_ui_snapshot {
    bool expanded;
};

static pthread_t main_thread;
static sem_t configured;
static bool requested, resized, unsupported;
static bool require_fullscreen_resize;
static bool inline_present, timed_out;
static unsigned submitted, new_frames;

static void request_resize(void *user) {
    (void)user;
    requested = true;
    if (!require_fullscreen_resize && optics_window_get_state().can_maximize) {
        optics_window_maximize();
    } else if (require_fullscreen_resize || optics_window_get_frame_hints().can_fullscreen) {
        /* The private Sway fixture supports fullscreen even when an older
         * release omits it from wm_capabilities. Require a real resize and
         * the corresponding wire order regardless of its advertised hints.
         * Outside that fixture, respect the compositor's capabilities. */
        optics_window_fullscreen();
    } else {
        unsupported = true;
        optics_window_close();
        OT_EXPECT(sem_post(&configured) == 0);
    }
}

static bool expanded(void) {
    const optics_window_state state = optics_window_get_state();
    return state.maximized || state.fullscreen;
}

static void finish(void *user) {
    (void)user;
    optics_window_close();
}

static optics_window_event_disposition on_event(optics_window_event *ev, void *user) {
    (void)user;
    if (ev->type == OPTICS_WINDOW_EVENT_RESIZE && requested && !resized && expanded()) {
        resized = true;
        fprintf(stderr, "probe: expanded resize\n");
        OT_EXPECT(sem_post(&configured) == 0);
    }
    return OPTICS_WINDOW_EVENT_PASS;
}

static void frame(void *user, const optics_window_input *in, optics_window_ui_frame *out) {
    (void)user;
    (void)in;
    out->damaged = true;
    out->animating = true;
}

static optics_gfx_result snapshot(void *user, optics_window_ui_snapshot **out) {
    (void)user;
    /* Static, immutable snapshots outlive the mailbox and all submissions. */
    static optics_window_ui_snapshot normal, large = {.expanded = true};
    *out = expanded() ? &large : &normal;
    return OPTICS_GFX_OK;
}

static optics_gfx_result activate(void *user, optics_window_ui_snapshot *snap) {
    (void)user;
    (void)snap;
    return OPTICS_GFX_OK;
}

static optics_gfx_result submit(const optics_window_ui_snapshot *snap, optics_gfx_canvas *canvas) {
    (void)canvas;
    if (pthread_equal(pthread_self(), main_thread)) {
        inline_present = true;
        optics_window_close();
        return OPTICS_GFX_OK;
    }
    /* Warm up the swapchain first. Block only the renderer, before it takes
     * the surface lock. No sleep or assumption about GPU speed is needed. */
    if (++submitted == 3 && !snap->expanded) {
        if (optics_window_post_to_main_thread(request_resize, nullptr) != 0)
            return OPTICS_GFX_ERROR_BACKEND_FAILURE;
        struct timespec deadline;
        timespec_get(&deadline, TIME_UTC);
        deadline.tv_sec += 4;
        int rc;
        do {
            rc = sem_timedwait(&configured, &deadline);
        } while (rc != 0 && errno == EINTR);
        if (rc != 0) {
            if (errno != ETIMEDOUT || optics_window_post_to_main_thread(finish, nullptr) != 0)
                return OPTICS_GFX_ERROR_BACKEND_FAILURE;
            timed_out = true;
        }
    }
    if (snap->expanded) {
        if (++new_frames == 1)
            fprintf(stderr, "probe: submitting expanded frame\n");
        /* The previous packet has now completed its present. */
        if (new_frames == 2 && optics_window_post_to_main_thread(finish, nullptr) != 0)
            return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    return OPTICS_GFX_OK;
}

int main(void) {
    OT_REQUIRE_CONFORMS();
    const char *required = getenv("OPTICS_TEST_REQUIRE_FULLSCREEN_RESIZE");
    require_fullscreen_resize = required && required[0] == '1';
    main_thread = pthread_self();
    OT_REQUIRE(sem_init(&configured, 0, 0) == 0);
    const optics_window_ui_host ui = {
        .frame = frame,
        .snapshot_create = snapshot,
        .snapshot_submit = submit,
        .snapshot_activate = activate,
    };
    const int rc = optics_window_run(&(optics_window_opts){
        .title = "Optics configure order",
        .app_id = "org.optics.configure-order",
        .dark = true,
        .client_side_decorations = true,
        .width = 320,
        .height = 240,
        .ui = &ui,
        .on_event = on_event,
    });
    OT_EXPECT(sem_destroy(&configured) == 0);
    OT_REQUIRE(rc == 0);
    /* The private Sway fixture guarantees this transition. A skip there
     * would mask a missing configure, a stalled presenter or a lost resize. */
    if (require_fullscreen_resize) {
        OT_REQUIRE(!inline_present);
        OT_REQUIRE(requested);
        OT_REQUIRE(resized);
        OT_REQUIRE(!timed_out);
    }
    OT_SKIP_IF(inline_present, "Wayland presenter thread unavailable");
    OT_SKIP_IF(unsupported, "compositor offers neither maximize nor fullscreen");
    OT_SKIP_IF(!requested && new_frames, "compositor started the window expanded");
    OT_REQUIRE(requested);
    OT_SKIP_IF(timed_out && !resized, "compositor did not grant the resize");
    OT_EXPECT(!timed_out && resized && new_frames >= 2);
    return OT_REPORT();
}
