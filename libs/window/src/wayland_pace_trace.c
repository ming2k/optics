#include "wayland_pace_trace.h"

#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static void dump_stream(FILE *file, const char *name, const wp_pace_trace *trace) {
    if (!trace)
        return;
    const uint64_t first =
        trace->count > WP_PACE_TRACE_CAPACITY ? trace->count - WP_PACE_TRACE_CAPACITY : 0;
    fprintf(file, "# %s overwritten=%" PRIu64 " callback_timeouts=%" PRIu64 "\n", name, first,
            trace->callback_timeouts);
    for (uint64_t i = first; i < trace->count; ++i) {
        const wp_pace_trace_sample *s = &trace->samples[i % WP_PACE_TRACE_CAPACITY];
        fprintf(file, "%s time_ns=%" PRId64 " pulse=%" PRIu64 " ", name, s->now_ns, s->pulse_token);
        switch (s->event) {
        case WP_PACE_TRACE_REQUEST:
            fprintf(file, "request feedback=%" PRIu32 "\n", s->feedback_id);
            break;
        case WP_PACE_TRACE_CALLBACK:
            fprintf(file, "callback compositor_ms=%" PRIu32 "\n", s->callback_ms);
            break;
        case WP_PACE_TRACE_TIMEOUT:
            fprintf(file, "timeout poll_ms=%d\n", s->timeout_ms);
            break;
        case WP_PACE_TRACE_PAINT:
            fprintf(file,
                    "paint build_ns=%" PRId64 " refresh_ns=%" PRId64 " coalesced=%" PRIu32
                    " callback=%d\n",
                    s->paint.build_ns, s->paint.refresh_ns, s->paint.coalesced, s->paint.callback);
            break;
        case WP_PACE_TRACE_PRESENT:
            fprintf(file,
                    "present acquire_ns=%" PRId64 " record_ns=%" PRId64 " submit_ns=%" PRId64
                    " present_ns=%" PRId64 " result=%" PRIu32 "\n",
                    s->present.acquire_ns, s->present.record_ns, s->present.submit_ns,
                    s->present.present_ns, s->present.result);
            break;
        case WP_PACE_TRACE_PRESENTED:
            fprintf(file,
                    "presented feedback=%" PRIu32 " seconds=%" PRIu64 " nanoseconds=%" PRIu32
                    " refresh_ns=%" PRIu32 " sequence=%" PRIu64 " flags=%" PRIu32 "\n",
                    s->presented.id, s->presented.seconds, s->presented.nanoseconds,
                    s->presented.refresh_ns, s->presented.sequence, s->presented.flags);
            break;
        case WP_PACE_TRACE_DISCARDED:
            fprintf(file, "discarded feedback=%" PRIu32 "\n", s->feedback_id);
            break;
        }
    }
}

void wp_pace_trace_dump(const char *path, const wp_pace_trace *main_trace,
                        const wp_pace_trace *presenter, int64_t presentation_clock_id) {
    if (!main_trace && !presenter)
        return;
    char default_path[] = "/tmp/optics-pace-XXXXXX";
    const int fd = path && *path ? open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600)
                                 : mkostemp(default_path, O_CLOEXEC);
    if (fd < 0)
        return;
    FILE *file = fdopen(fd, "w");
    if (!file) {
        close(fd);
        return;
    }
    fprintf(file, "# optics Wayland pacing v1 presentation_clock_id=%" PRId64 "\n",
            presentation_clock_id);
    dump_stream(file, "main", main_trace);
    dump_stream(file, "presenter", presenter);
    fclose(file);
}
