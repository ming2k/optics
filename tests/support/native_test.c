#include "gfx_test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

optics_gfx_device *optics_gfx_test_make_headless_device_in_flight(uint32_t frames) {
    optics_gfx_device_desc o = OPTICS_GFX_DEVICE_DESC_INIT;
    o.headless = true;
    o.frames_in_flight = frames;
    o.log = optics_gfx_console_logger;
    const char *validate = getenv("OPTICS_TEST_REQUIRE_VALIDATION");
    if (validate && strcmp(validate, "1") == 0)
        o.validation = OPTICS_GFX_VALIDATION_ON;
    optics_gfx_device *d = nullptr;
    optics_gfx_result result = optics_gfx_device_create(&o, &d);
    if (result != OPTICS_GFX_OK) {
        fprintf(stderr, "Native device creation failed (%s)\n", optics_gfx_result_string(result));
        const char *require = getenv("OPTICS_TEST_REQUIRE_GPU");
        if (result != OPTICS_GFX_ERROR_UNSUPPORTED || (require && strcmp(require, "1") == 0) ||
            o.validation == OPTICS_GFX_VALIDATION_ON)
            exit(EXIT_FAILURE);
    }
    return d;
}
optics_gfx_device *optics_gfx_test_make_headless_device(void) {
    return optics_gfx_test_make_headless_device_in_flight(1);
}
