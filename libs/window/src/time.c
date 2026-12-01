/* time.c — the window library's one monotonic clock.
 *
 * Every pacing deadline, wake timer and host frame measurement reads this
 * clock, so the backends and the application shell agree on what "now" is.
 * Windows uses QueryPerformanceCounter; every POSIX platform the library
 * targets (Linux, macOS 10.12+) provides CLOCK_MONOTONIC. */

#include <optics/window/loop.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <time.h>
#endif

int64_t optics_window_now_ns(void) {
#if defined(_WIN32)
    /* QPC frequency is fixed at boot; reading it each call keeps the clock
     * free of shared mutable state. Split the conversion so the multiply
     * cannot overflow for any realistic uptime. */
    LARGE_INTEGER f;
    LARGE_INTEGER c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    const int64_t freq = f.QuadPart;
    return (c.QuadPart / freq) * 1000000000LL + (c.QuadPart % freq) * 1000000000LL / freq;
#else
    struct timespec t;
    (void)clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000000LL + (int64_t)t.tv_nsec;
#endif
}
