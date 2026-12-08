/* test_window_conformance.c — ADR-0202 Conforms tier backend gate.
 *
 * Opens a real OS window through optics_window_run(), verifies that the
 * swapchain presents expected pixels via OPTICS_WINDOW_CAPTURE, injects native
 * input (on Win32 via PostMessageW; cross-thread wakeup on POSIX), verifies
 * the resulting optics_window_event stream and the updated presented pixels,
 * and closes the window cleanly via optics_window_close().
 *
 * Without a display server (e.g. headless Linux without WAYLAND_DISPLAY), the
 * test skips (exit 77) unless OPTICS_TEST_REQUIRE_CONFORMS=1 is set, in which
 * case a missing display is a hard failure.
 */

#include "optics_test.h"

#include <optics/gfx.h>
#include <optics/window.h>

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#include <time.h>
#endif

#define WIN_W 320
#define WIN_H 240
#define WAIT_TIMEOUT_MS 8000

static const char *const WINDOW_TITLE = "optics-conformance";

typedef struct conformance_state {
    char capture_path[1024];
    char capture_tmp[1028];

    _Atomic int phase; /* 0 = red, 1 = green */
    _Atomic bool started;
    _Atomic bool saw_red;
    _Atomic bool saw_green;
    _Atomic bool driver_failed;

    /* Native input verification (exercised on Win32 via PostMessageW). */
    _Atomic bool saw_pointer_move;
    _Atomic bool saw_button_down;
    _Atomic bool saw_button_up;
    _Atomic bool saw_key_a_down;
    _Atomic bool saw_key_a_up;
} conformance_state;

static void sleep_ms(uint32_t ms) {
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec ts = {
        .tv_sec = (time_t)(ms / 1000u),
        .tv_nsec = (long)((ms % 1000u) * 1000000u),
    };
    nanosleep(&ts, nullptr);
#endif
}

static void make_capture_path(char *out, size_t cap, const char *suffix) {
    const char *dir = getenv("TMPDIR");
    if (!dir || !dir[0])
        dir = getenv("TEMP");
    if (!dir || !dir[0])
        dir = "/tmp";
    snprintf(out, cap, "%s/optics_window_conformance.ppm%s", dir, suffix);
}

static bool pixel_near(unsigned char got, unsigned char want) {
    int diff = (int)got - (int)want;
    return diff >= -3 && diff <= 3;
}

/* Read the center RGB pixel from a P6 PPM file. Returns false if the file does
 * not exist yet or is incomplete. */
static bool read_ppm_center(const char *path, uint32_t *out_w, uint32_t *out_h,
                            unsigned char out_rgb[3]) {
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;

    char magic[4] = {};
    unsigned w = 0, h = 0, maxv = 0;
    if (fscanf(f, "%3s %u %u %u", magic, &w, &h, &maxv) != 4 || strcmp(magic, "P6") != 0 ||
        w == 0 || h == 0 || maxv != 255u) {
        fclose(f);
        return false;
    }
    int sep = fgetc(f);
    if (sep == EOF) {
        fclose(f);
        return false;
    }

    const size_t pixel_index = ((size_t)(h / 2u) * (size_t)w) + (size_t)(w / 2u);
    const long offset = (long)(pixel_index * 3u);
    if (fseek(f, offset, SEEK_CUR) != 0) {
        fclose(f);
        return false;
    }
    unsigned char rgb[3] = {};
    const size_t got = fread(rgb, 1u, 3u, f);
    fclose(f);
    if (got != 3u)
        return false;

    *out_w = w;
    *out_h = h;
    memcpy(out_rgb, rgb, 3u);
    return true;
}

static bool wait_for_center_color(const char *path, unsigned char r, unsigned char g,
                                  unsigned char b, int timeout_ms) {
    const int64_t deadline = optics_window_now_ns() + (int64_t)timeout_ms * 1000000ll;
    while (optics_window_now_ns() < deadline) {
        uint32_t w = 0, h = 0;
        unsigned char rgb[3] = {};
        if (read_ppm_center(path, &w, &h, rgb) && pixel_near(rgb[0], r) && pixel_near(rgb[1], g) &&
            pixel_near(rgb[2], b)) {
            return true;
        }
        sleep_ms(20u);
    }
    return false;
}

static bool on_start(optics_gfx_device *device, void *user) {
    (void)device;
    conformance_state *st = user;
    atomic_store_explicit(&st->started, true, memory_order_release);
    return true;
}

static void on_record(optics_gfx_encoder *enc, float scale, void *user) {
    conformance_state *st = user;
    const int phase = atomic_load_explicit(&st->phase, memory_order_acquire);
    const optics_gfx_color fill = (phase == 0) ? optics_gfx_color_rgba_premul(200, 40, 40, 255)
                                               : optics_gfx_color_rgba_premul(40, 200, 40, 255);
    optics_gfx_geometry geom =
        optics_gfx_geom_rect((optics_gfx_rect){0.0f, 0.0f, 4096.0f, 4096.0f});
    optics_gfx_brush brush = optics_gfx_brush_solid(fill);
    optics_gfx_encoder_scale(enc, &(optics_gfx_encoder_scale_opts){.sx = scale, .sy = scale});
    optics_gfx_encoder_draw_geometry(
        enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &geom, .brush = &brush});
}

static optics_window_event_disposition on_event(optics_window_event *ev, void *user) {
    conformance_state *st = user;
    if (!ev)
        return OPTICS_WINDOW_EVENT_PASS;

    switch (ev->type) {
    case OPTICS_WINDOW_EVENT_POINTER_MOVE:
        if (ev->pointer.x >= 70.0f && ev->pointer.x <= 90.0f && ev->pointer.y >= 50.0f &&
            ev->pointer.y <= 70.0f) {
            atomic_store_explicit(&st->saw_pointer_move, true, memory_order_release);
        }
        break;
    case OPTICS_WINDOW_EVENT_POINTER_BUTTON:
        if (ev->button.button == OPTICS_WINDOW_BUTTON_LEFT) {
            if (ev->button.pressed)
                atomic_store_explicit(&st->saw_button_down, true, memory_order_release);
            else
                atomic_store_explicit(&st->saw_button_up, true, memory_order_release);
        }
        break;
    case OPTICS_WINDOW_EVENT_KEY:
        if (ev->keyboard.key == 'a') {
            if (ev->keyboard.pressed) {
                atomic_store_explicit(&st->saw_key_a_down, true, memory_order_release);
                atomic_store_explicit(&st->phase, 1, memory_order_release);
                optics_window_request_animation_frame();
            } else {
                atomic_store_explicit(&st->saw_key_a_up, true, memory_order_release);
            }
        }
        break;
    default:
        break;
    }
    return OPTICS_WINDOW_EVENT_PASS;
}

#ifndef _WIN32
static void main_advance_phase(void *user) {
    conformance_state *st = user;
    atomic_store_explicit(&st->phase, 1, memory_order_release);
    optics_window_request_animation_frame();
}
#endif

static void main_close_window(void *user) {
    (void)user;
    optics_window_close();
}

static void run_driver(conformance_state *st) {
    /* 1. Wait for the initial red frame to land in OPTICS_WINDOW_CAPTURE. */
    if (!wait_for_center_color(st->capture_path, 200u, 40u, 40u, WAIT_TIMEOUT_MS)) {
        fprintf(stderr, "conformance: timed out waiting for initial red frame capture\n");
        atomic_store_explicit(&st->driver_failed, true, memory_order_release);
        (void)optics_window_post_to_main_thread(main_close_window, nullptr);
        return;
    }
    atomic_store_explicit(&st->saw_red, true, memory_order_release);

    /* 2. Drive Phase 1: native Win32 input injection on Windows, cross-thread
     *    main-loop wakeup on POSIX until headless virtual-input is wired. */
#ifdef _WIN32
    HWND hwnd = nullptr;
    const int64_t find_deadline = optics_window_now_ns() + 2000ll * 1000000ll;
    while (!hwnd && optics_window_now_ns() < find_deadline) {
        hwnd = FindWindowW(nullptr, L"optics-conformance");
        if (!hwnd)
            sleep_ms(10u);
    }
    if (!hwnd) {
        fprintf(stderr, "conformance: FindWindowW failed to locate optics-conformance window\n");
        atomic_store_explicit(&st->driver_failed, true, memory_order_release);
        (void)optics_window_post_to_main_thread(main_close_window, nullptr);
        return;
    }
    const LPARAM pos = MAKELPARAM(80, 60);
    (void)PostMessageW(hwnd, WM_MOUSEMOVE, 0, pos);
    (void)PostMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, pos);
    (void)PostMessageW(hwnd, WM_LBUTTONUP, 0, pos);
    (void)PostMessageW(hwnd, WM_KEYDOWN, 'A', 1);
    (void)PostMessageW(hwnd, WM_KEYUP, 'A', (LPARAM)(1u | (1u << 30) | (1u << 31)));
#else
    (void)optics_window_post_to_main_thread(main_advance_phase, st);
#endif

    /* 3. Wait for the updated green frame to land in OPTICS_WINDOW_CAPTURE. */
    if (!wait_for_center_color(st->capture_path, 40u, 200u, 40u, WAIT_TIMEOUT_MS)) {
        fprintf(stderr, "conformance: timed out waiting for phase-1 green frame capture\n");
        atomic_store_explicit(&st->driver_failed, true, memory_order_release);
    } else {
        atomic_store_explicit(&st->saw_green, true, memory_order_release);
    }

    /* 4. Request clean close on the main window loop thread. */
    (void)optics_window_post_to_main_thread(main_close_window, nullptr);
}

#ifdef _WIN32
static DWORD WINAPI driver_thread_proc(LPVOID param) {
    run_driver((conformance_state *)param);
    return 0;
}
#else
static void *driver_thread_proc(void *param) {
    run_driver((conformance_state *)param);
    return nullptr;
}
#endif

#ifndef _WIN32
static bool require_conforms(void) {
    const char *req = getenv("OPTICS_TEST_REQUIRE_CONFORMS");
    return req && req[0] && strcmp(req, "0") != 0;
}
#endif

int main(void) {
#if defined(__linux__)
    const char *wl = getenv("WAYLAND_DISPLAY");
    if (!wl || !wl[0]) {
        if (require_conforms()) {
            fprintf(stderr, "conformance: WAYLAND_DISPLAY is unset under "
                            "OPTICS_TEST_REQUIRE_CONFORMS=1\n");
            return 1;
        }
        OT_SKIP("no WAYLAND_DISPLAY");
    }
#elif defined(__APPLE__)
    if (!require_conforms()) {
        OT_SKIP("macOS conformance requires an interactive GUI session with Metal");
    }
#endif

    conformance_state st = {};
    make_capture_path(st.capture_path, sizeof st.capture_path, "");
    make_capture_path(st.capture_tmp, sizeof st.capture_tmp, ".tmp");
    (void)remove(st.capture_path);
    (void)remove(st.capture_tmp);

    optics_test_setenv("OPTICS_WINDOW_CAPTURE", st.capture_path);
    optics_test_setenv("OPTICS_WINDOW_CAPTURE_INTERVAL_MS", "1");

#ifdef _WIN32
    HANDLE thread = CreateThread(nullptr, 0, driver_thread_proc, &st, 0, nullptr);
    OT_REQUIRE(thread != nullptr);
#else
    pthread_t thread;
    OT_REQUIRE(pthread_create(&thread, nullptr, driver_thread_proc, &st) == 0);
#endif

    const optics_window_opts opts = {
        .title = WINDOW_TITLE,
        .app_id = "org.optics.conformance",
        .width = WIN_W,
        .height = WIN_H,
        .start = on_start,
        .record = on_record,
        .on_event = on_event,
        .user = &st,
    };
    const int rc = optics_window_run(&opts);

#ifdef _WIN32
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
#else
    (void)pthread_join(thread, nullptr);
#endif

    (void)remove(st.capture_path);
    (void)remove(st.capture_tmp);

    OT_EXPECT(rc == 0);
    OT_EXPECT(atomic_load_explicit(&st.started, memory_order_acquire));
    OT_EXPECT(!atomic_load_explicit(&st.driver_failed, memory_order_acquire));
    OT_EXPECT(atomic_load_explicit(&st.saw_red, memory_order_acquire));
    OT_EXPECT(atomic_load_explicit(&st.saw_green, memory_order_acquire));
#ifdef _WIN32
    OT_EXPECT(atomic_load_explicit(&st.saw_pointer_move, memory_order_acquire));
    OT_EXPECT(atomic_load_explicit(&st.saw_button_down, memory_order_acquire));
    OT_EXPECT(atomic_load_explicit(&st.saw_button_up, memory_order_acquire));
    OT_EXPECT(atomic_load_explicit(&st.saw_key_a_down, memory_order_acquire));
    OT_EXPECT(atomic_load_explicit(&st.saw_key_a_up, memory_order_acquire));
#endif
    return OT_REPORT();
}
