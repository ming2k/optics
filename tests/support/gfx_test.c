/*
 * gfx_test.c — Vulkan device fixtures for the shared test support library.
 *
 * The fixture layer is deliberately separate from <optics_test.h>: a runtime
 * test's assertion accounting must not depend on Vulkan headers, and a Vulkan
 * probe must not own test counters.
 */
#include "gfx_test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__linux__) && !defined(__ANDROID__)
#include <dlfcn.h>
#endif

/* LeakSanitizer: Mesa ICDs leak a handful of driver-internal blocks at
 * vkDestroyDevice (for example ANV's companion RCS command buffer). Those
 * blocks are allocated and owned entirely inside the driver; gfx cannot free
 * them. Suppress by ICD module so the suites stay signal-bearing: a gfx-side
 * leak still reports because every gfx object also owns a host block
 * allocated in liboptics_gfx.so, which no entry below matches. */
const char *__lsan_default_suppressions(void) {
    return "leak:libvulkan_intel\n"
           "leak:libvulkan_lvp\n"
           "leak:libvulkan_radeon\n"
           "leak:libvulkan_nouveau\n";
}

/* The Vulkan loader dlcloses ICDs at vkDestroyInstance; by the time
 * LeakSanitizer symbolises its report the driver mapping is gone and the
 * suppressions above can never match. Re-open every loaded ICD with
 * RTLD_NODELETE so it stays mapped through process exit. RTLD_NOLOAD only
 * promotes libraries that are already resident — nothing new is loaded. */
#if defined(__linux__) && !defined(__ANDROID__)
static void pin_loaded_vulkan_drivers(void) {
    FILE *maps = fopen("/proc/self/maps", "r");
    if (!maps)
        return;
    char line[512];
    char last[512] = "";
    while (fgets(line, sizeof line, maps)) {
        char *path = strchr(line, '/');
        if (!path || !strstr(path, "libvulkan_"))
            continue;
        path[strcspn(path, "\n")] = '\0';
        if (strcmp(path, last) == 0)
            continue;
        strcpy(last, path);
        dlopen(path, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE);
    }
    fclose(maps);
}
#else
static void pin_loaded_vulkan_drivers(void) {}
#endif

/* A lane that exists to exercise the GPU sets OPTICS_TEST_REQUIRE_GPU=1, and
 * then a missing device is a failure, not a skip: a wrong ICD path or an
 * unmet device requirement otherwise turns the whole integration suite into
 * green skips that prove nothing. */
static void no_device(void) {
    const char *req = getenv("OPTICS_TEST_REQUIRE_GPU");
    if (!req || !req[0] || strcmp(req, "0") == 0)
        return;
    optics_gfx_error_info err = {};
    optics_gfx_get_last_error(&err);
    fprintf(stderr,
            "OPTICS_TEST_REQUIRE_GPU is set but no headless Vulkan device could be created: "
            "%s (%s)\n",
            err.message ? err.message : "no diagnostic", err.function ? err.function : "?");
    abort();
}

static void validation_log(optics_gfx_log_level level, const char *file, int line, const char *fmt,
                           const char *msg, void *user) {
    (void)line;
    (void)fmt;
    (void)user;
    if (level >= OPTICS_GFX_LOG_WARN && file && strcmp(file, "vulkan-validation") == 0) {
        fprintf(stderr, "[gfx validation] %s\n", msg);
        if (level >= OPTICS_GFX_LOG_ERROR)
            abort();
    }
}

bool optics_gfx_test_configure_validation(optics_gfx_device_desc *desc, optics_gfx_log_fn log) {
    const char *required = getenv("OPTICS_TEST_REQUIRE_VALIDATION");
    const bool strict = required && *required && strcmp(required, "0") != 0;
    desc->validation = log || strict ? OPTICS_GFX_VALIDATION_ON : OPTICS_GFX_VALIDATION_OFF;
    desc->log = log ? log : strict ? validation_log : nullptr;
    return strict;
}

/* One fixture policy for ordinary and external-memory devices. Tests that
 * count diagnostics supply their own callback and always require validation. */
static optics_gfx_device *make_device(uint32_t frames, bool dmabuf, optics_gfx_log_fn log) {
    optics_gfx_device_features_desc features = OPTICS_GFX_DEVICE_FEATURES_DESC_INIT;
    features.required =
        OPTICS_GFX_DEVICE_FEATURE_DMABUF | OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE;
    optics_gfx_device_desc desc = OPTICS_GFX_DEVICE_DESC_INIT;
    desc.next = dmabuf ? &features : nullptr;
    desc.headless = true;
    desc.frames_in_flight = frames;
    const bool strict = optics_gfx_test_configure_validation(&desc, log);
    optics_gfx_device *out = nullptr;
    if (optics_gfx_device_create(&desc, &out) != OPTICS_GFX_OK) {
        if (!dmabuf && strict) {
            optics_gfx_error_info err = {};
            optics_gfx_get_last_error(&err);
            fprintf(stderr, "required validation device unavailable: %s\n",
                    err.message ? err.message : "no diagnostic");
            exit(EXIT_FAILURE);
        }
        if (!dmabuf && !log)
            no_device();
        return nullptr;
    }
    pin_loaded_vulkan_drivers();
    return out;
}

optics_gfx_device *optics_gfx_test_make_headless_device_in_flight(uint32_t frames_in_flight) {
    return make_device(frames_in_flight, false, nullptr);
}

optics_gfx_device *optics_gfx_test_make_headless_device(void) {
    return make_device(1, false, nullptr);
}

optics_gfx_device *optics_gfx_test_make_dmabuf_device(void) {
    return make_device(1, true, nullptr);
}

optics_gfx_device *optics_gfx_test_make_validation_device(optics_gfx_log_fn log) {
    return make_device(1, false, log ? log : validation_log);
}

optics_gfx_device *optics_gfx_test_make_validation_dmabuf_device(optics_gfx_log_fn log) {
    return make_device(1, true, log ? log : validation_log);
}

uint32_t optics_gfx_test_find_memory_type(optics_gfx_device *device, uint32_t filter,
                                          VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(optics_gfx_device_vk_physical_device(device), &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
        if (!(filter & (1u << i)))
            continue;
        if ((mp.memoryTypes[i].propertyFlags & want) == want)
            return i;
    }
    return UINT32_MAX;
}
