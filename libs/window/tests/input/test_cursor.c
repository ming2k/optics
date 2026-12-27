/* Drive the native selector without a window. Count backend calls as well
 * as results so idle frames, replacement and teardown stay observable. */
#include "input/cursor_internal.h"
#include "optics_test.h"

struct cursor_resource {
    uint8_t pixel;
};

static unsigned live, calls;
static bool fail_create;
static cursor_selection last;

static cursor_resource *create(const optics_window_cursor_image_opts *opts, int32_t bytes) {
    OT_EXPECT(bytes == 4);
    if (fail_create)
        return nullptr;
    cursor_resource *image = malloc(sizeof *image);
    OT_REQUIRE(image);
    image->pixel = opts->variants[0][0];
    ++live;
    return image;
}

static void destroy(cursor_resource *image) {
    OT_EXPECT(live > 0);
    --live;
    free(image);
}

static void apply(cursor_selection selection) {
    last = selection;
    ++calls;
}

int main(void) {
    const cursor_backend backend = {create, destroy, apply};
    uint8_t pixel[4] = {1, 0, 0, 255};
    optics_window_cursor_image_opts opts = {
        .width = 1,
        .height = 1,
        .variants = {pixel},
        .byte_counts = {4},
        .count = 1,
    };
    optics_window_cursor_begin(backend);
    optics_window_cursor_follow(OPTICS_WINDOW_CURSOR_TEXT);
    optics_window_set_cursor(OPTICS_WINDOW_CURSOR_HIDDEN);
    optics_window_cursor_follow(OPTICS_WINDOW_CURSOR_ZOOM_IN);
    optics_window_set_cursor(OPTICS_WINDOW_CURSOR_HIDDEN);
    OT_EXPECT(calls == 2 && last.shape == OPTICS_WINDOW_CURSOR_HIDDEN && !last.image);
    OT_EXPECT(!optics_window_set_cursor_image(OPTICS_WINDOW_CURSOR_HIDDEN, &opts));
    OT_EXPECT(!optics_window_set_cursor_image((optics_window_cursor)UINT32_MAX, &opts));
    OT_EXPECT(optics_window_set_cursor_image(OPTICS_WINDOW_CURSOR_ZOOM_IN, &opts));
    OT_EXPECT(live == 1 && calls == 2);
    optics_window_set_cursor(OPTICS_WINDOW_CURSOR_DEFAULT);
    OT_REQUIRE(last.image);
    OT_EXPECT(calls == 3 && last.shape == OPTICS_WINDOW_CURSOR_ZOOM_IN && last.image->pixel == 1);
    pixel[0] = 2;
    fail_create = true;
    OT_EXPECT(!optics_window_set_cursor_image(OPTICS_WINDOW_CURSOR_ZOOM_IN, &opts));
    OT_EXPECT(!optics_window_cursor_create(&opts));
    OT_EXPECT(live == 1 && calls == 3 && last.image->pixel == 1);
    fail_create = false;
    OT_EXPECT(optics_window_set_cursor_image(OPTICS_WINDOW_CURSOR_ZOOM_IN, &opts));
    OT_EXPECT(live == 1 && calls == 4 && last.image->pixel == 2);

    pixel[0] = 3;
    optics_window_cursor_id a = optics_window_cursor_create(&opts);
    pixel[0] = 4;
    optics_window_cursor_id b = optics_window_cursor_create(&opts);
    OT_REQUIRE(a && b && a != b);
    OT_EXPECT(optics_window_set_custom_cursor(a));
    OT_EXPECT(optics_window_set_custom_cursor(a));
    OT_EXPECT(!optics_window_set_custom_cursor(0));
    OT_EXPECT(calls == 5 && last.image->pixel == 3);
    OT_EXPECT(optics_window_set_custom_cursor(b));
    optics_window_cursor_release(a);
    OT_EXPECT(!optics_window_set_custom_cursor(a));
    OT_EXPECT(live == 2 && calls == 6 && last.image->pixel == 4);
    optics_window_cursor_release(b);
    OT_EXPECT(calls == 7 && last.image->pixel == 2);
    OT_EXPECT(optics_window_set_cursor_image(OPTICS_WINDOW_CURSOR_ZOOM_IN, nullptr));
    OT_EXPECT(live == 0 && calls == 8 && !last.image);
    optics_window_set_cursor(OPTICS_WINDOW_CURSOR_BUSY);
    optics_window_set_cursor((optics_window_cursor)UINT32_MAX);
    OT_EXPECT(last.shape == OPTICS_WINDOW_CURSOR_ZOOM_IN);
    optics_window_cursor_id stale = optics_window_cursor_create(&opts);
    OT_EXPECT(optics_window_set_custom_cursor(stale));
    optics_window_set_cursor(OPTICS_WINDOW_CURSOR_DEFAULT);
    OT_EXPECT(last.shape == OPTICS_WINDOW_CURSOR_ZOOM_IN && !last.image);
    OT_EXPECT(optics_window_set_cursor_image(OPTICS_WINDOW_CURSOR_DEFAULT, &opts));
    optics_window_cursor_end();
    OT_EXPECT(!live);
    optics_window_cursor_begin(backend);
    optics_window_cursor_id fresh = optics_window_cursor_create(&opts);
    OT_EXPECT(fresh && fresh != stale && !optics_window_set_custom_cursor(stale));
    optics_window_cursor_release(stale);
    OT_EXPECT(optics_window_cursor_current().shape == OPTICS_WINDOW_CURSOR_DEFAULT);
    OT_EXPECT(live == 1);
    optics_window_cursor_end();
    OT_EXPECT(!live);
    return OT_REPORT();
}
