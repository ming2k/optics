/* frame_capture.c — see frame_capture.h. */

#include "frame/frame_capture.h"

#include <optics/window/loop.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

/* Longest capture path accepted. Paths are copied out of the environment once,
 * because the pointer getenv returns is invalidated by a later setenv/putenv
 * and the presenter thread reads it on every presented frame. */
#define CAPTURE_PATH_MAX 4096u

/* Capture cadence, in milliseconds: default, floor, and ceiling. The floor
 * keeps a zero or one from asking for a full GPU readback on every presented
 * frame; the ceiling keeps the nanosecond conversion away from overflow. */
#define CAPTURE_INTERVAL_DEFAULT_MS 250ull
#define CAPTURE_INTERVAL_MIN_MS 1ull
#define CAPTURE_INTERVAL_MAX_MS 600000ull

typedef struct capture_state {
    bool resolved;
    bool enabled;
    bool warned;
    char path[CAPTURE_PATH_MAX];
    char tmp_path[CAPTURE_PATH_MAX + 4u]; /* path + ".tmp" */
    uint64_t interval_ns;
    int64_t last_ns; /* optics_window_now_ns of the last armed capture */
    bool has_last;
} capture_state;

static capture_state g_capture;

/* Diagnostics go to stderr (stdout belongs to the program under test) and only
 * once per run: a capture that fails every frame must not flood the terminal
 * the app is being debugged in. */
static void capture_warn(const char *what) {
    if (g_capture.warned)
        return;
    g_capture.warned = true;
    fprintf(stderr, "optics_window: frame capture: %s (further capture warnings suppressed)\n",
            what);
}

static uint64_t capture_interval_ns(void) {
    uint64_t ms = CAPTURE_INTERVAL_DEFAULT_MS;
    const char *text = getenv("OPTICS_WINDOW_CAPTURE_INTERVAL_MS");
    if (text && text[0]) {
        char *end = nullptr;
        const unsigned long long value = strtoull(text, &end, 10);
        if (end && *end == '\0') {
            ms = value < CAPTURE_INTERVAL_MIN_MS   ? CAPTURE_INTERVAL_MIN_MS
                 : value > CAPTURE_INTERVAL_MAX_MS ? CAPTURE_INTERVAL_MAX_MS
                                                   : value;
        }
    }
    return ms * 1000000ull;
}

static void capture_resolve(void) {
    if (g_capture.resolved)
        return;
    g_capture.resolved = true;
    const char *path = getenv("OPTICS_WINDOW_CAPTURE");
    if (!path || !path[0])
        return;
    const size_t len = strlen(path);
    if (len + 5u > sizeof g_capture.tmp_path) {
        capture_warn("OPTICS_WINDOW_CAPTURE path is too long; capture stays off");
        return;
    }
    memcpy(g_capture.path, path, len + 1u);
    memcpy(g_capture.tmp_path, path, len);
    memcpy(g_capture.tmp_path + len, ".tmp", 5u);
    g_capture.interval_ns = capture_interval_ns();
    g_capture.enabled = true;
}

void optics_window__capture_arm(optics_gfx_surface *surface, optics_gfx_frame *frame,
                                optics_window__capture_job *out) {
    if (!out)
        return;
    *out = (optics_window__capture_job){};
    capture_resolve();
    if (!g_capture.enabled || !surface || !frame)
        return;
    /* Reading the clock and comparing is the whole cost of a disabled or
     * throttled frame: no allocation, no device work, no file. */
    const int64_t now = optics_window_now_ns();
    if (g_capture.has_last && now - g_capture.last_ns < (int64_t)g_capture.interval_ns)
        return;
    optics_gfx_surface_info info = {};
    optics_gfx_surface_get_info(surface, &info);
    if (info.width == 0 || info.height == 0)
        return;
    /* Request the exact extent that optics_window__capture_write later reports,
     * so a resize between arming and collecting can never make the PPM header
     * describe fewer pixels than the buffer holds. */
    const optics_gfx_readback_region region = {
        .width = info.width,
        .height = info.height,
    };
    if (optics_gfx_frame_request_readback_region(frame, &region) != OPTICS_GFX_OK) {
        capture_warn("readback request failed");
        return;
    }
    g_capture.last_ns = now;
    g_capture.has_last = true;
    out->width = info.width;
    out->height = info.height;
}

/* RGBA8 in place to RGB8: the destination index never overtakes the source
 * index, so a forward pass may overwrite as it reads. */
static void capture_pack_rgb(uint8_t *rgba, size_t pixels) {
    for (size_t i = 0; i < pixels; ++i) {
        rgba[i * 3u + 0u] = rgba[i * 4u + 0u];
        rgba[i * 3u + 1u] = rgba[i * 4u + 1u];
        rgba[i * 3u + 2u] = rgba[i * 4u + 2u];
    }
}

static bool capture_replace_file(const char *src, const char *dst) {
#ifdef _WIN32
    /* POSIX rename() atomically replaces an existing destination; Win32
     * rename() fails with EEXIST when `dst` already exists, and MoveFileExA
     * can transiently fail with ERROR_SHARING_VIOLATION if an external viewer
     * holds `dst` open without FILE_SHARE_DELETE. */
    for (int attempt = 0; attempt < 16; ++attempt) {
        if (MoveFileExA(src, dst, MOVEFILE_REPLACE_EXISTING) != 0)
            return true;
        const DWORD err = GetLastError();
        if (err != ERROR_SHARING_VIOLATION && err != ERROR_ACCESS_DENIED)
            return false;
        Sleep(1u);
    }
    return false;
#else
    return rename(src, dst) == 0;
#endif
}

static bool capture_write_ppm(const uint8_t *rgb, uint32_t width, uint32_t height, size_t pixels) {
    char header[64];
    const int header_len = snprintf(header, sizeof header, "P6\n%u %u\n255\n", width, height);
    if (header_len <= 0 || (size_t)header_len >= sizeof header) {
        capture_warn("PPM header does not fit");
        return false;
    }
    FILE *file = fopen(g_capture.tmp_path, "wb");
    if (!file) {
        capture_warn("cannot open the temporary file for writing");
        return false;
    }
    const bool wrote = fwrite(header, 1u, (size_t)header_len, file) == (size_t)header_len &&
                       fwrite(rgb, 3u, pixels, file) == pixels;
    const bool closed = fclose(file) == 0;
    if (!wrote || !closed) {
        capture_warn("write failed");
        (void)remove(g_capture.tmp_path);
        return false;
    }
    if (!capture_replace_file(g_capture.tmp_path, g_capture.path)) {
        capture_warn("cannot replace the capture file");
        (void)remove(g_capture.tmp_path);
        return false;
    }
    return true;
}

void optics_window__capture_write(optics_gfx_surface *surface,
                                  const optics_window__capture_job *job) {
    if (!job || job->width == 0 || job->height == 0)
        return;
    capture_resolve();
    if (!g_capture.enabled || !surface)
        return;
    const size_t width = job->width;
    const size_t height = job->height;
    if (width > SIZE_MAX / 4u / height) {
        capture_warn("capture extent overflows the pixel buffer");
        return;
    }
    const size_t pixels = width * height;
    uint8_t *rgba = malloc(pixels * 4u);
    if (!rgba) {
        capture_warn("out of memory");
        return;
    }
    /* A resize between arming and collecting retires the readback staging, and
     * a staging that no longer matches the armed region is refused here — the
     * capture is dropped rather than written from uninitialised bytes. */
    if (optics_gfx_surface_read_pixels(surface, rgba, pixels * 4u) != OPTICS_GFX_OK) {
        capture_warn("readback did not produce the armed region");
        free(rgba);
        return;
    }
    capture_pack_rgb(rgba, pixels);
    (void)capture_write_ppm(rgba, job->width, job->height, pixels);
    free(rgba);
}
