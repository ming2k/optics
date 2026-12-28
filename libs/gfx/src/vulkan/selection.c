/* Qualify each physical device before applying any preference. */
#include "selection.h"
#include "../canvas/shaders/canvas_tile_size.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A device or extension list may grow between the count and data queries.
 * Never rank a partial list, even if the driver keeps changing it. */
#define ENUMERATION_ATTEMPTS 3u

typedef struct candidate {
    VkPhysicalDevice handle;
    VkPhysicalDeviceProperties properties;
    VkPhysicalDeviceDescriptorIndexingProperties indexing;
    uint32_t max_per_set;
    uint32_t capacities[OPTICS_GFX_BINDLESS_BINDINGS];
    uint32_t guaranteed[OPTICS_GFX_BINDLESS_BINDINGS];
    optics_gfx_drm_device_identity drm;
    uint32_t graphics;
    uint32_t transfer;
    uint32_t timestamp_bits;
    optics_gfx_vk_device_plan plan;
} candidate;

typedef struct diagnostics {
    optics_gfx_device *device;
    const char *name;
    bool identity_matched;
    bool rejected;
    char reason[512];
} diagnostics;

/* Keep rejections local. A successful selection must leave the caller's
 * previous thread-local error intact, even if the first GPU was unsuitable. */
static void reject(diagnostics *log, const char *fmt, ...) {
    char reason[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(reason, sizeof reason, fmt, args);
    va_end(args);
    optics_gfx_device_log(log->device, OPTICS_GFX_LOG_DEBUG, "vulkan-selection", "%s rejected: %s",
                          log->name, reason);
    if (!log->rejected)
        snprintf(log->reason, sizeof log->reason, "%.128s: %.380s", log->name, reason);
    log->rejected = true;
}

static void link_features(optics_gfx_vk_device_plan *p) {
    p->core.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    p->core.pNext = &p->v11;
    p->v11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    p->v11.pNext = &p->v12;
    p->v12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    p->v12.pNext = &p->v13;
    p->v13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
}

static void check_features(candidate *c, diagnostics *log) {
    optics_gfx_vk_device_plan have = {};
    link_features(&have);
    vkGetPhysicalDeviceFeatures2(c->handle, &have.core);

    /* Use the same member for the physical-device test, diagnostic and
     * logical-device request. Never enable the driver's entire feature set. */
#define REQUIRE(group, field)                                                                      \
    do {                                                                                           \
        if (!have.group.field)                                                                     \
            reject(log, "missing feature " #field);                                                \
        c->plan.group.field = VK_TRUE;                                                             \
    } while (0)
    /* Built-in shaders index the four arrays with dynamically uniform handles.
     * The non-uniform bits below cover custom shaders using divergent handles. */
    REQUIRE(core.features, shaderSampledImageArrayDynamicIndexing);
    REQUIRE(core.features, shaderStorageImageArrayDynamicIndexing);
    REQUIRE(core.features, shaderStorageBufferArrayDynamicIndexing);
    REQUIRE(v11, shaderDrawParameters);
    REQUIRE(v12, timelineSemaphore);
    REQUIRE(v12, bufferDeviceAddress);
    REQUIRE(v12, hostQueryReset);
    REQUIRE(v12, descriptorIndexing);
    REQUIRE(v12, descriptorBindingPartiallyBound);
    REQUIRE(v12, descriptorBindingSampledImageUpdateAfterBind);
    REQUIRE(v12, descriptorBindingStorageImageUpdateAfterBind);
    REQUIRE(v12, descriptorBindingStorageBufferUpdateAfterBind);
    REQUIRE(v12, descriptorBindingUpdateUnusedWhilePending);
    REQUIRE(v12, runtimeDescriptorArray);
    REQUIRE(v12, shaderSampledImageArrayNonUniformIndexing);
    REQUIRE(v12, shaderStorageImageArrayNonUniformIndexing);
    REQUIRE(v12, shaderStorageBufferArrayNonUniformIndexing);
    REQUIRE(v13, dynamicRendering);
    REQUIRE(v13, synchronization2);
    REQUIRE(v13, shaderDemoteToHelperInvocation);
#undef REQUIRE

    c->plan.core.features.largePoints = have.core.features.largePoints;
    c->plan.core.features.samplerAnisotropy = have.core.features.samplerAnisotropy;
}

static void check_limits(const VkPhysicalDeviceLimits *limits, diagnostics *log) {
    /* Offset scan is one workgroup along X. Raster and effects use 16x16. */
    static_assert(OPTICS_GFX_TILE_SCAN_WIDTH >= OPTICS_GFX_TILE_SIZE * OPTICS_GFX_TILE_SIZE,
                  "check both scan and raster invocation counts");
#define REQUIRE_LIMIT(field, minimum)                                                              \
    do {                                                                                           \
        if (limits->field < (minimum))                                                             \
            reject(log, #field "=%u, need >= %u", limits->field, (unsigned)(minimum));             \
    } while (0)
    REQUIRE_LIMIT(maxPushConstantsSize, OPTICS_GFX_DEVICE_REQUIRED_PUSH_BYTES);
    REQUIRE_LIMIT(maxComputeWorkGroupInvocations, OPTICS_GFX_TILE_SCAN_WIDTH);
    REQUIRE_LIMIT(maxComputeWorkGroupSize[0], OPTICS_GFX_TILE_SCAN_WIDTH);
    REQUIRE_LIMIT(maxComputeWorkGroupSize[1], OPTICS_GFX_TILE_SIZE);
#undef REQUIRE_LIMIT
}

static uint32_t binding_capacity(uint32_t desired, uint32_t stage, uint32_t set) {
    const uint32_t limit = stage < set ? stage : set;
    return desired < limit ? desired : limit;
}

/* Reserve one slot per binding, then divide the remaining budget in proportion
 * to the unfilled requests. A stage excludes standalone samplers and counts
 * our one color attachment instead. The descriptor pool counts every slot. */
static bool fit_bindings(uint32_t *caps, uint32_t limit, bool stage) {
    uint32_t demand = 0;
    for (uint32_t i = 0; i < OPTICS_GFX_BINDLESS_BINDINGS; ++i) {
        if (!stage || i != OPTICS_GFX_BINDLESS_BINDING_SAMPLER)
            demand += caps[i] - 1;
    }
    if (limit < OPTICS_GFX_BINDLESS_BINDINGS)
        return false;
    const uint32_t extra = limit - OPTICS_GFX_BINDLESS_BINDINGS;
    if (demand <= extra)
        return true;
    for (uint32_t i = 0; i < OPTICS_GFX_BINDLESS_BINDINGS; ++i) {
        if (!stage || i != OPTICS_GFX_BINDLESS_BINDING_SAMPLER)
            caps[i] = 1u + (uint32_t)((uint64_t)(caps[i] - 1) * extra / demand);
    }
    return true;
}

static void plan_bindless(candidate *c, diagnostics *log) {
    const VkPhysicalDeviceDescriptorIndexingProperties *p = &c->indexing;
    uint32_t *caps = c->capacities;
    caps[OPTICS_GFX_BINDLESS_BINDING_SAMPLED_IMAGE] =
        binding_capacity(16384, p->maxPerStageDescriptorUpdateAfterBindSampledImages,
                         p->maxDescriptorSetUpdateAfterBindSampledImages);
    caps[OPTICS_GFX_BINDLESS_BINDING_STORAGE_IMAGE] =
        binding_capacity(4096, p->maxPerStageDescriptorUpdateAfterBindStorageImages,
                         p->maxDescriptorSetUpdateAfterBindStorageImages);
    caps[OPTICS_GFX_BINDLESS_BINDING_SAMPLER] =
        binding_capacity(256, p->maxPerStageDescriptorUpdateAfterBindSamplers,
                         p->maxDescriptorSetUpdateAfterBindSamplers);
    caps[OPTICS_GFX_BINDLESS_BINDING_STORAGE_BUFFER] =
        binding_capacity(4096, p->maxPerStageDescriptorUpdateAfterBindStorageBuffers,
                         p->maxDescriptorSetUpdateAfterBindStorageBuffers);
    for (uint32_t i = 0; i < OPTICS_GFX_BINDLESS_BINDINGS; ++i) {
        if (!caps[i]) {
            reject(log, "bindless binding %u has zero update-after-bind capacity", i);
            return;
        }
    }
    if (!fit_bindings(caps, p->maxPerStageUpdateAfterBindResources, true))
        reject(log, "maxPerStageUpdateAfterBindResources=%u",
               p->maxPerStageUpdateAfterBindResources);
    if (!fit_bindings(caps, p->maxUpdateAfterBindDescriptorsInAllPools, false))
        reject(log, "maxUpdateAfterBindDescriptorsInAllPools=%u",
               p->maxUpdateAfterBindDescriptorsInAllPools);
    /* maxPerSetDescriptors is a guarantee. Once we have a logical device we
     * can ask whether the driver accepts our specific, larger layout. */
    memcpy(c->guaranteed, caps, sizeof c->guaranteed);
    if (!fit_bindings(c->guaranteed, c->max_per_set, false))
        reject(log, "maxPerSetDescriptors=%u", c->max_per_set);
}

static optics_gfx_result check_queues(candidate *c, diagnostics *log) {
    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(c->handle, &count, nullptr);
    VkQueueFamilyProperties *queues = nullptr;
    if (count) {
        queues = calloc(count, sizeof(*queues));
        if (!queues) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY, "queue family properties");
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        }
        vkGetPhysicalDeviceQueueFamilyProperties(c->handle, &count, queues);
    }

    const VkQueueFlags required = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
    uint32_t graphics = UINT32_MAX, transfer = UINT32_MAX, compute = UINT32_MAX;
    for (uint32_t i = 0; i < count; ++i) {
        VkQueueFlags flags = queues[i].queueFlags;
        if (!queues[i].queueCount)
            continue;
        if ((flags & required) == required && graphics == UINT32_MAX) {
            graphics = i;
            c->timestamp_bits = queues[i].timestampValidBits;
        }
        if ((flags & VK_QUEUE_TRANSFER_BIT) && !(flags & VK_QUEUE_GRAPHICS_BIT)) {
            if (!(flags & VK_QUEUE_COMPUTE_BIT)) {
                if (transfer == UINT32_MAX)
                    transfer = i;
            } else if (compute == UINT32_MAX) {
                compute = i;
            }
        }
    }
    free(queues);
    if (graphics == UINT32_MAX)
        reject(log, "no queue family supports both graphics and compute");
    c->graphics = graphics;
    c->transfer = transfer != UINT32_MAX ? transfer : (compute != UINT32_MAX ? compute : graphics);
    return OPTICS_GFX_OK;
}

typedef struct extensions {
    VkExtensionProperties *items;
    uint32_t count;
} extensions;

static bool advertised(const extensions *available, const char *name) {
    for (uint32_t i = 0; i < available->count; ++i)
        if (strcmp(available->items[i].extensionName, name) == 0)
            return true;
    return false;
}

static bool enabled(const optics_gfx_vk_device_plan *plan, const char *name) {
    for (uint32_t i = 0; i < plan->extension_count; ++i)
        if (strcmp(plan->extensions[i], name) == 0)
            return true;
    return false;
}

static bool append(optics_gfx_vk_device_plan *plan, const char *name) {
    if (enabled(plan, name))
        return true;
    if (plan->extension_count == sizeof plan->extensions / sizeof plan->extensions[0])
        return false;
    plan->extensions[plan->extension_count++] = name;
    return true;
}

static optics_gfx_result plan_extensions(optics_gfx_vk_device_plan *plan,
                                         const optics_gfx_vk_request *request,
                                         const extensions *available, diagnostics *log) {
    const optics_gfx_device_desc *desc = request->desc;
    const optics_gfx_device_features_desc *features = request->features;
    optics_gfx_device_feature_flags required = features ? features->required : 0;
    optics_gfx_device_feature_flags wanted = required | (features ? features->optional : 0);
    for (uint32_t i = 0; i < desc->required_device_extension_count; ++i)
        if (!append(plan, desc->required_device_extensions[i]))
            goto overflow;
    if (plan->extension_count > OPTICS_GFX_VK_CALLER_EXTENSIONS)
        goto overflow;
    if (desc->presentation != OPTICS_GFX_NATIVE_SURFACE_NONE &&
        !append(plan, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
        goto overflow;

    const optics_gfx_device_feature_flags dma = OPTICS_GFX_DEVICE_FEATURE_DMABUF;
    const optics_gfx_device_feature_flags sync = OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE;
#ifdef OPTICS_GFX_HAVE_DMABUF
    if (wanted & (dma | sync)) {
        static const char *const bundle[] = {
            VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
            VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME,
            VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME,
            VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME,
        };
        bool complete = true;
        for (size_t i = 0; i < sizeof bundle / sizeof bundle[0]; ++i)
            complete &= advertised(available, bundle[i]);
        bool semaphore = advertised(available, VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
        bool enable_sync = (required & sync) || ((wanted & sync) && complete && semaphore);
        bool enable_dma = (required & dma) || ((wanted & dma) && complete);
        if (enable_dma || enable_sync) {
            for (size_t i = 0; i < sizeof bundle / sizeof bundle[0]; ++i)
                if (!append(plan, bundle[i]))
                    goto overflow;
            plan->enabled_features |= dma;
            if (enable_sync) {
                if (!append(plan, VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME))
                    goto overflow;
                plan->enabled_features |= sync;
            }
        }
    }
#else
    if (required & (dma | sync))
        reject(log, "dma-buf support is unavailable in this build");
#endif
    if (wanted & OPTICS_GFX_DEVICE_FEATURE_HIGH_PRIORITY_QUEUE) {
        const char *name = nullptr;
        if (advertised(available, VK_KHR_GLOBAL_PRIORITY_EXTENSION_NAME))
            name = VK_KHR_GLOBAL_PRIORITY_EXTENSION_NAME;
        else if (advertised(available, VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME))
            name = VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME;
        if (name) {
            if (!append(plan, name))
                goto overflow;
            plan->priority = (required & OPTICS_GFX_DEVICE_FEATURE_HIGH_PRIORITY_QUEUE)
                                 ? OPTICS_GFX_VK_PRIORITY_REQUIRED
                                 : OPTICS_GFX_VK_PRIORITY_OPTIONAL;
        } else if (required & OPTICS_GFX_DEVICE_FEATURE_HIGH_PRIORITY_QUEUE) {
            reject(log, "missing VK_KHR_global_priority or VK_EXT_global_priority");
        }
    }

    for (uint32_t i = 0; i < plan->extension_count; ++i)
        if (!advertised(available, plan->extensions[i]))
            reject(log, "missing device extension %s", plan->extensions[i]);

    if (advertised(available, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) &&
        !append(plan, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME))
        goto overflow;
    if (enabled(plan, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
        if (advertised(available, VK_KHR_INCREMENTAL_PRESENT_EXTENSION_NAME) &&
            !append(plan, VK_KHR_INCREMENTAL_PRESENT_EXTENSION_NAME))
            goto overflow;
        if (advertised(available, VK_EXT_HDR_METADATA_EXTENSION_NAME) &&
            !append(plan, VK_EXT_HDR_METADATA_EXTENSION_NAME))
            goto overflow;
    }
    return OPTICS_GFX_OK;

overflow:
    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "too many device extensions");
    return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
}

static bool query_identity(candidate *c, const extensions *available,
                           const optics_gfx_device_drm_node_desc *node) {
    VkPhysicalDeviceDrmPropertiesEXT drm = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRM_PROPERTIES_EXT,
    };
    bool has_drm = advertised(available, VK_EXT_PHYSICAL_DEVICE_DRM_EXTENSION_NAME);
    c->indexing.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES;
    VkPhysicalDeviceMaintenance3Properties layout = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES,
        .pNext = &c->indexing,
    };
    drm.pNext = &layout;
    VkPhysicalDeviceProperties2 props = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
        .pNext = has_drm ? (void *)&drm : (void *)&layout,
    };
    vkGetPhysicalDeviceProperties2(c->handle, &props);
    c->max_per_set = layout.maxPerSetDescriptors;
    if (drm.hasPrimary && drm.primaryMajor >= 0 && drm.primaryMajor <= UINT32_MAX &&
        drm.primaryMinor >= 0 && drm.primaryMinor <= UINT32_MAX) {
        c->drm.has_primary = true;
        c->drm.primary.major = (uint32_t)drm.primaryMajor;
        c->drm.primary.minor = (uint32_t)drm.primaryMinor;
    }
    if (drm.hasRender && drm.renderMajor >= 0 && drm.renderMajor <= UINT32_MAX &&
        drm.renderMinor >= 0 && drm.renderMinor <= UINT32_MAX) {
        c->drm.has_render = true;
        c->drm.render.major = (uint32_t)drm.renderMajor;
        c->drm.render.minor = (uint32_t)drm.renderMinor;
    }
    return !node ||
           (c->drm.has_primary && c->drm.primary.major == node->drm_major &&
            c->drm.primary.minor == node->drm_minor) ||
           (c->drm.has_render && c->drm.render.major == node->drm_major &&
            c->drm.render.minor == node->drm_minor);
}

static optics_gfx_result qualify(candidate *c, const optics_gfx_vk_request *request,
                                 diagnostics *log) {
    vkGetPhysicalDeviceProperties(c->handle, &c->properties);
    log->name = c->properties.deviceName;
    uint32_t version = c->properties.apiVersion;
    if (version < VK_API_VERSION_1_3) {
        reject(log, "Vulkan %u.%u, need >= 1.3", VK_API_VERSION_MAJOR(version),
               VK_API_VERSION_MINOR(version));
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }

    extensions available = {};
    VkResult vr = VK_INCOMPLETE;
    for (unsigned i = 0; i < ENUMERATION_ATTEMPTS && vr == VK_INCOMPLETE; ++i) {
        free(available.items);
        available.items = nullptr;
        vr = vkEnumerateDeviceExtensionProperties(c->handle, nullptr, &available.count, nullptr);
        if (vr != VK_SUCCESS || !available.count)
            break;
        available.items = calloc(available.count, sizeof(*available.items));
        if (!available.items) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY, "device extension properties");
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        }
        vr = vkEnumerateDeviceExtensionProperties(c->handle, nullptr, &available.count,
                                                  available.items);
    }
    if (vr != VK_SUCCESS) {
        free(available.items);
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                           "vkEnumerateDeviceExtensionProperties failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }

    const optics_gfx_device_drm_node_desc *node = request->drm_node;
    if (!query_identity(c, &available, node)) {
        free(available.items);
        reject(log, "does not expose DRM node %u:%u", node->drm_major, node->drm_minor);
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    log->identity_matched = true;
    optics_gfx_result result = plan_extensions(&c->plan, request, &available, log);
    free(available.items);
    if (result != OPTICS_GFX_OK)
        return result;

    check_limits(&c->properties.limits, log);
    check_features(c, log);
    plan_bindless(c, log);
    result = check_queues(c, log);
    if (result != OPTICS_GFX_OK)
        return result;
    return log->rejected ? OPTICS_GFX_ERROR_UNSUPPORTED : OPTICS_GFX_OK;
}

static int score_device(VkPhysicalDeviceType type, bool prefer_integrated) {
    switch (type) {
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

static void publish(optics_gfx_device *d, const candidate *best, optics_gfx_vk_device_plan *plan) {
    *plan = best->plan;
    link_features(plan);
    d->physical_device = best->handle;
    d->drm_identity = best->drm;
    d->props = best->properties;
    for (uint32_t i = 0; i < OPTICS_GFX_BINDLESS_BINDINGS; ++i) {
        d->bindless.pools[i].capacity = best->capacities[i];
        d->bindless.pools[i].guaranteed = best->guaranteed[i];
    }
    vkGetPhysicalDeviceMemoryProperties(d->physical_device, &d->mem_props);
    d->vendor_id = d->props.vendorID;
    d->device_id = d->props.deviceID;
    d->is_nvidia = (d->props.vendorID == 0x10DE);
    d->is_amd = (d->props.vendorID == 0x1002 || d->props.vendorID == 0x1022);
    d->is_intel = (d->props.vendorID == 0x8086);
    d->is_apple = (d->props.vendorID == 0x106B);
    d->buffer_image_granularity = d->props.limits.bufferImageGranularity;

    d->graphics_family = best->graphics;
    d->graphics_queue_timestamp_valid_bits = best->timestamp_bits;
    d->transfer_family = best->transfer;
    d->transfer_dedicated = best->transfer != best->graphics;
    d->large_points_enabled = plan->core.features.largePoints;
    d->sampler_anisotropy_enabled = plan->core.features.samplerAnisotropy;
    d->has_incremental_present = enabled(plan, VK_KHR_INCREMENTAL_PRESENT_EXTENSION_NAME);
    d->has_hdr_metadata = enabled(plan, VK_EXT_HDR_METADATA_EXTENSION_NAME);
    plan->external_semaphore_fd = enabled(plan, VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
    d->enabled_features = plan->enabled_features;
}

optics_gfx_result optics_gfx_vk_select_device(optics_gfx_device *d,
                                              const optics_gfx_vk_request *request,
                                              optics_gfx_vk_device_plan *plan) {
    uint32_t count = 0;
    VkPhysicalDevice *devices = nullptr;
    VkResult vr = VK_INCOMPLETE;
    for (unsigned i = 0; i < ENUMERATION_ATTEMPTS && vr == VK_INCOMPLETE; ++i) {
        free(devices);
        devices = nullptr;
        vr = vkEnumeratePhysicalDevices(d->instance, &count, nullptr);
        if (vr != VK_SUCCESS || !count)
            break;
        devices = calloc(count, sizeof(*devices));
        if (!devices) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY, "physical device list");
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        }
        vr = vkEnumeratePhysicalDevices(d->instance, &count, devices);
    }
    if (vr != VK_SUCCESS) {
        free(devices);
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkEnumeratePhysicalDevices failed",
                           vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }

    const optics_gfx_device_drm_node_desc *node = request->drm_node;
    const char *pref = node ? nullptr : getenv("OPTICS_GFX_GPU_PREFERENCE");
    bool integrated = pref && (strcmp(pref, "integrated") == 0 || strcmp(pref, "low-power") == 0);
    int best_score = -1;
    candidate best = {};
    char failure[512] = {};
    bool matched = false;
    for (uint32_t i = 0; i < count; ++i) {
        candidate current = {.handle = devices[i]};
        diagnostics log = {.device = d};
        optics_gfx_result result = qualify(&current, request, &log);
        if (result == OPTICS_GFX_ERROR_UNSUPPORTED) {
            /* A nonmatching adapter must never obscure why the pinned GPU failed. */
            if (!failure[0] || (log.identity_matched && !matched)) {
                memcpy(failure, log.reason, sizeof failure);
                matched = log.identity_matched;
            }
            continue;
        }
        if (result != OPTICS_GFX_OK) {
            free(devices);
            return result;
        }
        int score = score_device(current.properties.deviceType, integrated);
        if (score > best_score) {
            best_score = score;
            best = current;
        }
    }
    free(devices);
    if (best_score < 0) {
        const char *reason = failure[0] ? failure : "no Vulkan devices found";
        if (node)
            OPTICS_GFX_FAILF(OPTICS_GFX_ERROR_UNSUPPORTED, "DRM node %u:%u: %s", node->drm_major,
                             node->drm_minor, reason);
        else
            OPTICS_GFX_FAILF(OPTICS_GFX_ERROR_UNSUPPORTED, "%s", reason);
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    publish(d, &best, plan);
    return OPTICS_GFX_OK;
}
