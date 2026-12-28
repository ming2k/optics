/* Vulkan instance and logical device creation. */
#include "bootstrap.h"
#include "selection.h"

#include <stdlib.h>
#include <string.h>
#ifdef __ANDROID__
#include <vulkan/vulkan_android.h>
#endif

/* ------------------------------------------------------------------ */
/*  Validation layer wiring                                           */
/* ------------------------------------------------------------------ */

static VKAPI_ATTR VkBool32 VKAPI_CALL debug_callback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT type,
    const VkDebugUtilsMessengerCallbackDataEXT *data, void *user) {
    optics_gfx_device *d = (optics_gfx_device *)user;
    optics_gfx_log_level level = OPTICS_GFX_LOG_INFO;
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
        level = OPTICS_GFX_LOG_ERROR;
    else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
        level = OPTICS_GFX_LOG_WARN;
    else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT)
        level = OPTICS_GFX_LOG_INFO;
    else
        level = OPTICS_GFX_LOG_DEBUG;
    (void)type;
    if (d && d->log && data && data->pMessage) {
        d->log(level, "vulkan-validation", 0, "%s", data->pMessage, d->log_user);
    }
    return VK_FALSE;
}

static bool has_layer(const VkLayerProperties *layers, uint32_t n, const char *name) {
    for (uint32_t i = 0; i < n; ++i) {
        if (strcmp(layers[i].layerName, name) == 0)
            return true;
    }
    return false;
}

static bool has_extension(const VkExtensionProperties *exts, uint32_t n, const char *name) {
    for (uint32_t i = 0; i < n; ++i) {
        if (strcmp(exts[i].extensionName, name) == 0)
            return true;
    }
    return false;
}

/* ------------------------------------------------------------------ */
/*  Instance                                                          */
/* ------------------------------------------------------------------ */

#define MAX_EXT 32
#define MAX_LAYER 4

static optics_gfx_result create_instance(optics_gfx_device *d, const optics_gfx_device_desc *desc) {
    /* Required instance extensions: caller list + debug-utils if validating. */
    const char *exts[MAX_EXT];
    uint32_t ext_count = 0;

    for (uint32_t i = 0; i < desc->required_instance_extension_count; ++i) {
        if (ext_count >= MAX_EXT) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "too many instance extensions");
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        }
        exts[ext_count++] = desc->required_instance_extensions[i];
    }

    if (desc->presentation != OPTICS_GFX_NATIVE_SURFACE_NONE) {
        const char *wsi_ext = nullptr;
        switch (desc->presentation) {
#ifdef __ANDROID__
        case OPTICS_GFX_NATIVE_SURFACE_ANDROID:
            wsi_ext = VK_KHR_ANDROID_SURFACE_EXTENSION_NAME;
            break;
#else
        case OPTICS_GFX_NATIVE_SURFACE_WAYLAND:
            wsi_ext = "VK_KHR_wayland_surface";
            break;
#endif
        default:
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                            "presentation surface kind unavailable on this platform");
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        }
        const char *pres_exts[2] = {VK_KHR_SURFACE_EXTENSION_NAME, wsi_ext};
        for (uint32_t p = 0; p < 2; ++p) {
            bool dup = false;
            for (uint32_t i = 0; i < ext_count; ++i) {
                if (strcmp(exts[i], pres_exts[p]) == 0) {
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                if (ext_count >= MAX_EXT) {
                    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                    "too many instance extensions");
                    return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                }
                exts[ext_count++] = pres_exts[p];
            }
        }
    }

    /* Validation: enable VK_LAYER_KHRONOS_validation + debug-utils ext. */
    const char *layers[MAX_LAYER];
    uint32_t layer_count = 0;
    bool want_validation = false;

    switch (desc->validation) {
    case OPTICS_GFX_VALIDATION_ON:
        want_validation = true;
        break;
    case OPTICS_GFX_VALIDATION_OFF:
        want_validation = false;
        break;
    case OPTICS_GFX_VALIDATION_AUTO:
#ifdef NDEBUG
        want_validation = false;
#else
        want_validation = true;
#endif
        break;
    default:
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "unknown validation mode");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }

    /* Enumerate instance extensions once: gates optional extensions the
     * library benefits from but does not require. */
    uint32_t inst_avail = 0;
    VkExtensionProperties *inst_exts = nullptr;
    VkResult ier = vkEnumerateInstanceExtensionProperties(nullptr, &inst_avail, nullptr);
    if (ier == VK_SUCCESS && inst_avail > 0) {
        inst_exts = calloc(inst_avail, sizeof(*inst_exts));
        if (inst_exts)
            ier = vkEnumerateInstanceExtensionProperties(nullptr, &inst_avail, inst_exts);
    }

    /* VK_EXT_debug_utils: enable whenever advertised, validation or not.
     * The messenger is validation-only, but object naming must also work
     * in release builds under RenderDoc (which injects the extension). */
    if (inst_exts && ier == VK_SUCCESS) {
        if (has_extension(inst_exts, inst_avail, VK_EXT_DEBUG_UTILS_EXTENSION_NAME) &&
            ext_count < MAX_EXT) {
            exts[ext_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
            d->has_debug_utils = true;
        }
        /* VK_EXT_swapchain_colorspace: required for any non-sRGB
         * VkColorSpaceKHR (ADR-0069). Enable whenever advertised —
         * drivers that lack it only offer SRGB_NONLINEAR anyway — but only
         * on an instance that has VK_KHR_surface, which it requires
         * (VUID-vkCreateInstance-ppEnabledExtensionNames-01388). A headless
         * instance has no surface and no colour space to choose. */
        bool has_surface = false;
        for (uint32_t i = 0; i < ext_count; ++i)
            if (strcmp(exts[i], VK_KHR_SURFACE_EXTENSION_NAME) == 0)
                has_surface = true;
        if (has_surface &&
            has_extension(inst_exts, inst_avail, VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME) &&
            ext_count < MAX_EXT) {
            exts[ext_count++] = VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME;
        }
    }
    free(inst_exts);

    if (want_validation && d->has_debug_utils) {
        uint32_t avail = 0;
        VkResult lr = vkEnumerateInstanceLayerProperties(&avail, nullptr);
        VkLayerProperties *layer_props = nullptr;
        if (lr == VK_SUCCESS && avail > 0) {
            layer_props = calloc(avail, sizeof(*layer_props));
            if (layer_props) {
                lr = vkEnumerateInstanceLayerProperties(&avail, layer_props);
            }
        }
        if (lr == VK_SUCCESS && layer_props &&
            has_layer(layer_props, avail, "VK_LAYER_KHRONOS_validation")) {
            layers[layer_count++] = "VK_LAYER_KHRONOS_validation";
            d->validation_enabled = true;
        }
        free(layer_props);
    }

    if (desc->validation == OPTICS_GFX_VALIDATION_ON && !d->validation_enabled) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "validation requires VK_LAYER_KHRONOS_validation and VK_EXT_debug_utils");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }

    VkApplicationInfo ai = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "optics app",
        .applicationVersion = 0,
        .pEngineName = "optics",
        .engineVersion = OPTICS_GFX_VERSION_NUMBER,
        .apiVersion = VK_API_VERSION_1_3,
    };

    VkInstanceCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &ai,
        .enabledLayerCount = layer_count,
        .ppEnabledLayerNames = layers,
        .enabledExtensionCount = ext_count,
        .ppEnabledExtensionNames = exts,
    };

    VkResult vr = vkCreateInstance(&ici, nullptr, &d->instance);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreateInstance failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }

    if (d->validation_enabled) {
        VkDebugUtilsMessengerCreateInfoEXT dmci = {
            .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
            .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                               VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
            .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                           VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                           VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT,
            .pfnUserCallback = debug_callback,
            .pUserData = d,
        };
        PFN_vkCreateDebugUtilsMessengerEXT create_dum =
            (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(
                d->instance, "vkCreateDebugUtilsMessengerEXT");
        vr = create_dum ? create_dum(d->instance, &dmci, nullptr, &d->debug_messenger)
                        : VK_ERROR_EXTENSION_NOT_PRESENT;
        if (vr != VK_SUCCESS) {
            if (desc->validation == OPTICS_GFX_VALIDATION_ON) {
                OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                                   "could not create Vulkan validation messenger", vr);
                return OPTICS_GFX_ERROR_BACKEND_FAILURE;
            }
            d->validation_enabled = false;
        }
    }

    return OPTICS_GFX_OK;
}

static optics_gfx_result create_logical_device(optics_gfx_device *d,
                                               const optics_gfx_vk_device_plan *plan) {
    const bool high_priority = plan->priority != OPTICS_GFX_VK_PRIORITY_DEFAULT;
    /* Queue create infos: graphics; transfer iff dedicated. */
    float prio = 1.0f;
    VkDeviceQueueGlobalPriorityCreateInfoKHR global_prio_ci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO_KHR,
        .globalPriority = VK_QUEUE_GLOBAL_PRIORITY_REALTIME_KHR,
    };
    VkDeviceQueueCreateInfo qcis[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
            .pNext = high_priority ? &global_prio_ci : nullptr,
            .queueFamilyIndex = d->graphics_family,
            .queueCount = 1,
            .pQueuePriorities = &prio,
        },
    };
    uint32_t qci_count = 1;
    if (d->transfer_dedicated && d->transfer_family != d->graphics_family) {
        qcis[1] = (VkDeviceQueueCreateInfo){
            .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
            .queueFamilyIndex = d->transfer_family,
            .queueCount = 1,
            .pQueuePriorities = &prio,
        };
        qci_count = 2;
    }

    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext = &plan->core,
        .queueCreateInfoCount = qci_count,
        .pQueueCreateInfos = qcis,
        .enabledExtensionCount = plan->extension_count,
        .ppEnabledExtensionNames = plan->extensions,
    };

    /* Tiered negotiation: REALTIME -> HIGH -> MEDIUM. Never report a priority
     * that vkCreateDevice did not actually grant. */
    optics_gfx_queue_global_priority granted_priority = OPTICS_GFX_QUEUE_GLOBAL_PRIORITY_MEDIUM;
    VkResult vr = VK_ERROR_UNKNOWN;
    if (high_priority) {
        static const struct {
            VkQueueGlobalPriorityKHR vk_prio;
            optics_gfx_queue_global_priority gfx_prio;
        } tiers[] = {
            {VK_QUEUE_GLOBAL_PRIORITY_REALTIME_KHR, OPTICS_GFX_QUEUE_GLOBAL_PRIORITY_REALTIME},
            {VK_QUEUE_GLOBAL_PRIORITY_HIGH_KHR, OPTICS_GFX_QUEUE_GLOBAL_PRIORITY_HIGH},
        };
        for (size_t i = 0; i < sizeof(tiers) / sizeof(tiers[0]); ++i) {
            global_prio_ci.globalPriority = tiers[i].vk_prio;
            qcis[0].pNext = &global_prio_ci;
            vr = vkCreateDevice(d->physical_device, &dci, nullptr, &d->device);
            if (vr == VK_SUCCESS) {
                granted_priority = tiers[i].gfx_prio;
                break;
            }
            if (vr != VK_ERROR_NOT_PERMITTED_KHR && vr != VK_ERROR_NOT_PERMITTED_EXT &&
                vr != VK_ERROR_INITIALIZATION_FAILED) {
                break;
            }
        }
        if (vr != VK_SUCCESS && plan->priority == OPTICS_GFX_VK_PRIORITY_OPTIONAL &&
            (vr == VK_ERROR_NOT_PERMITTED_KHR || vr == VK_ERROR_NOT_PERMITTED_EXT ||
             vr == VK_ERROR_INITIALIZATION_FAILED)) {
            qcis[0].pNext = nullptr;
            vr = vkCreateDevice(d->physical_device, &dci, nullptr, &d->device);
            granted_priority = OPTICS_GFX_QUEUE_GLOBAL_PRIORITY_MEDIUM;
        }
    } else {
        vr = vkCreateDevice(d->physical_device, &dci, nullptr, &d->device);
    }
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreateDevice failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    d->queue_global_priority = granted_priority;
    if (granted_priority == OPTICS_GFX_QUEUE_GLOBAL_PRIORITY_MEDIUM) {
        d->enabled_features &= ~OPTICS_GFX_DEVICE_FEATURE_HIGH_PRIORITY_QUEUE;
    } else {
        d->enabled_features |= OPTICS_GFX_DEVICE_FEATURE_HIGH_PRIORITY_QUEUE;
    }

    vkGetDeviceQueue(d->device, d->graphics_family, 0, &d->graphics_queue);
    vkGetDeviceQueue(d->device, d->transfer_family, 0, &d->transfer_queue);

    if (d->has_debug_utils) {
        d->pfn_set_name = (PFN_vkSetDebugUtilsObjectNameEXT)vkGetDeviceProcAddr(
            d->device, "vkSetDebugUtilsObjectNameEXT");
        d->pfn_cmd_begin_label = (PFN_vkCmdBeginDebugUtilsLabelEXT)vkGetDeviceProcAddr(
            d->device, "vkCmdBeginDebugUtilsLabelEXT");
        d->pfn_cmd_end_label = (PFN_vkCmdEndDebugUtilsLabelEXT)vkGetDeviceProcAddr(
            d->device, "vkCmdEndDebugUtilsLabelEXT");
    }
    if (d->has_hdr_metadata) {
        d->pfn_set_hdr_metadata =
            (PFN_vkSetHdrMetadataEXT)vkGetDeviceProcAddr(d->device, "vkSetHdrMetadataEXT");
    }
    if (plan->external_semaphore_fd)
        d->pfn_get_semaphore_fd =
            (PFN_vkGetSemaphoreFdKHR)vkGetDeviceProcAddr(d->device, "vkGetSemaphoreFdKHR");

    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_vk_bootstrap(optics_gfx_device *d, const optics_gfx_device_desc *desc,
                                          const optics_gfx_device_drm_node_desc *drm_node,
                                          const optics_gfx_device_features_desc *features) {
    optics_gfx_result r = create_instance(d, desc);
    if (r != OPTICS_GFX_OK)
        return r;
    const optics_gfx_vk_request request = {
        .desc = desc,
        .drm_node = drm_node,
        .features = features,
    };
    optics_gfx_vk_device_plan plan;
    r = optics_gfx_vk_select_device(d, &request, &plan);
    if (r != OPTICS_GFX_OK)
        return r;
    return create_logical_device(d, &plan);
}
