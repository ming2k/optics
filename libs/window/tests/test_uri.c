/* test_uri.c — optics_window_file_uri_to_path decoding contract.
 *
 * Headless: pure string transformation, no platform or portal deps.
 */

#include "optics_test.h"
#include "picker.h"
#include <optics/window/file_dialog.h>
#include <stdio.h>
#include <string.h>

static int uri_to_path(const char *uri, char *out_path, size_t out_cap) {
    return optics_window_file_uri_to_path(&(optics_window_file_uri_to_path_opts){
        .uri = uri,
        .out_path = out_path,
        .out_cap = out_cap,
    });
}

static int check_decodes(const char *uri, const char *want) {
    char buf[512];
    int rc = uri_to_path(uri, buf, sizeof buf);
    if (rc != 0) {
        fprintf(stderr, "uri %s: unexpected rc %d\n", uri, rc);
        return 0;
    }
    if (strcmp(buf, want) != 0) {
        fprintf(stderr, "uri %s: got \"%s\", want \"%s\"\n", uri, buf, want);
        return 0;
    }
    return 1;
}

static void test_selection_buffers(void) {
    const char expected[] = "file:///a\0file:///b\0";
    char buf[sizeof expected];
    for (size_t cap = 1; cap <= sizeof buf; ++cap) {
        memset(buf, 'x', sizeof buf);
        size_t used = 0;
        optics_window_file_dialog_opts opts = {
            .out_path = buf, .out_cap = cap, .out_bytes_used = &used};
        picker_selection selection = {.opts = &opts, .multiple = true};
        picker_append(&selection, "file:///a");
        picker_append(&selection, "file:///b");
        int result = picker_finish(&selection);
        OT_EXPECT(used == sizeof expected - 1);
        if (cap == sizeof buf) {
            OT_EXPECT(result == 2);
            OT_EXPECT(memcmp(buf, expected, sizeof buf) == 0);
        } else {
            OT_EXPECT(result == OPTICS_WINDOW_PICK_TRUNCATED);
            OT_EXPECT(buf[0] == '\0' && buf[cap] == 'x');
        }
    }
    optics_window_file_dialog_opts opts = {.out_path = buf, .out_cap = sizeof "file:///a"};
    picker_selection single = {.opts = &opts};
    picker_append(&single, "file:///a");
    OT_EXPECT(picker_finish(&single) == 0);
    OT_EXPECT(strcmp(buf, "file:///a") == 0);
    picker_append(&single, "file:///b");
    OT_EXPECT(picker_finish(&single) == OPTICS_WINDOW_PICK_UNAVAILABLE);
}

int main(void) {
    test_selection_buffers();
    char buf[512];

    /* Plain paths pass through. */
    OT_EXPECT(check_decodes("file:///home/user/foo.txt", "/home/user/foo.txt"));
    OT_EXPECT(check_decodes("file:///", "/"));
    OT_EXPECT(check_decodes("file:///tmp", "/tmp"));

    /* Percent escapes decode. */
    OT_EXPECT(check_decodes("file:///home/my%20docs/a.png", "/home/my docs/a.png"));
    OT_EXPECT(check_decodes("file:///a%2Fb", "/a/b")); /* %2F is a real slash after decode */
    OT_EXPECT(check_decodes("file:///caf%C3%A9.png", "/café.png"));
    OT_EXPECT(check_decodes("file:///100%25.png", "/100%.png"));

    /* '+' is NOT a space in file URIs (that is the query-string convention);
     * it must pass through literally. */
    OT_EXPECT(check_decodes("file:///a+b.txt", "/a+b.txt"));

    /* Non-empty authority is refused (a remote resource, not a local path). */
    OT_EXPECT(uri_to_path("file://server/share/x", buf, sizeof buf) == -2);

    /* Malformed escapes are refused, not repaired. */
    OT_EXPECT(uri_to_path("file:///a%2", buf, sizeof buf) == -3);
    OT_EXPECT(uri_to_path("file:///a%zz", buf, sizeof buf) == -3);
    OT_EXPECT(uri_to_path("file:///a%", buf, sizeof buf) == -3);

    OT_EXPECT(uri_to_path("file:///a%00b", buf, sizeof buf) == -3);

    /* Wrong scheme / missing path are refused. */
    OT_EXPECT(uri_to_path("http://example.com/x", buf, sizeof buf) == -1);
    OT_EXPECT(uri_to_path("file://host", buf, sizeof buf) == -1);

    /* Null / zero-cap arguments. */
    OT_EXPECT(optics_window_file_uri_to_path(nullptr) == -1);
    OT_EXPECT(uri_to_path(nullptr, buf, sizeof buf) == -1);
    OT_EXPECT(uri_to_path("file:///x", nullptr, 8) == -1);
    OT_EXPECT(uri_to_path("file:///x", buf, 0) == -1);

    /* Too-small output reports -4 and leaves a NUL-terminated prefix
     * (shorter than the decoded path, never unterminated). */
    OT_EXPECT(uri_to_path("file:///abcdefgh", buf, 5) == -4);
    OT_EXPECT(strlen(buf) == 4); /* cap-1 usable bytes */
    OT_EXPECT(buf[4] == '\0');

    /* Raw UTF-8 bytes (not percent-encoded) pass through verbatim. */
    OT_EXPECT(check_decodes("file:///café.png", "/café.png"));

    return OT_REPORT();
}
