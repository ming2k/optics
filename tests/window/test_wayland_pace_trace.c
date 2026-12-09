#include "optics_test.h"
#include "wayland_pace_trace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(void) {
    static wp_pace_trace trace;
    wp_pace_trace_add(&trace, (wp_pace_trace_sample){.event = WP_PACE_TRACE_TIMEOUT});
    for (int i = 0; i < WP_PACE_TRACE_CAPACITY; ++i)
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
        while (fgets(line, sizeof(line), file)) {
            if (strcmp(line, "# main overwritten=1 callback_timeouts=1\n") == 0)
                found_summary = true;
            if (strstr(line, " callback compositor_ms="))
                callbacks++;
            OT_EXPECT(!strstr(line, " timeout poll_ms="));
        }
        OT_EXPECT(found_summary);
        OT_EXPECT(callbacks == WP_PACE_TRACE_CAPACITY);
        fclose(file);
    }
    unlink(path);
    rmdir(directory);
    return OT_REPORT();
}
