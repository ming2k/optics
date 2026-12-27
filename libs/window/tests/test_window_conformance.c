/* test_window_conformance.c — ADR-0202 Conforms tier backend gate.
 *
 * Opens a real OS window through optics_window_run(), verifies that the
 * swapchain presents expected pixels via OPTICS_WINDOW_CAPTURE, injects native
 * input (Win32 via PostMessageW; Wayland via a virtual pointer in
 * headless CI, or cross-thread wakeup on a live desktop to avoid hijacking the
 * user's cursor), verifies the resulting optics_window_event stream and the
 * updated presented pixels, and closes the window cleanly via
 * optics_window_close().
 *
 * Real-window conformance is strictly opt-in on all platforms (Linux, Windows,
 * macOS) to keep local test runs silent and non-intrusive: the test skips
 * (exit 77) unless OPTICS_TEST_REQUIRE_CONFORMS=1 is set. When enabled on
 * Linux, a missing WAYLAND_DISPLAY is a hard failure.
 */

#include "optics_test.h"
#if defined(__linux__)
#include "wayland/wayland_test_pointer.h"
#endif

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
#include <unistd.h>
#endif

#define WIN_W 320
#define WIN_H 240
#define WAIT_TIMEOUT_MS 8000

static const char *const WINDOW_TITLE = "optics-conformance";

typedef struct conformance_state {
    char capture_path[1024];
    char capture_tmp[1028];

    optics_window_cursor_id tool;
    _Atomic int phase; /* 0 = red, 1 = green */
    _Atomic bool started;
    _Atomic bool loop_done;
    _Atomic bool saw_red;
    _Atomic bool saw_green;
    _Atomic bool driver_failed;

    /* Native input verification (Win32 PostMessageW; isolated Sway virtual pointer). */
    bool client_frame;
    bool expect_pointer_input;
    bool expect_key_input;
    _Atomic bool saw_pointer_move;
    unsigned scroll_events;
    bool saw_one_notch;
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
#ifdef _WIN32
    const unsigned long pid = (unsigned long)GetCurrentProcessId();
#else
    const unsigned long pid = (unsigned long)getpid();
#endif
    snprintf(out, cap, "%s/optics_window_conformance_%lu.ppm%s", dir, pid, suffix);
}

#if defined(__linux__)
static bool trace_has_paint_and_present(const char *path) {
    FILE *capture = fopen(path, "r");
    if (!capture)
        return false;
    char line[256];
    bool painted = false, presented = false;
    while (fgets(line, sizeof line, capture)) {
        const char *host = strstr(line, " host_record_ns=");
        painted |= strstr(line, " paint build_ns=") != nullptr;
        presented |= strstr(line, " present acquire_ns=") != nullptr &&
                     strstr(line, " result=0\n") != nullptr && host &&
                     strtoll(host + strlen(" host_record_ns="), nullptr, 10) > 0;
    }
    fclose(capture);
    return painted && presented;
}
#endif

static bool pixel_near(unsigned char got, unsigned char want) {
    int diff = (int)got - (int)want;
    return diff >= -3 && diff <= 3;
}

static bool parse_ppm_center_bytes(const unsigned char *buf, size_t len, uint32_t *out_w,
                                   uint32_t *out_h, unsigned char out_rgb[3]) {
    if (len < 16u || buf[0] != 'P' || buf[1] != '6')
        return false;
    size_t i = 2u;
    unsigned vals[3] = {};
    for (int k = 0; k < 3; ++k) {
        while (i < len && (buf[i] == ' ' || buf[i] == '\n' || buf[i] == '\r' || buf[i] == '\t'))
            ++i;
        if (i >= len || buf[i] < '0' || buf[i] > '9')
            return false;
        unsigned v = 0;
        while (i < len && buf[i] >= '0' && buf[i] <= '9') {
            v = v * 10u + (unsigned)(buf[i] - '0');
            ++i;
        }
        vals[k] = v;
    }
    if (i >= len || vals[0] == 0 || vals[1] == 0 || vals[2] != 255u)
        return false;
    ++i; /* single whitespace byte after maxval */
    const size_t w = vals[0];
    const size_t h = vals[1];
    const size_t need = w * h * 3u;
    if (len - i < need)
        return false;
    const size_t center = ((h / 2u) * w + (w / 2u)) * 3u;
    *out_w = (uint32_t)w;
    *out_h = (uint32_t)h;
    memcpy(out_rgb, buf + i + center, 3u);
    return true;
}

/* Read the center RGB pixel from a P6 PPM file. On Windows we open with
 * FILE_SHARE_DELETE so reading never blocks MoveFileExA in frame_capture.c. */
static bool read_ppm_center(const char *path, uint32_t *out_w, uint32_t *out_h,
                            unsigned char out_rgb[3]) {
#ifdef _WIN32
    HANDLE h =
        CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER sz = {};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 64 * 1024 * 1024) {
        CloseHandle(h);
        return false;
    }
    const size_t len = (size_t)sz.QuadPart;
    unsigned char *buf = malloc(len);
    if (!buf) {
        CloseHandle(h);
        return false;
    }
    DWORD got = 0;
    const BOOL ok = ReadFile(h, buf, (DWORD)len, &got, nullptr);
    CloseHandle(h);
    const bool parsed =
        ok && got == (DWORD)len && parse_ppm_center_bytes(buf, len, out_w, out_h, out_rgb);
    free(buf);
    return parsed;
#else
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return false;
    }
    const long sz = ftell(f);
    rewind(f);
    if (sz <= 0 || sz > 64 * 1024 * 1024) {
        fclose(f);
        return false;
    }
    const size_t len = (size_t)sz;
    unsigned char *buf = malloc(len);
    if (!buf) {
        fclose(f);
        return false;
    }
    const size_t got = fread(buf, 1u, len, f);
    fclose(f);
    const bool parsed = got == len && parse_ppm_center_bytes(buf, len, out_w, out_h, out_rgb);
    free(buf);
    return parsed;
#endif
}

static bool wait_for_center_color(const conformance_state *st, unsigned char r, unsigned char g,
                                  unsigned char b, int timeout_ms) {
    const int64_t deadline = optics_window_now_ns() + (int64_t)timeout_ms * 1000000ll;
    while (optics_window_now_ns() < deadline) {
        if (atomic_load_explicit(&st->loop_done, memory_order_acquire))
            return false;
        uint32_t w = 0, h = 0;
        unsigned char rgb[3] = {};
        if (read_ppm_center(st->capture_path, &w, &h, rgb) && pixel_near(rgb[0], r) &&
            pixel_near(rgb[1], g) && pixel_near(rgb[2], b)) {
            return true;
        }
        sleep_ms(20u);
    }
    return false;
}

static bool on_start(optics_gfx_device *device, void *user) {
    (void)device;
    conformance_state *st = user;
    const optics_window_state state = optics_window_get_state();
    if (st->client_frame)
        OT_EXPECT(state.decoration == OPTICS_WINDOW_DECORATION_CLIENT);
    else if (optics_window_supports(OPTICS_WINDOW_CAP_DECORATIONS))
        OT_EXPECT(state.decoration == OPTICS_WINDOW_DECORATION_NATIVE);
    else
        OT_EXPECT(state.decoration != OPTICS_WINDOW_DECORATION_NONE);
    /* Exercise native copies with caller storage that ends at callback return. */
    uint8_t pixels[16 * 16 * 4] = {};
    for (size_t i = 0; i < sizeof pixels; i += 4)
        pixels[i + 3] = 255;
    const optics_window_cursor_image_opts image = {
        .width = 16,
        .height = 16,
        .hotspot_x = 8,
        .hotspot_y = 8,
        .count = 1,
        .variants = {pixels},
        .byte_counts = {sizeof pixels},
    };
    st->tool = optics_window_cursor_create(&image);
    OT_EXPECT(st->tool != 0);
    OT_EXPECT(optics_window_set_cursor_image(OPTICS_WINDOW_CURSOR_CROSSHAIR, &image));
    optics_window_set_cursor(OPTICS_WINDOW_CURSOR_CROSSHAIR);
    atomic_store_explicit(&st->started, true, memory_order_release);
    return true;
}

static void on_record(optics_gfx_encoder *enc, float scale, void *user) {
    conformance_state *st = user;
    const int phase = atomic_load_explicit(&st->phase, memory_order_acquire);
    if (phase == 1)
        OT_EXPECT(optics_window_set_custom_cursor(st->tool));
    const optics_gfx_color fill = (phase == 0) ? optics_gfx_color_rgba(200, 40, 40, 255)
                                               : optics_gfx_color_rgba(40, 200, 40, 255);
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
        if (ev->pointer.x >= 0.0f && ev->pointer.y >= 0.0f) {
            atomic_store_explicit(&st->saw_pointer_move, true, memory_order_release);
        }
        break;
    case OPTICS_WINDOW_EVENT_SCROLL:
        ++st->scroll_events;
        st->saw_one_notch =
            !ev->scroll.continuous && ev->scroll.dy == -1.0f && ev->scroll.dx == 0.0f;
        break;
    case OPTICS_WINDOW_EVENT_POINTER_BUTTON:
        if (ev->button.button == OPTICS_WINDOW_BUTTON_LEFT) {
            if (ev->button.pressed) {
                atomic_store_explicit(&st->saw_button_down, true, memory_order_release);
            } else {
                atomic_store_explicit(&st->saw_button_up, true, memory_order_release);
                if (!st->expect_key_input) {
                    atomic_store_explicit(&st->phase, 1, memory_order_release);
                    optics_window_request_animation_frame();
                }
            }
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
    if (!wait_for_center_color(st, 200u, 40u, 40u, WAIT_TIMEOUT_MS)) {
        fprintf(stderr, "conformance: timed out waiting for initial red frame capture\n");
        atomic_store_explicit(&st->driver_failed, true, memory_order_release);
        (void)optics_window_post_to_main_thread(main_close_window, nullptr);
        return;
    }
    atomic_store_explicit(&st->saw_red, true, memory_order_release);

    /* 2. Drive Phase 1 via native OS input injection. */
#ifdef _WIN32
    HWND hwnd = nullptr;
    const int64_t find_deadline = optics_window_now_ns() + 2000ll * 1000000ll;
    while (!hwnd && optics_window_now_ns() < find_deadline &&
           !atomic_load_explicit(&st->loop_done, memory_order_acquire)) {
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
    const UINT dpi = GetDpiForWindow(hwnd);
    const int px = (dpi > 0u) ? (int)((80u * dpi) / 96u) : 80;
    const int py = (dpi > 0u) ? (int)((60u * dpi) / 96u) : 60;
    const LPARAM pos = MAKELPARAM(px, py);
    (void)PostMessageW(hwnd, WM_MOUSEMOVE, 0, pos);
    (void)PostMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, pos);
    (void)PostMessageW(hwnd, WM_LBUTTONUP, 0, pos);
    (void)PostMessageW(hwnd, WM_KEYDOWN, 'A', 1);
    (void)PostMessageW(hwnd, WM_KEYUP, 'A', (LPARAM)(1u | (1u << 30) | (1u << 31)));
#else
#if defined(__linux__)
    if (st->expect_pointer_input) {
        /* Capture can finish before the compositor maps the surface. Wait
         * for motion in this window before scrolling and clicking. */
        const int64_t deadline = optics_window_now_ns() + 3000000000ll;
        do {
            if (!test_pointer_move())
                break;
            sleep_ms(10u);
        } while (!atomic_load_explicit(&st->saw_pointer_move, memory_order_acquire) &&
                 optics_window_now_ns() < deadline);
        if (!atomic_load_explicit(&st->saw_pointer_move, memory_order_acquire) ||
            !test_pointer_scroll_and_click()) {
            fprintf(stderr, "conformance: virtual pointer delivery failed\n");
            atomic_store_explicit(&st->driver_failed, true, memory_order_release);
            (void)optics_window_post_to_main_thread(main_close_window, nullptr);
            return;
        }
    } else
#endif
        (void)optics_window_post_to_main_thread(main_advance_phase, st);
#endif

    /* 3. Wait for the updated green frame to land in OPTICS_WINDOW_CAPTURE. */
    if (!wait_for_center_color(st, 40u, 200u, 40u, WAIT_TIMEOUT_MS)) {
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

int main(int argc, char **argv) {
    OT_REQUIRE_CONFORMS();

    conformance_state st = {.client_frame = argc == 2 && !strcmp(argv[1], "--client-frame")};
    OT_EXPECT(optics_window_get_state().decoration == OPTICS_WINDOW_DECORATION_NONE);
#ifdef _WIN32
    st.expect_pointer_input = true;
    st.expect_key_input = true;
#elif defined(__linux__)
    const char *inject = getenv("OPTICS_TEST_VIRTUAL_POINTER");
    if (inject && strcmp(inject, "1") == 0) {
        OT_REQUIRE(test_pointer_open());
        st.expect_pointer_input = true;
    }
#endif

    make_capture_path(st.capture_path, sizeof st.capture_path, "");
    make_capture_path(st.capture_tmp, sizeof st.capture_tmp, ".tmp");
    (void)remove(st.capture_path);
    (void)remove(st.capture_tmp);

    optics_test_setenv("OPTICS_WINDOW_CAPTURE", st.capture_path);
    optics_test_setenv("OPTICS_WINDOW_CAPTURE_INTERVAL_MS", "1");

#if defined(__linux__)
    char trace_path[1024];
    make_capture_path(trace_path, sizeof trace_path, ".pace");
    (void)remove(trace_path);
    optics_test_setenv("OPTICS_TRACE_PACE", "1");
    optics_test_setenv("OPTICS_TRACE_PACE_FILE", trace_path);
#endif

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
        .client_side_decorations = st.client_frame,
        .width = WIN_W,
        .height = WIN_H,
        .start = on_start,
        .record = on_record,
        .on_event = on_event,
        .user = &st,
    };
    const int rc = optics_window_run(&opts);
    OT_EXPECT(optics_window_get_state().decoration == OPTICS_WINDOW_DECORATION_NONE);
    OT_EXPECT(!optics_window_set_custom_cursor(st.tool));
    optics_window_cursor_release(st.tool);
    atomic_store_explicit(&st.loop_done, true, memory_order_release);

#ifdef _WIN32
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
#else
    (void)pthread_join(thread, nullptr);
#endif

    (void)remove(st.capture_path);
    (void)remove(st.capture_tmp);

#if defined(__linux__)
    test_pointer_close();
    if (st.expect_pointer_input) {
        OT_EXPECT(st.scroll_events == 1);
        OT_EXPECT(st.saw_one_notch);
    }
    OT_EXPECT(trace_has_paint_and_present(trace_path));
    (void)remove(trace_path);
#endif

    OT_EXPECT(rc == 0);
    OT_EXPECT(atomic_load_explicit(&st.started, memory_order_acquire));
    OT_EXPECT(!atomic_load_explicit(&st.driver_failed, memory_order_acquire));
    OT_EXPECT(atomic_load_explicit(&st.saw_red, memory_order_acquire));
    OT_EXPECT(atomic_load_explicit(&st.saw_green, memory_order_acquire));
    if (st.expect_pointer_input) {
        OT_EXPECT(atomic_load_explicit(&st.saw_pointer_move, memory_order_acquire));
        OT_EXPECT(atomic_load_explicit(&st.saw_button_down, memory_order_acquire));
        OT_EXPECT(atomic_load_explicit(&st.saw_button_up, memory_order_acquire));
    }
    if (st.expect_key_input) {
        OT_EXPECT(atomic_load_explicit(&st.saw_key_a_down, memory_order_acquire));
        OT_EXPECT(atomic_load_explicit(&st.saw_key_a_up, memory_order_acquire));
    }
    return OT_REPORT();
}
