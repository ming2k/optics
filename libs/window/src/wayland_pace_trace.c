#include "wayland_pace_trace.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

enum : uint32_t { WP_PACE_LINE_SIZE = 512 };

static int format_event(char *line, size_t capacity, const wp_pace_trace_sample *s) {
    switch (s->event) {
    case WP_PACE_TRACE_REQUEST:
        return snprintf(line, capacity, "request feedback=%" PRIu32, s->feedback_id);
    case WP_PACE_TRACE_CALLBACK:
        return snprintf(line, capacity, "callback compositor_ms=%" PRIu32, s->callback_ms);
    case WP_PACE_TRACE_TIMEOUT:
        return snprintf(line, capacity, "timeout poll_ms=%d", s->timeout_ms);
    case WP_PACE_TRACE_PAINT:
        return snprintf(
            line, capacity,
            "paint build_ns=%" PRId64 " refresh_ns=%" PRId64 " coalesced=%" PRIu32 " callback=%d",
            s->paint.build_ns, s->paint.refresh_ns, s->paint.coalesced, s->paint.callback);
    case WP_PACE_TRACE_ACQUIRE:
        return snprintf(line, capacity, "acquire begin=1");
    case WP_PACE_TRACE_PRESENT:
        return snprintf(line, capacity,
                        "present acquire_ns=%" PRId64 " record_ns=%" PRId64 " submit_ns=%" PRId64
                        " present_ns=%" PRId64 " surface_lock_ns=%" PRId64 " queue_lock_ns=%" PRId64
                        " wsi_ns=%" PRId64 " thread_cpu_ns=%" PRId64 " host_record_ns=%" PRId64
                        " result=%" PRIu32,
                        s->present.acquire_ns, s->present.record_ns, s->present.submit_ns,
                        s->present.present_ns, s->present.times.surface_lock_ns,
                        s->present.times.queue_lock_ns, s->present.times.wsi_ns,
                        s->present.times.thread_cpu_ns, s->present.host_record_ns,
                        s->present.result);
    case WP_PACE_TRACE_PRESENTED:
        return snprintf(line, capacity,
                        "presented feedback=%" PRIu32 " seconds=%" PRIu64 " nanoseconds=%" PRIu32
                        " refresh_ns=%" PRIu32 " sequence=%" PRIu64 " flags=%" PRIu32,
                        s->presented.id, s->presented.seconds, s->presented.nanoseconds,
                        s->presented.refresh_ns, s->presented.sequence, s->presented.flags);
    case WP_PACE_TRACE_DISCARDED:
        return snprintf(line, capacity, "discarded feedback=%" PRIu32, s->feedback_id);
    case WP_PACE_TRACE_DECISION:
        return snprintf(
            line, capacity,
            "decision action=%s request=%d pending=%d fired=%d "
            "damaged=%d forced=%d host_animation=%d ui_animation=%d host_skip=%d "
            "host_static=%d has_content=%d input=%d caret=%d bufferless=%d build_ns=%" PRId64,
            s->decision.action == OPTICS_WINDOW_PACE_PAINT  ? "paint"
            : s->decision.action == OPTICS_WINDOW_PACE_SKIP ? "skip"
                                                            : "quiesce",
            s->decision.request, s->decision.pending, s->decision.fired, s->decision.damaged,
            s->decision.forced, s->decision.host_animation, s->decision.ui_animation,
            s->decision.host_skip, s->decision.host_static, s->decision.has_content,
            s->decision.input, s->decision.caret, s->decision.pulse_without_buffer,
            s->decision.build_ns);
    }
    return -1;
}

int wp_pace_trace_connect(const char *inherited_fd, int64_t clock_id) {
    if (!inherited_fd || inherited_fd[0] < '0' || inherited_fd[0] > '9')
        return -1;
    char *end;
    errno = 0;
    const long value = strtol(inherited_fd, &end, 10);
    if (errno || *end || value < 0 || value >= INT_MAX)
        return -1;
    const int fd = fcntl((int)value, F_DUPFD_CLOEXEC, 3);
    if (fd < 0)
        return -1;
    int type = 0;
    socklen_t len = sizeof type;
    struct sockaddr_storage peer = {};
    socklen_t peer_len = sizeof peer;
    char header[96];
    const int size =
        snprintf(header, sizeof header,
                 "# optics Wayland pacing v1 presentation_clock_id=%" PRId64 "\n", clock_id);
    if (size <= 0 || (size_t)size >= sizeof header ||
        getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &len) < 0 || type != SOCK_DGRAM ||
        getpeername(fd, (struct sockaddr *)&peer, &peer_len) < 0 || peer.ss_family != AF_UNIX ||
        send(fd, header, (size_t)size, MSG_DONTWAIT | MSG_NOSIGNAL) != size) {
        close(fd);
        return -1;
    }
    /* Seal the validated inherited descriptor against execve() so child
     * processes spawned by this app cannot hold the collector socket open or
     * interleave their own datagrams into this session's trace. */
    const int orig_flags = fcntl((int)value, F_GETFD);
    if (orig_flags >= 0 && !(orig_flags & FD_CLOEXEC))
        (void)fcntl((int)value, F_SETFD, orig_flags | FD_CLOEXEC);
    return fd;
}

void wp_pace_trace_send(wp_pace_trace *trace, const wp_pace_trace_sample *sample) {
    char event[WP_PACE_LINE_SIZE], line[WP_PACE_LINE_SIZE];
    const int written = format_event(event, sizeof event, sample);
    if (written < 0 || (size_t)written >= sizeof event) {
        trace->stream_dropped++;
        return;
    }
    const char *name = trace->stream_name ? trace->stream_name : "unknown";
    const int len = snprintf(line, sizeof line,
                             "%s time_ns=%" PRId64 " pulse=%" PRIu64 " %s ordinal=%" PRIu64 "\n",
                             name, sample->now_ns, sample->pulse_token, event, trace->count);
    if (len < 0 || (size_t)len >= sizeof line ||
        send(trace->stream_fd_plus_one - 1, line, (size_t)len, MSG_DONTWAIT | MSG_NOSIGNAL) != len)
        trace->stream_dropped++;
}

static void dump_stream(FILE *file, const char *name, const wp_pace_trace *trace) {
    if (!trace)
        return;
    const uint64_t first =
        trace->count > WP_PACE_TRACE_CAPACITY ? trace->count - WP_PACE_TRACE_CAPACITY : 0;
    fprintf(file, "# %s overwritten=%" PRIu64 " callback_timeouts=%" PRIu64 "\n", name, first,
            trace->callback_timeouts);
    if (trace->stream_fd_plus_one)
        fprintf(file, "# %s live_samples=%" PRIu64 " live_dropped=%" PRIu64 "\n", name,
                trace->count, trace->stream_dropped);
    for (uint64_t i = first; i < trace->count; ++i) {
        const wp_pace_trace_sample *s = &trace->samples[i % WP_PACE_TRACE_CAPACITY];
        char event[WP_PACE_LINE_SIZE];
        const int written = format_event(event, sizeof event, s);
        if (written >= 0 && (size_t)written < sizeof event)
            fprintf(file, "%s time_ns=%" PRId64 " pulse=%" PRIu64 " %s\n", name, s->now_ns,
                    s->pulse_token, event);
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
