/* test_clock.c — optics_window_now_ns, the window library's one monotonic clock.
 *
 * Covers: callable without an active app, never goes backwards across many
 * reads, and advances in step with an independent clock on the nanosecond
 * scale (not ms or µs mis-scaled).
 */

#include "optics_test.h"

#include <optics/window/loop.h>

#include <time.h>

/* The reference: TIME_UTC via C11 timespec_get, a different source from
 * optics_window_now_ns on every platform (QPC on Windows, CLOCK_MONOTONIC
 * elsewhere). A wall-clock step during the 5 ms wait would break this; that is
 * vanishingly rare and fails loudly rather than silently. */
static int64_t ref_now_ns(void) {
    struct timespec t;
    (void)timespec_get(&t, TIME_UTC);
    return (int64_t)t.tv_sec * 1000000000LL + (int64_t)t.tv_nsec;
}

int main(void) {
    const int64_t first = optics_window_now_ns();
    OT_EXPECT(first > 0);

    int64_t prev = first;
    bool monotonic = true;
    for (int i = 0; i < 100000; ++i) {
        const int64_t now = optics_window_now_ns();
        monotonic = monotonic && now >= prev;
        prev = now;
    }
    OT_EXPECT(monotonic);

    /* The clock must agree with an independent one over a real interval, on
     * the nanosecond scale. The interval is measured by the reference clock
     * (C11 timespec_get), not by how long a sleep lasted: on Windows,
     * MinGW's nanosleep goes through Sleep(), which follows the timer tick
     * and can return before the requested time on a high-resolution clock. */
    const int64_t before = optics_window_now_ns();
    const int64_t ref_before = ref_now_ns();
    int64_t ref_elapsed = 0;
    while ((ref_elapsed = ref_now_ns() - ref_before) < 5000000) {
    }
    const int64_t elapsed = optics_window_now_ns() - before;
    /* 5 ms on the reference: at least 4 ms here (two clocks read a few
     * instructions apart) and well under a second. */
    OT_EXPECT(elapsed >= 4000000);
    OT_EXPECT(elapsed < 1000000000);

    return OT_REPORT();
}
