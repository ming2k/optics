#include "optics_test.h"

#include <optics/window/headless.h>

int main(void) {
    optics_window_headless *win = nullptr;
    OT_REQUIRE(optics_window_headless_create(
                   &(optics_window_headless_desc){.width = 160, .height = 120, .scale = 1.0f},
                   &win) == OPTICS_GFX_OK);
    OT_REQUIRE(win != nullptr);
    OT_REQUIRE(optics_window_headless_step(win, 1.0f / 60.0f) == OPTICS_GFX_OK);
    uint32_t pw = 0, ph = 0;
    OT_EXPECT(optics_window_headless_pixel_size(win, &pw, &ph));
    OT_EXPECT(pw == 160u && ph == 120u);
    optics_window_headless_destroy(win);
    return OT_REPORT();
}
