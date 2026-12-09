#ifndef OPTICS_WINDOW_WAYLAND_PACE_TRACE_H
#define OPTICS_WINDOW_WAYLAND_PACE_TRACE_H

#include <stdbool.h>
#include <stdint.h>

typedef enum wp_pace_trace_event : uint32_t {
    WP_PACE_TRACE_REQUEST,
    WP_PACE_TRACE_CALLBACK,
    WP_PACE_TRACE_TIMEOUT,
    WP_PACE_TRACE_PAINT,
    WP_PACE_TRACE_PRESENT,
    WP_PACE_TRACE_PRESENTED,
    WP_PACE_TRACE_DISCARDED,
} wp_pace_trace_event;

typedef struct wp_pace_trace_sample {
    wp_pace_trace_event event;
    int64_t now_ns;
    uint64_t pulse_token;
    union {
        uint32_t feedback_id;
        uint32_t callback_ms;
        int timeout_ms;
        struct {
            int64_t build_ns;
            int64_t refresh_ns;
            uint32_t coalesced;
            bool callback;
        } paint;
        struct {
            int64_t acquire_ns;
            int64_t record_ns;
            int64_t submit_ns;
            int64_t present_ns;
            uint32_t result;
        } present;
        struct {
            uint32_t id;
            uint32_t flags;
            uint32_t refresh_ns;
            uint32_t nanoseconds;
            uint64_t seconds;
            uint64_t sequence;
        } presented;
    };
} wp_pace_trace_sample;

enum { WP_PACE_TRACE_CAPACITY = 16384 };

/* One writer per ring. The loop reads both rings only after joining the
 * presenter and disconnecting Wayland. */
typedef struct wp_pace_trace {
    uint64_t count;
    uint64_t callback_timeouts;
    wp_pace_trace_sample samples[WP_PACE_TRACE_CAPACITY];
} wp_pace_trace;

static inline void wp_pace_trace_add(wp_pace_trace *trace, wp_pace_trace_sample sample) {
    if (sample.event == WP_PACE_TRACE_TIMEOUT)
        trace->callback_timeouts++;
    trace->samples[trace->count % WP_PACE_TRACE_CAPACITY] = sample;
    trace->count++;
}

void wp_pace_trace_dump(const char *path, const wp_pace_trace *main_trace,
                        const wp_pace_trace *presenter, int64_t presentation_clock_id);

#endif
