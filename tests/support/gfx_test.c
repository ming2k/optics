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

#if defined(__linux__)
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
#if defined(__linux__)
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

optics_gfx_device *optics_gfx_test_make_headless_device_in_flight(uint32_t frames_in_flight) {
    optics_gfx_device_desc d = OPTICS_GFX_DEVICE_DESC_INIT;
    d.headless = true;
    d.frames_in_flight = frames_in_flight;
    d.validation = OPTICS_GFX_VALIDATION_OFF;
    optics_gfx_device *out = nullptr;
    if (optics_gfx_device_create(&d, &out) != OPTICS_GFX_OK) {
        no_device();
        return nullptr;
    }
    pin_loaded_vulkan_drivers();
    return out;
}

optics_gfx_device *optics_gfx_test_make_headless_device(void) {
    return optics_gfx_test_make_headless_device_in_flight(1);
}

static bool validation_layer_available(void) {
    uint32_t count = 0;
    if (vkEnumerateInstanceLayerProperties(&count, nullptr) != VK_SUCCESS || count == 0)
        return false;
    VkLayerProperties *props = calloc(count, sizeof *props);
    if (!props)
        return false;
    bool found = false;
    if (vkEnumerateInstanceLayerProperties(&count, props) == VK_SUCCESS) {
        for (uint32_t i = 0; i < count; ++i) {
            if (strcmp(props[i].layerName, "VK_LAYER_KHRONOS_validation") == 0) {
                found = true;
                break;
            }
        }
    }
    free(props);
    return found;
}

optics_gfx_device *optics_gfx_test_make_dmabuf_device(void) {
    optics_gfx_device_features_desc features = OPTICS_GFX_DEVICE_FEATURES_DESC_INIT;
    features.required =
        OPTICS_GFX_DEVICE_FEATURE_DMABUF | OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE;
    optics_gfx_device_desc d = OPTICS_GFX_DEVICE_DESC_INIT;
    d.next = &features;
    d.headless = true;
    d.frames_in_flight = 1;
    d.validation = OPTICS_GFX_VALIDATION_OFF;
    optics_gfx_device *out = nullptr;
    if (optics_gfx_device_create(&d, &out) != OPTICS_GFX_OK)
        return nullptr;
    pin_loaded_vulkan_drivers();
    return out;
}

optics_gfx_device *optics_gfx_test_make_validation_device(optics_gfx_log_fn log) {
    if (!validation_layer_available())
        return nullptr;
    optics_gfx_device_desc d = OPTICS_GFX_DEVICE_DESC_INIT;
    d.headless = true;
    d.frames_in_flight = 1;
    d.validation = OPTICS_GFX_VALIDATION_ON;
    d.log = log;
    optics_gfx_device *out = nullptr;
    if (optics_gfx_device_create(&d, &out) != OPTICS_GFX_OK)
        return nullptr;
    pin_loaded_vulkan_drivers();
    return out;
}

optics_gfx_device *optics_gfx_test_make_validation_dmabuf_device(optics_gfx_log_fn log) {
    if (!validation_layer_available())
        return nullptr;
    optics_gfx_device_features_desc features = OPTICS_GFX_DEVICE_FEATURES_DESC_INIT;
    features.required =
        OPTICS_GFX_DEVICE_FEATURE_DMABUF | OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE;
    optics_gfx_device_desc d = OPTICS_GFX_DEVICE_DESC_INIT;
    d.next = &features;
    d.headless = true;
    d.frames_in_flight = 1;
    d.validation = OPTICS_GFX_VALIDATION_ON;
    d.log = log;
    optics_gfx_device *out = nullptr;
    if (optics_gfx_device_create(&d, &out) != OPTICS_GFX_OK)
        return nullptr;
    pin_loaded_vulkan_drivers();
    return out;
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

optics_gfx_shader_module *optics_gfx_test_make_module(const optics_gfx_shader_module_desc *desc) {
    optics_gfx_shader_module *module = nullptr;
    optics_gfx_result r = optics_gfx_shader_module_create(desc, &module);
    if (r != OPTICS_GFX_OK) {
        optics_gfx_error_info ei;
        optics_gfx_get_last_error(&ei);
        fprintf(stderr, "shader_module_create -> %s\n  %s\n", optics_gfx_result_string(r),
                ei.message ? ei.message : "(no info)");
        return nullptr;
    }
    return module;
}
