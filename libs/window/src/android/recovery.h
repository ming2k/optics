#ifndef OPTICS_WINDOW_ANDROID_RECOVERY_H
#define OPTICS_WINDOW_ANDROID_RECOVERY_H

#include <optics/gfx/core.h>

/* Retry budgets have distinct lifetimes. Successful presentation resets
 * transient WSI failures. Only a new run can opt into another device start. */
typedef struct android_recovery {
    bool device_restart_available;
    bool native_replaced;
    unsigned stale_generations;
} android_recovery;

typedef enum android_recovery_action : uint32_t {
    ANDROID_RETRY_FRAME,
    ANDROID_REBUILD_SWAPCHAIN,
    ANDROID_REPLACE_SURFACE,
    ANDROID_RESTART_DEVICE,
    ANDROID_FAIL,
} android_recovery_action;

[[nodiscard]] static inline android_recovery_action android_recover(android_recovery *budget,
                                                                    optics_gfx_result error) {
    switch (error) {
    case OPTICS_GFX_ERROR_TIMEOUT:
        return ANDROID_RETRY_FRAME;
    case OPTICS_GFX_ERROR_SURFACE_LOST:
        /* Allow a short burst of conflicting transforms during rotation,
         * never an unlimited sequence of unpresentable generations. */
        if (budget->stale_generations >= 8)
            return ANDROID_FAIL;
        ++budget->stale_generations;
        return ANDROID_REBUILD_SWAPCHAIN;
    case OPTICS_GFX_ERROR_NATIVE_SURFACE_LOST:
        if (budget->native_replaced)
            return ANDROID_FAIL;
        budget->native_replaced = true;
        return ANDROID_REPLACE_SURFACE;
    case OPTICS_GFX_ERROR_DEVICE_LOST:
        if (!budget->device_restart_available)
            return ANDROID_FAIL;
        budget->device_restart_available = false;
        return ANDROID_RESTART_DEVICE;
    default:
        return ANDROID_FAIL;
    }
}

static inline void android_reset_wsi_budget(android_recovery *budget) {
    budget->native_replaced = false;
    budget->stale_generations = 0;
}
#endif
