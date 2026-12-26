/* Vulkan instance, physical device and queue selection, logical device creation. */
#include "bootstrap.h"
#include "device.h"

#include <stdlib.h>
#include <string.h>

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

static bool has_global_priority_extension(const VkExtensionProperties *available, uint32_t count) {
    return available && (has_extension(available, count, VK_KHR_GLOBAL_PRIORITY_EXTENSION_NAME) ||
                         has_extension(available, count, VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME));
}

#ifdef OPTICS_GFX_HAVE_DMABUF
static const char *const dmabuf_feature_extensions[] = {
    VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
    VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME,
    VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME,
    VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME,
};

static bool extension_bundle_supported(const VkExtensionProperties *available, uint32_t count,
                                       const char *const *extensions, uint32_t extension_count) {
    for (uint32_t i = 0; i < extension_count; ++i) {
        if (!has_extension(available, count, extensions[i]))
            return false;
    }
    return true;
}

static bool feature_bundle_supported(const VkExtensionProperties *available, uint32_t count,
                                     optics_gfx_device_feature_flags features) {
    if ((features & OPTICS_GFX_DEVICE_FEATURE_DMABUF) != 0 &&
        !extension_bundle_supported(
            available, count, dmabuf_feature_extensions,
            (uint32_t)(sizeof(dmabuf_feature_extensions) / sizeof(dmabuf_feature_extensions[0])))) {
        return false;
    }
    if ((features & OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE) != 0 &&
        (!extension_bundle_supported(available, count, dmabuf_feature_extensions,
                                     (uint32_t)(sizeof(dmabuf_feature_extensions) /
                                                sizeof(dmabuf_feature_extensions[0]))) ||
         !has_extension(available, count, VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME))) {
        return false;
    }
    if ((features & OPTICS_GFX_DEVICE_FEATURE_HIGH_PRIORITY_QUEUE) != 0 &&
        !has_global_priority_extension(available, count)) {
        return false;
    }
    return (features & ~OPTICS_GFX_DEVICE_FEATURE_KNOWN_MASK) == 0;
}
#else
static bool feature_bundle_supported(const VkExtensionProperties *available, uint32_t count,
                                     optics_gfx_device_feature_flags features) {
    if ((features & OPTICS_GFX_DEVICE_FEATURE_HIGH_PRIORITY_QUEUE) != 0 &&
        !has_global_priority_extension(available, count)) {
        return false;
    }
    return (features & ~OPTICS_GFX_DEVICE_FEATURE_KNOWN_MASK) == 0;
}
#endif /* OPTICS_GFX_HAVE_DMABUF */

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
        case OPTICS_GFX_NATIVE_SURFACE_WAYLAND:
            wsi_ext = "VK_KHR_wayland_surface";
            break;
        default:
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "unknown presentation surface kind");
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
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

/* ------------------------------------------------------------------ */
/*  Physical device selection                                         */
/* ------------------------------------------------------------------ */

static const char *required_device_ext_baseline[] = {
    /* Vulkan 1.3 promoted features cover sync2, dynamic rendering,
     * timeline semaphores, buffer device address. Descriptor indexing
     * is promoted to core 1.2 features. We don't need to enable these
     * as extensions on a 1.3 device — they're in PhysicalDeviceFeatures2
     * chain instead. */
    nullptr,
};

static int score_device(VkPhysicalDevice pd, bool prefer_integrated) {
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(pd, &props);
    if (props.apiVersion < VK_API_VERSION_1_3)
        return -1;
    switch (props.deviceType) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
        return prefer_integrated ? 500 : 1000;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
        return prefer_integrated ? 1000 : 500;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
        return 200;
    case VK_PHYSICAL_DEVICE_TYPE_CPU:
        return 100;
    default:
        return 0;
    }
}

/* OPTICS_GFX_GPU_PREFERENCE=integrated|low-power biases generic (non-DRM-pinned)
 * device selection toward the integrated GPU. It is a *preference*, never a
 * strict constraint: a candidate must still satisfy every requirement in the
 * descriptor, and it is deliberately ignored when a DRM node is pinned, where
 * ADR-0049 makes the physical-GPU identity the binding contract. */
static bool gpu_preference_prefers_integrated(void) {
    const char *pref = getenv("OPTICS_GFX_GPU_PREFERENCE");
    if (!pref)
        return false;
    return strcmp(pref, "integrated") == 0 || strcmp(pref, "low-power") == 0;
}

static bool required_device_features_supported(VkPhysicalDevice pd,
                                               VkPhysicalDeviceFeatures *core_features) {
    VkPhysicalDeviceVulkan13Features have13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
    };
    VkPhysicalDeviceVulkan12Features have12 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .pNext = &have13,
    };
    VkPhysicalDeviceVulkan11Features have11 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,
        .pNext = &have12,
    };
    VkPhysicalDeviceFeatures2 have2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
        .pNext = &have11,
    };
    vkGetPhysicalDeviceFeatures2(pd, &have2);
    if (core_features)
        *core_features = have2.features;
    return have13.dynamicRendering && have13.synchronization2 &&
           have13.shaderDemoteToHelperInvocation && have12.timelineSemaphore &&
           have12.bufferDeviceAddress && have12.hostQueryReset && have11.shaderDrawParameters &&
           have12.descriptorIndexing && have12.descriptorBindingPartiallyBound &&
           have12.descriptorBindingVariableDescriptorCount &&
           have12.descriptorBindingSampledImageUpdateAfterBind &&
           have12.descriptorBindingStorageImageUpdateAfterBind &&
           have12.descriptorBindingStorageBufferUpdateAfterBind &&
           have12.descriptorBindingUpdateUnusedWhilePending && have12.runtimeDescriptorArray &&
           have12.shaderSampledImageArrayNonUniformIndexing &&
           have12.shaderStorageImageArrayNonUniformIndexing &&
           have12.shaderStorageBufferArrayNonUniformIndexing;
}

/* Compute, graphics, and the barriers between them share one queue. */
static bool supports_graphics_queue(VkQueueFlags flags) {
    const VkQueueFlags required = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
    return (flags & required) == required;
}

static bool device_meets_requirements(VkPhysicalDevice pd, const optics_gfx_device_desc *desc,
                                      optics_gfx_device_feature_flags required_features) {
    uint32_t qcount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &qcount, nullptr);
    if (qcount == 0)
        return false;
    VkQueueFamilyProperties *queues = calloc(qcount, sizeof(*queues));
    if (!queues)
        return false;
    vkGetPhysicalDeviceQueueFamilyProperties(pd, &qcount, queues);
    bool has_graphics = false;
    for (uint32_t i = 0; i < qcount; ++i)
        has_graphics |= supports_graphics_queue(queues[i].queueFlags);
    free(queues);
    if (!has_graphics)
        return false;

    if (desc->required_device_extension_count > 0 || required_features != 0 ||
        desc->presentation != OPTICS_GFX_NATIVE_SURFACE_NONE) {
        uint32_t count = 0;
        if (vkEnumerateDeviceExtensionProperties(pd, nullptr, &count, nullptr) != VK_SUCCESS ||
            count == 0)
            return false;
        VkExtensionProperties *available = calloc(count, sizeof(*available));
        if (!available)
            return false;
        VkResult vr = vkEnumerateDeviceExtensionProperties(pd, nullptr, &count, available);
        bool supported = vr == VK_SUCCESS;
        for (uint32_t i = 0; supported && i < desc->required_device_extension_count; ++i)
            supported = has_extension(available, count, desc->required_device_extensions[i]);
        if (supported && desc->presentation != OPTICS_GFX_NATIVE_SURFACE_NONE)
            supported = has_extension(available, count, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        if (supported)
            supported = feature_bundle_supported(available, count, required_features);
        free(available);
        if (!supported)
            return false;
    }

    return required_device_features_supported(pd, nullptr);
}

static bool physical_device_has_extension(VkPhysicalDevice pd, const char *name) {
    uint32_t count = 0;
    if (vkEnumerateDeviceExtensionProperties(pd, nullptr, &count, nullptr) != VK_SUCCESS ||
        count == 0)
        return false;
    VkExtensionProperties *available = calloc(count, sizeof(*available));
    if (!available)
        return false;
    VkResult vr = vkEnumerateDeviceExtensionProperties(pd, nullptr, &count, available);
    bool present = vr == VK_SUCCESS && has_extension(available, count, name);
    free(available);
    return present;
}

static bool physical_device_drm_identity(VkPhysicalDevice pd, optics_gfx_drm_device_identity *out) {
    *out = (optics_gfx_drm_device_identity){};
    if (!physical_device_has_extension(pd, VK_EXT_PHYSICAL_DEVICE_DRM_EXTENSION_NAME))
        return false;

    VkPhysicalDeviceDrmPropertiesEXT drm = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRM_PROPERTIES_EXT,
    };
    VkPhysicalDeviceProperties2 properties = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
        .pNext = &drm,
    };
    vkGetPhysicalDeviceProperties2(pd, &properties);

    if (drm.hasPrimary && drm.primaryMajor >= 0 && drm.primaryMajor <= UINT32_MAX &&
        drm.primaryMinor >= 0 && drm.primaryMinor <= UINT32_MAX) {
        out->has_primary = true;
        out->primary.major = (uint32_t)drm.primaryMajor;
        out->primary.minor = (uint32_t)drm.primaryMinor;
    }
    if (drm.hasRender && drm.renderMajor >= 0 && drm.renderMajor <= UINT32_MAX &&
        drm.renderMinor >= 0 && drm.renderMinor <= UINT32_MAX) {
        out->has_render = true;
        out->render.major = (uint32_t)drm.renderMajor;
        out->render.minor = (uint32_t)drm.renderMinor;
    }
    return out->has_primary || out->has_render;
}

static bool device_matches_drm_node(VkPhysicalDevice pd,
                                    const optics_gfx_device_drm_node_desc *required) {
    if (!required)
        return true;
    optics_gfx_drm_device_identity identity;
    if (!physical_device_drm_identity(pd, &identity))
        return false;
    return (identity.has_primary && identity.primary.major == required->drm_major &&
            identity.primary.minor == required->drm_minor) ||
           (identity.has_render && identity.render.major == required->drm_major &&
            identity.render.minor == required->drm_minor);
}

static optics_gfx_result pick_physical_device(optics_gfx_device *d,
                                              const optics_gfx_device_desc *desc,
                                              const optics_gfx_device_drm_node_desc *drm_node,
                                              optics_gfx_device_feature_flags required_features) {
    uint32_t count = 0;
    VkResult vr = vkEnumeratePhysicalDevices(d->instance, &count, nullptr);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkEnumeratePhysicalDevices failed",
                           vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    if (count == 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "no Vulkan-capable GPU found");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }

    VkPhysicalDevice *pds =
        calloc(count, sizeof(*pds)); // NOLINT(bugprone-sizeof-expression): pointer array
    if (!pds)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    vr = vkEnumeratePhysicalDevices(d->instance, &count, pds);
    if (vr != VK_SUCCESS) {
        free(pds);
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkEnumeratePhysicalDevices failed",
                           vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }

    VkPhysicalDevice best = VK_NULL_HANDLE;
    int best_score = -1;
    /* The env preference is a generic-app default; a pinned DRM node is a
     * strict contract (ADR-0049) and must not be re-biased by it. */
    bool prefer_integrated = drm_node == nullptr && gpu_preference_prefers_integrated();
    for (uint32_t i = 0; i < count; ++i) {
        if (!device_matches_drm_node(pds[i], drm_node))
            continue;
        if (!device_meets_requirements(pds[i], desc, required_features))
            continue;
        int s = score_device(pds[i], prefer_integrated);
        if (s > best_score) {
            best_score = s;
            best = pds[i];
        }
    }
    free(pds);

    if (best == VK_NULL_HANDLE || best_score < 0) {
        if (drm_node) {
            OPTICS_GFX_FAIL(
                OPTICS_GFX_ERROR_UNSUPPORTED,
                "no Vulkan device matches the required DRM node and features/extensions");
        } else {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                            "no Vulkan device satisfies the required features and extensions");
        }
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }

    d->physical_device = best;
    (void)physical_device_drm_identity(best, &d->drm_identity);
    vkGetPhysicalDeviceProperties(d->physical_device, &d->props);
    vkGetPhysicalDeviceMemoryProperties(d->physical_device, &d->mem_props);

    d->vendor_id = d->props.vendorID;
    d->device_id = d->props.deviceID;
    d->is_nvidia = (d->props.vendorID == 0x10DE);
    d->is_amd = (d->props.vendorID == 0x1002 || d->props.vendorID == 0x1022);
    d->is_intel = (d->props.vendorID == 0x8086);
    d->is_apple = (d->props.vendorID == 0x106B);
    d->buffer_image_granularity = d->props.limits.bufferImageGranularity;

    /* Cache the descriptor-indexing properties for the bindless heap. */
    d->descriptor_indexing_props = (VkPhysicalDeviceDescriptorIndexingProperties){
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES,
    };
    VkPhysicalDeviceProperties2 p2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
        .pNext = &d->descriptor_indexing_props,
    };
    vkGetPhysicalDeviceProperties2(d->physical_device, &p2);
    return OPTICS_GFX_OK;
}

/* ------------------------------------------------------------------ */
/*  Queue family selection                                            */
/* ------------------------------------------------------------------ */

#define INVALID_FAMILY UINT32_C(0xffffffff)

static optics_gfx_result pick_queue_families(optics_gfx_device *d) {
    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(d->physical_device, &count, nullptr);
    if (count == 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "physical device exposes no queue families");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    VkQueueFamilyProperties *families = calloc(count, sizeof(*families));
    if (!families)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    vkGetPhysicalDeviceQueueFamilyProperties(d->physical_device, &count, families);
    /* vkGetPhysicalDeviceQueueFamilyProperties is void-returning; no
     * VkResult to check (Vulkan 1.0 guarantee). */

    d->graphics_family = INVALID_FAMILY;
    d->transfer_family = INVALID_FAMILY;
    d->transfer_dedicated = false;

    /* Use the same family requirements as device selection. */
    for (uint32_t i = 0; i < count; ++i) {
        if (supports_graphics_queue(families[i].queueFlags)) {
            d->graphics_family = i;
            /* Timestamp support is a per-queue-family property; capture it
             * for optics_gfx_device_get_limits (feature discovery by query, not
             * by watching timestamp collection come back empty). */
            d->graphics_queue_timestamp_valid_bits = families[i].timestampValidBits;
            break;
        }
    }

    /* Transfer: prefer a dedicated family (TRANSFER but not GRAPHICS or COMPUTE).
     * If none exists, fall back to a COMPUTE+TRANSFER family. Then to graphics. */
    for (uint32_t i = 0; i < count; ++i) {
        VkQueueFlags f = families[i].queueFlags;
        if ((f & VK_QUEUE_TRANSFER_BIT) && !(f & VK_QUEUE_GRAPHICS_BIT) &&
            !(f & VK_QUEUE_COMPUTE_BIT)) {
            d->transfer_family = i;
            d->transfer_dedicated = true;
            break;
        }
    }
    if (d->transfer_family == INVALID_FAMILY) {
        for (uint32_t i = 0; i < count; ++i) {
            VkQueueFlags f = families[i].queueFlags;
            if ((f & VK_QUEUE_TRANSFER_BIT) && !(f & VK_QUEUE_GRAPHICS_BIT)) {
                d->transfer_family = i;
                d->transfer_dedicated = true;
                break;
            }
        }
    }
    if (d->transfer_family == INVALID_FAMILY) {
        d->transfer_family = d->graphics_family;
        d->transfer_dedicated = false;
    }

    free(families);

    if (d->graphics_family == INVALID_FAMILY) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "no graphics and compute queue family");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    return OPTICS_GFX_OK;
}

/* ------------------------------------------------------------------ */
/*  Logical device                                                    */
/* ------------------------------------------------------------------ */

static optics_gfx_result append_device_extension(const char **extensions, uint32_t *count,
                                                 const char *extension) {
    for (uint32_t i = 0; i < *count; ++i) {
        if (strcmp(extensions[i], extension) == 0)
            return OPTICS_GFX_OK;
    }
    if (*count >= MAX_EXT) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "too many device extensions");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    extensions[(*count)++] = extension;
    return OPTICS_GFX_OK;
}

#ifdef OPTICS_GFX_HAVE_DMABUF
static optics_gfx_result append_feature_extensions(const char **extensions, uint32_t *count,
                                                   optics_gfx_device_feature_flags features) {
    if ((features &
         (OPTICS_GFX_DEVICE_FEATURE_DMABUF | OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE)) != 0) {
        for (uint32_t i = 0; i < (uint32_t)(sizeof(dmabuf_feature_extensions) /
                                            sizeof(dmabuf_feature_extensions[0]));
             ++i) {
            optics_gfx_result r =
                append_device_extension(extensions, count, dmabuf_feature_extensions[i]);
            if (r != OPTICS_GFX_OK)
                return r;
        }
    }
    if ((features & OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE) != 0)
        return append_device_extension(extensions, count,
                                       VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
    return OPTICS_GFX_OK;
}
#else
static optics_gfx_result append_feature_extensions(const char **extensions, uint32_t *count,
                                                   optics_gfx_device_feature_flags features) {
    /* No semantic feature maps to a device extension on this host. */
    (void)extensions;
    (void)count;
    (void)features;
    return OPTICS_GFX_OK;
}
#endif /* OPTICS_GFX_HAVE_DMABUF */

static optics_gfx_result create_logical_device(optics_gfx_device *d,
                                               const optics_gfx_device_desc *desc,
                                               const optics_gfx_device_features_desc *features) {
    /* Device extensions: caller-required plus optional extensions the
     * library consumes itself when the driver advertises them (e.g.
     * VK_EXT_memory_budget). Vulkan 1.3 features (sync2, dynamic
     * rendering, timeline semaphores, buffer device address, descriptor
     * indexing) come from the feature chain. */
    const char *device_exts[MAX_EXT];
    uint32_t device_ext_count = 0;
    for (uint32_t i = 0; i < desc->required_device_extension_count; ++i) {
        optics_gfx_result r = append_device_extension(device_exts, &device_ext_count,
                                                      desc->required_device_extensions[i]);
        if (r != OPTICS_GFX_OK)
            return r;
    }
    if (desc->presentation != OPTICS_GFX_NATIVE_SURFACE_NONE) {
        optics_gfx_result r = append_device_extension(device_exts, &device_ext_count,
                                                      VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        if (r != OPTICS_GFX_OK)
            return r;
    }

    /* Enumerate what the physical device advertises: validates the
     * caller-required list and gates the optional extensions below. */
    uint32_t avail = 0;
    VkExtensionProperties *available = nullptr;
    VkResult er =
        vkEnumerateDeviceExtensionProperties(d->physical_device, nullptr, &avail, nullptr);
    if (er != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                           "vkEnumerateDeviceExtensionProperties failed", er);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    if (avail > 0) {
        available = calloc(avail, sizeof(*available));
        if (!available)
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        er = vkEnumerateDeviceExtensionProperties(d->physical_device, nullptr, &avail, available);
        if (er != VK_SUCCESS) {
            free(available);
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                               "vkEnumerateDeviceExtensionProperties failed", er);
            return OPTICS_GFX_ERROR_BACKEND_FAILURE;
        }
    }

    optics_gfx_device_feature_flags enabled_semantic = features ? features->required : 0;
    optics_gfx_device_feature_flags optional =
        features ? features->optional & OPTICS_GFX_DEVICE_FEATURE_KNOWN_MASK : 0;
    for (optics_gfx_device_feature_flags bit = UINT64_C(1);
         bit <= OPTICS_GFX_DEVICE_FEATURE_HIGH_PRIORITY_QUEUE; bit <<= 1) {
        if ((optional & bit) != 0 && feature_bundle_supported(available, avail, bit))
            enabled_semantic |= bit;
    }
    optics_gfx_result feature_result =
        append_feature_extensions(device_exts, &device_ext_count, enabled_semantic);
    if (feature_result != OPTICS_GFX_OK) {
        free(available);
        return feature_result;
    }

    /* Validate that the physical device advertises every required ext. */
    for (uint32_t i = 0; i < device_ext_count; ++i) {
        if (!available || !has_extension(available, avail, device_exts[i])) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                            "required device extension not supported");
            free(available);
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        }
    }

    /* Enable VK_EXT_memory_budget when advertised. Without this the
     * budget query in optics_gfx_device_memory_budget chains a struct whose
     * extension is not enabled, which the spec forbids. */
    if (available && has_extension(available, avail, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME)) {
        optics_gfx_result memory_budget_result = append_device_extension(
            device_exts, &device_ext_count, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
        if (memory_budget_result != OPTICS_GFX_OK) {
            free(available);
            return memory_budget_result;
        }
    }
    /* Incremental present depends on swapchain. Keep offscreen-only devices
     * unchanged and allow WSI without incremental-present support. */
    bool has_swapchain = false;
    for (uint32_t i = 0; i < device_ext_count; ++i) {
        if (strcmp(device_exts[i], VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0)
            has_swapchain = true;
    }
    if (has_swapchain &&
        has_extension(available, avail, VK_KHR_INCREMENTAL_PRESENT_EXTENSION_NAME)) {
        optics_gfx_result present_result = append_device_extension(
            device_exts, &device_ext_count, VK_KHR_INCREMENTAL_PRESENT_EXTENSION_NAME);
        if (present_result != OPTICS_GFX_OK) {
            free(available);
            return present_result;
        }
        d->has_incremental_present = true;
    }
    /* VK_EXT_hdr_metadata when advertised: enables vkSetHdrMetadataEXT for
     * HDR10 static metadata on HDR swapchains (ADR-0069). It requires
     * VK_KHR_swapchain (VUID-vkCreateDevice-ppEnabledExtensionNames-01387), so
     * like incremental present it is a WSI-only extension. */
    if (has_swapchain && available &&
        has_extension(available, avail, VK_EXT_HDR_METADATA_EXTENSION_NAME)) {
        optics_gfx_result hdr_result = append_device_extension(device_exts, &device_ext_count,
                                                               VK_EXT_HDR_METADATA_EXTENSION_NAME);
        if (hdr_result != OPTICS_GFX_OK) {
            free(available);
            return hdr_result;
        }
        d->has_hdr_metadata = true;
    }
    /* VK_KHR_global_priority or VK_EXT_global_priority when requested and advertised:
     * enables tiered REALTIME -> HIGH -> MEDIUM negotiation on the graphics queue so
     * GPU hardware schedulers preempt background workloads for compositor/UI frames. */
    const bool want_high_priority =
        (enabled_semantic & OPTICS_GFX_DEVICE_FEATURE_HIGH_PRIORITY_QUEUE) != 0;
    const bool require_high_priority =
        features && (features->required & OPTICS_GFX_DEVICE_FEATURE_HIGH_PRIORITY_QUEUE) != 0;
    bool has_global_priority = false;
    const char *global_priority_ext = nullptr;
    if (want_high_priority) {
        if (available && has_extension(available, avail, VK_KHR_GLOBAL_PRIORITY_EXTENSION_NAME)) {
            global_priority_ext = VK_KHR_GLOBAL_PRIORITY_EXTENSION_NAME;
        } else if (available &&
                   has_extension(available, avail, VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME)) {
            global_priority_ext = VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME;
        }
        if (global_priority_ext) {
            optics_gfx_result gp_res =
                append_device_extension(device_exts, &device_ext_count, global_priority_ext);
            if (gp_res == OPTICS_GFX_OK) {
                has_global_priority = true;
            }
        }
        if (require_high_priority && !has_global_priority) {
            free(available);
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                            "required HIGH_PRIORITY_QUEUE feature unsupported by physical device");
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        }
    }
    free(available);
    (void)required_device_ext_baseline;

#ifdef OPTICS_GFX_HAVE_DMABUF
    for (uint32_t i = 0; i < device_ext_count; ++i) {
        if (strcmp(device_exts[i], VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME) == 0) {
            d->has_external_memory_fd = true;
        } else if (strcmp(device_exts[i], VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME) == 0) {
            d->has_external_memory_dma_buf = true;
        } else if (strcmp(device_exts[i], VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME) == 0) {
            d->has_image_drm_format_modifier = true;
        } else if (strcmp(device_exts[i], VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME) == 0) {
            d->has_external_semaphore_fd = true;
        } else if (strcmp(device_exts[i], VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME) == 0) {
            d->has_queue_family_foreign = true;
        }
    }
#endif
    d->enabled_features = enabled_semantic;
#ifdef OPTICS_GFX_HAVE_DMABUF
    if (d->has_external_memory_fd && d->has_external_memory_dma_buf &&
        d->has_image_drm_format_modifier && d->has_queue_family_foreign) {
        d->enabled_features |= OPTICS_GFX_DEVICE_FEATURE_DMABUF;
        if (d->has_external_semaphore_fd)
            d->enabled_features |= OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE;
    }
#endif

    /* Feature chain: enable Vulkan 1.3 features we rely on globally. */
    VkPhysicalDeviceVulkan13Features feat13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .dynamicRendering = VK_TRUE,
        .synchronization2 = VK_TRUE,
        /* Slang emits DemoteToHelperInvocation for fragment discard. */
        .shaderDemoteToHelperInvocation = VK_TRUE,
    };
    VkPhysicalDeviceVulkan12Features feat12 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .pNext = &feat13,
        .timelineSemaphore = VK_TRUE,
        .bufferDeviceAddress = VK_TRUE,
        .descriptorIndexing = VK_TRUE,
        .descriptorBindingPartiallyBound = VK_TRUE,
        .descriptorBindingVariableDescriptorCount = VK_TRUE,
        .descriptorBindingSampledImageUpdateAfterBind = VK_TRUE,
        .descriptorBindingStorageImageUpdateAfterBind = VK_TRUE,
        .descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE,
        .descriptorBindingUpdateUnusedWhilePending = VK_TRUE,
        .runtimeDescriptorArray = VK_TRUE,
        .shaderSampledImageArrayNonUniformIndexing = VK_TRUE,
        .shaderStorageImageArrayNonUniformIndexing = VK_TRUE,
        .shaderStorageBufferArrayNonUniformIndexing = VK_TRUE,
        .hostQueryReset = VK_TRUE,
    };
    /* shaderDrawParameters: Slang lowers SV_VertexID to
     * gl_VertexIndex - gl_BaseVertex (D3D semantics), so every vertex shader
     * that reads it, the canvas's own included, declares DrawParameters
     * (VUID-VkShaderModuleCreateInfo-pCode-08740). */
    VkPhysicalDeviceVulkan11Features feat11 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,
        .pNext = &feat12,
        .shaderDrawParameters = VK_TRUE,
    };
    VkPhysicalDeviceFeatures2 feat2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
        .pNext = &feat11,
        .features = {},
    };

    VkPhysicalDeviceFeatures core_features;
    if (!required_device_features_supported(d->physical_device, &core_features)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "physical device missing required Vulkan 1.3 features "
                        "(dynamicRendering, sync2, timelineSemaphore, bufferDeviceAddress, "
                        "bindless descriptor indexing, hostQueryReset, shaderDrawParameters, "
                        "shaderDemoteToHelperInvocation)");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }

    /* Optional core feature used by POINT_LIST consumers. Enabling every
     * supported device lets procedural-particle pipelines use gl_PointSize
     * above 1 without making large points a baseline requirement for gfx. */
    feat2.features.largePoints = core_features.largePoints;
    d->large_points_enabled = core_features.largePoints;
    feat2.features.samplerAnisotropy = core_features.samplerAnisotropy;
    d->sampler_anisotropy_enabled = core_features.samplerAnisotropy;

    /* Queue create infos: graphics; transfer iff dedicated. */
    float prio = 1.0f;
    VkDeviceQueueGlobalPriorityCreateInfoKHR global_prio_ci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO_KHR,
        .globalPriority = VK_QUEUE_GLOBAL_PRIORITY_REALTIME_KHR,
    };
    VkDeviceQueueCreateInfo qcis[2] = {
        {
            .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
            .pNext = has_global_priority ? &global_prio_ci : nullptr,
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
        .pNext = &feat2,
        .queueCreateInfoCount = qci_count,
        .pQueueCreateInfos = qcis,
        .enabledExtensionCount = device_ext_count,
        .ppEnabledExtensionNames = device_exts,
    };

    /* Tiered negotiation: REALTIME -> HIGH -> MEDIUM. Never report a priority
     * that vkCreateDevice did not actually grant. */
    optics_gfx_queue_global_priority granted_priority = OPTICS_GFX_QUEUE_GLOBAL_PRIORITY_MEDIUM;
    VkResult vr = VK_ERROR_UNKNOWN;
    if (has_global_priority) {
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
        if (vr != VK_SUCCESS && !require_high_priority &&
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
    if (d->has_external_semaphore_fd)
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
    optics_gfx_device_feature_flags required_features = features ? features->required : 0;
    r = pick_physical_device(d, desc, drm_node, required_features);
    if (r != OPTICS_GFX_OK)
        return r;
    r = pick_queue_families(d);
    if (r != OPTICS_GFX_OK)
        return r;
    /* Reject hosts that can't satisfy the library's push-constant
     * budget before we waste time creating the logical device. */
    if (d->props.limits.maxPushConstantsSize < OPTICS_GFX_DEVICE_REQUIRED_PUSH_BYTES) {
        OPTICS_GFX_FAIL(
            OPTICS_GFX_ERROR_UNSUPPORTED,
            "device.limits.maxPushConstantsSize below OPTICS_GFX_DEVICE_REQUIRED_PUSH_BYTES");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    return create_logical_device(d, desc, features);
}
