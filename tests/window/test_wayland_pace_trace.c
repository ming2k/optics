#include "optics_test.h"
#include "wayland/pace_trace.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

static void live_trace_survives_exit(void) {
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, pair) < 0) {
        OT_EXPECT(false);
        return;
    }
    char inherited[24];
    snprintf(inherited, sizeof inherited, "%d", pair[1]);
    pid_t child = fork();
    OT_EXPECT(child >= 0);
    if (child == 0) {
        close(pair[0]);
        const int fd = wp_pace_trace_connect(inherited, 1);
        if (fd < 0)
            _exit(2);
        static wp_pace_trace trace;
        trace.stream_fd_plus_one = fd + 1;
        trace.stream_name = "main";
        wp_pace_trace_add(&trace,
                          (wp_pace_trace_sample){.event = WP_PACE_TRACE_DECISION,
                                                 .now_ns = 123,
                                                 .pulse_token = 7,
                                                 .decision = {.action = OPTICS_WINDOW_PACE_SKIP,
                                                              .pending = true,
                                                              .host_animation = true,
                                                              .build_ns = 100}});
        wp_pace_trace_add(&trace, (wp_pace_trace_sample){.event = WP_PACE_TRACE_PRESENT,
                                                         .pulse_token = 8,
                                                         .present = {.record_ns = 17,
                                                                     .times = {.surface_lock_ns = 3,
                                                                               .queue_lock_ns = 5,
                                                                               .wsi_ns = 7,
                                                                               .thread_cpu_ns = 8},
                                                                     .host_record_ns = 1234}});
        _exit(17); /* No shutdown dump. */
    }
    if (child > 0) {
        int status;
        OT_EXPECT(waitpid(child, &status, 0) == child);
        OT_EXPECT(WIFEXITED(status) && WEXITSTATUS(status) == 17);
        char record[512] = {};
        OT_EXPECT(recv(pair[0], record, sizeof record - 1, 0) > 0);
        OT_EXPECT(strcmp(record, "# optics Wayland pacing v1 presentation_clock_id=1\n") == 0);
        memset(record, 0, sizeof record);
        OT_EXPECT(recv(pair[0], record, sizeof record - 1, 0) > 0);
        OT_EXPECT(strstr(record, "pulse=7 decision action=skip request=0 pending=1") != nullptr);
        OT_EXPECT(strstr(record, "host_animation=1") != nullptr);
        OT_EXPECT(strstr(record, "build_ns=100 ordinal=1") != nullptr);
        memset(record, 0, sizeof record);
        OT_EXPECT(recv(pair[0], record, sizeof record - 1, 0) > 0);
        OT_EXPECT(strstr(record, "pulse=8 present acquire_ns=0 record_ns=17 ") != nullptr);
        OT_EXPECT(strstr(record, "surface_lock_ns=3 queue_lock_ns=5 wsi_ns=7 thread_cpu_ns=8") !=
                  nullptr);
        OT_EXPECT(strstr(record, "host_record_ns=1234 result=0 ordinal=2") != nullptr);
    }
    // A stopped or closed reader cannot block the producer or affect the ring.
    const int fd = wp_pace_trace_connect(inherited, 1);
    OT_EXPECT(fd >= 0);
    if (fd >= 0) {
        int small_buffer = 4096;
        OT_EXPECT(setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &small_buffer, sizeof small_buffer) == 0);
        static wp_pace_trace trace;
        trace.stream_fd_plus_one = fd + 1;
        trace.stream_name = "presenter";
        for (int i = 0; i < 1024; i++)
            wp_pace_trace_add(&trace, (wp_pace_trace_sample){.event = WP_PACE_TRACE_ACQUIRE});
        OT_EXPECT(trace.count == 1024);
        OT_EXPECT(trace.stream_dropped > 0);
        OT_EXPECT(trace.stream_dropped < trace.count);
        close(pair[0]);
        const uint64_t dropped = trace.stream_dropped;
        wp_pace_trace_add(&trace, (wp_pace_trace_sample){.event = WP_PACE_TRACE_TIMEOUT});
        OT_EXPECT(trace.stream_dropped == dropped + 1);
        OT_EXPECT(trace.callback_timeouts == 1);
        close(fd);
    } else {
        close(pair[0]);
    }
    close(pair[1]);
    OT_EXPECT(wp_pace_trace_connect("2x", 1) < 0);
    OT_EXPECT(wp_pace_trace_connect(" 3", 1) < 0);
    OT_EXPECT(wp_pace_trace_connect("+3", 1) < 0);
    OT_EXPECT(wp_pace_trace_connect("-1", 1) < 0);
    OT_EXPECT(wp_pace_trace_connect(nullptr, 1) < 0);
    /* A rejected non-socket descriptor must not have its FD_CLOEXEC modified. */
    int file = open("/dev/null", O_RDONLY);
    OT_EXPECT(file >= 0);
    if (file >= 0) {
        snprintf(inherited, sizeof inherited, "%d", file);
        OT_EXPECT(wp_pace_trace_connect(inherited, 1) < 0);
        const int flags = fcntl(file, F_GETFD);
        OT_EXPECT(flags >= 0 && !(flags & FD_CLOEXEC));
        close(file);
    }
    /* An inherited socketpair without CLOEXEC must be sealed on adoption,
     * alongside the duplicated descriptor returned to the backend. */
    int raw_pair[2];
    if (socketpair(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK, 0, raw_pair) == 0) {
        snprintf(inherited, sizeof inherited, "%d", raw_pair[1]);
        const int dup_fd = wp_pace_trace_connect(inherited, 1);
        OT_EXPECT(dup_fd >= 0);
        if (dup_fd >= 0) {
            const int dup_flags = fcntl(dup_fd, F_GETFD);
            const int orig_flags = fcntl(raw_pair[1], F_GETFD);
            OT_EXPECT(dup_flags >= 0 && (dup_flags & FD_CLOEXEC) != 0);
            OT_EXPECT(orig_flags >= 0 && (orig_flags & FD_CLOEXEC) != 0);
            /* Unformattable events must count toward stream_dropped so
             * live_samples - live_dropped stays exact; null stream_name must
             * fall back safely rather than invoking UB. */
            static wp_pace_trace edge_trace;
            edge_trace.stream_fd_plus_one = dup_fd + 1;
            wp_pace_trace_add(&edge_trace, (wp_pace_trace_sample){.event = WP_PACE_TRACE_ACQUIRE});
            wp_pace_trace_add(&edge_trace,
                              (wp_pace_trace_sample){.event = (wp_pace_trace_event)999});
            OT_EXPECT(edge_trace.count == 2);
            OT_EXPECT(edge_trace.stream_dropped == 1);
            char msg[256] = {};
            OT_EXPECT(recv(raw_pair[0], msg, sizeof msg - 1, 0) > 0); /* header */
            memset(msg, 0, sizeof msg);
            OT_EXPECT(recv(raw_pair[0], msg, sizeof msg - 1, 0) > 0);
            OT_EXPECT(strstr(msg, "unknown time_ns=0 pulse=0 acquire begin=1 ordinal=1") !=
                      nullptr);
            close(dup_fd);
        }
        close(raw_pair[0]);
        close(raw_pair[1]);
    } else {
        OT_EXPECT(false);
    }
}

int main(void) {
    live_trace_survives_exit();
    static wp_pace_trace trace;
    wp_pace_trace_add(&trace, (wp_pace_trace_sample){.event = WP_PACE_TRACE_TIMEOUT});
    for (uint32_t i = 0; i < WP_PACE_TRACE_CAPACITY; ++i)
        wp_pace_trace_add(&trace, (wp_pace_trace_sample){.event = WP_PACE_TRACE_CALLBACK});

    char directory[] = "/tmp/optics-test-pace-XXXXXX";
    if (!mkdtemp(directory))
        return 1;
    char path[128];
    snprintf(path, sizeof(path), "%s/trace", directory);
    wp_pace_trace_dump(path, &trace, nullptr, 1);
    FILE *file = fopen(path, "r");
    OT_EXPECT(file != nullptr);
    if (file) {
        char line[256];
        bool found_summary = false;
        unsigned callbacks = 0;
        unsigned timeouts = 0;
        while (fgets(line, sizeof(line), file)) {
            if (strcmp(line, "# main overwritten=1 callback_timeouts=1\n") == 0)
                found_summary = true;
            if (strstr(line, " callback compositor_ms="))
                callbacks++;
            if (strstr(line, " timeout poll_ms="))
                timeouts++;
        }
        OT_EXPECT(found_summary);
        OT_EXPECT(callbacks == WP_PACE_TRACE_CAPACITY);
        OT_EXPECT(timeouts == 0);
        fclose(file);
    }
    unlink(path);
    rmdir(directory);
    return OT_REPORT();
}
