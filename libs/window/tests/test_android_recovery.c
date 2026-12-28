#include "android/recovery.h"
#include "optics_test.h"

static void test_repeated_window_replacement(void) {
    android_recovery budget = {.device_restart_available = true};
    /* A new native window or a successful present replenishes WSI retries.
     * Neither event grants a second device restart in the same process run. */
    for (unsigned window = 0; window < 10; ++window) {
        android_reset_wsi_budget(&budget);
        OT_EXPECT(android_recover(&budget, OPTICS_GFX_ERROR_SURFACE_LOST) ==
                  ANDROID_REBUILD_SWAPCHAIN);
        OT_EXPECT(android_recover(&budget, OPTICS_GFX_ERROR_NATIVE_SURFACE_LOST) ==
                  ANDROID_REPLACE_SURFACE);
        OT_EXPECT(android_recover(&budget, OPTICS_GFX_ERROR_TIMEOUT) == ANDROID_RETRY_FRAME);
        OT_EXPECT(android_recover(&budget, OPTICS_GFX_ERROR_NATIVE_SURFACE_LOST) == ANDROID_FAIL);
        if (window == 4)
            OT_EXPECT(android_recover(&budget, OPTICS_GFX_ERROR_DEVICE_LOST) ==
                      ANDROID_RESTART_DEVICE);
        if (window > 4)
            OT_EXPECT(android_recover(&budget, OPTICS_GFX_ERROR_DEVICE_LOST) == ANDROID_FAIL);
    }
}

static void test_terminal_failures(void) {
    const optics_gfx_result fatal[] = {OPTICS_GFX_ERROR_OUT_OF_MEMORY,
                                       OPTICS_GFX_ERROR_INVALID_STATE, OPTICS_GFX_ERROR_UNSUPPORTED,
                                       OPTICS_GFX_ERROR_BACKEND_FAILURE};
    for (size_t i = 0; i < sizeof fatal / sizeof *fatal; ++i) {
        android_recovery budget = {.device_restart_available = true};
        OT_EXPECT(android_recover(&budget, fatal[i]) == ANDROID_FAIL);
        OT_EXPECT(budget.device_restart_available && !budget.native_replaced &&
                  !budget.stale_generations);
    }
}

int main(void) {
    test_repeated_window_replacement();
    test_terminal_failures();
    android_recovery policy = {};
    OT_EXPECT(android_recover(&policy, OPTICS_GFX_ERROR_DEVICE_LOST) == ANDROID_FAIL);
    policy.device_restart_available = true;
    for (unsigned i = 0; i < 8; ++i) {
        OT_EXPECT(android_recover(&policy, OPTICS_GFX_ERROR_TIMEOUT) == ANDROID_RETRY_FRAME);
        OT_EXPECT(android_recover(&policy, OPTICS_GFX_ERROR_SURFACE_LOST) ==
                  ANDROID_REBUILD_SWAPCHAIN);
    }
    OT_EXPECT(android_recover(&policy, OPTICS_GFX_ERROR_SURFACE_LOST) == ANDROID_FAIL);
    OT_EXPECT(android_recover(&policy, OPTICS_GFX_ERROR_NATIVE_SURFACE_LOST) ==
              ANDROID_REPLACE_SURFACE);
    OT_EXPECT(android_recover(&policy, OPTICS_GFX_ERROR_NATIVE_SURFACE_LOST) == ANDROID_FAIL);
    OT_EXPECT(android_recover(&policy, OPTICS_GFX_ERROR_DEVICE_LOST) == ANDROID_RESTART_DEVICE);
    android_reset_wsi_budget(&policy);
    OT_EXPECT(android_recover(&policy, OPTICS_GFX_ERROR_DEVICE_LOST) == ANDROID_FAIL);
    OT_EXPECT(android_recover(&policy, OPTICS_GFX_ERROR_SURFACE_LOST) == ANDROID_REBUILD_SWAPCHAIN);
    OT_EXPECT(android_recover(&policy, OPTICS_GFX_ERROR_NATIVE_SURFACE_LOST) ==
              ANDROID_REPLACE_SURFACE);
    OT_EXPECT(android_recover(&policy, OPTICS_GFX_ERROR_BACKEND_FAILURE) == ANDROID_FAIL);
    return OT_REPORT();
}
