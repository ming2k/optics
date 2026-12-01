/* test_clock.c — optics_window_now_ns, the window library's one monotonic clock.
 *
 * Covers: callable without an active app, never goes backwards across many
 * reads, advances across a real sleep, and the advance is on the nanosecond
 * scale (not ms or µs mis-scaled).
 */

#include "optics_test.h"

#include <optics/window/loop.h>

#include <time.h>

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

    /* 2 ms of real sleep must read as at least 2 ms and well under a second. */
    const int64_t before = optics_window_now_ns();
    const struct timespec nap = {.tv_sec = 0, .tv_nsec = 2000000};
    (void)nanosleep(&nap, nullptr);
    const int64_t elapsed = optics_window_now_ns() - before;
    OT_EXPECT(elapsed >= 2000000);
    OT_EXPECT(elapsed < 1000000000);

    return OT_REPORT();
}
