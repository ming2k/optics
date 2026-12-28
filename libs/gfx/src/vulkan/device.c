/* Device lifecycle, pipeline cache persistence and device queries. */
#include "device.h"
#include "bootstrap.h"
#include <optics/gfx/vulkan.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct optics_gfx_device_config {
    const optics_gfx_device_drm_node_desc *drm_node;
    const optics_gfx_device_features_desc *features;
    const optics_gfx_observe_opts *observe;
} optics_gfx_device_config;

static optics_gfx_result parse_device_extensions(const optics_gfx_device_desc *desc,
                                                 optics_gfx_device_config *config) {
    const struct {
        optics_gfx_struct_type type;
        const void *next;
    } *extension = desc->next;
    while (extension) {
        if (extension->type == OPTICS_GFX_TYPE_DEVICE_DRM_NODE_DESC) {
            if (config->drm_node) {
                OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                "duplicate device DRM-node extension");
                return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            }
            config->drm_node = (const void *)extension;
        } else if (extension->type == OPTICS_GFX_TYPE_DEVICE_FEATURES_DESC) {
            if (config->features) {
                OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                "duplicate device-features extension");
                return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            }
            config->features = (const void *)extension;
        } else if (extension->type == OPTICS_GFX_TYPE_OBSERVE_OPTS) {
            if (config->observe) {
                OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                "duplicate observe-opts extension");
                return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            }
            config->observe = (const void *)extension;
        }
        /* Unknown tagged extensions are ignored for forward compatibility,
         * matching the other public descriptor-chain parsers. */
        extension = extension->next;
    }
    if (config->features &&
        (config->features->required & ~OPTICS_GFX_DEVICE_FEATURE_KNOWN_MASK) != 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "unknown required semantic device feature");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    return OPTICS_GFX_OK;
}

static optics_gfx_result create_pipeline_cache(optics_gfx_device *d) {
    /* Pipeline cache — seeded from the consumer's storage if a
     * persistence hook was wired into optics_gfx_device_desc (Skia
     * PersistentCache model). With no hook the cache starts cold
     * and lives only for the device lifetime. The library never
     * touches the filesystem itself. */
    void *seed_data = nullptr;
    size_t seed_size = 0;
    if (d->pipeline_cache_load) {
        seed_data = d->pipeline_cache_load(d->pipeline_cache_userdata, &seed_size);
    }

    VkPipelineCacheCreateInfo pcci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,
        .initialDataSize = seed_size,
        .pInitialData = seed_data,
    };
    VkResult vr = vkCreatePipelineCache(d->device, &pcci, nullptr, &d->pipeline_cache);
    free(seed_data);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreatePipelineCache failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }

    return OPTICS_GFX_OK;
}

static void flush_pipeline_cache(optics_gfx_device *d) {
    if (!d->pipeline_cache_save || !d->pipeline_cache)
        return;

    optics_gfx_device_vk_pipeline_cache_lock(d);
    size_t size = 0;
    if (vkGetPipelineCacheData(d->device, d->pipeline_cache, &size, nullptr) != VK_SUCCESS) {
        optics_gfx_device_vk_pipeline_cache_unlock(d);
        return;
    }
    if (size == 0) {
        optics_gfx_device_vk_pipeline_cache_unlock(d);
        return;
    }
    void *buf = malloc(size);
    if (!buf) {
        optics_gfx_device_vk_pipeline_cache_unlock(d);
        return;
    }
    if (vkGetPipelineCacheData(d->device, d->pipeline_cache, &size, buf) != VK_SUCCESS) {
        optics_gfx_device_vk_pipeline_cache_unlock(d);
        free(buf);
        return;
    }
    optics_gfx_device_vk_pipeline_cache_unlock(d);
    d->pipeline_cache_save(d->pipeline_cache_userdata, buf, size);
    free(buf);
}

/* Common final teardown for both partially created and live devices. */
static void destroy_device(optics_gfx_device *d) {
    if (d->image_version_lock_initialized) {
        optics_gfx_platform_mutex_destroy(&d->image_version_lock);
        d->image_version_lock_initialized = false;
    }
    if (d->queue_lock_initialized) {
        optics_gfx_platform_mutex_destroy(&d->queue_lock);
        d->queue_lock_initialized = false;
    }
#ifdef OPTICS_GFX_HAVE_DMABUF
    if (d->dmabuf_acquire_pool_lock_initialized) {
        optics_gfx_platform_mutex_destroy(&d->dmabuf_acquire_pool_lock);
        d->dmabuf_acquire_pool_lock_initialized = false;
    }
#endif
    if (d->pipeline_cache)
        vkDestroyPipelineCache(d->device, d->pipeline_cache, nullptr);
    if (d->device)
        vkDestroyDevice(d->device, nullptr);
    if (d->debug_messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT destroy =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(
                d->instance, "vkDestroyDebugUtilsMessengerEXT");
        if (destroy)
            destroy(d->instance, d->debug_messenger, nullptr);
    }
    if (d->instance)
        vkDestroyInstance(d->instance, nullptr);
    free(d);
}

/* ------------------------------------------------------------------ */
/*  Public lifecycle                                                  */
/* ------------------------------------------------------------------ */

optics_gfx_result optics_gfx_device_create(const optics_gfx_device_desc *desc,
                                           optics_gfx_device **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!desc)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (desc->type != OPTICS_GFX_TYPE_DEVICE_DESC) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "desc->type != OPTICS_GFX_TYPE_DEVICE_DESC");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (!!desc->allocator.alloc != !!desc->allocator.free) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "allocator requires both alloc and free");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->headless && desc->presentation != OPTICS_GFX_NATIVE_SURFACE_NONE) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "headless device conflicts with native presentation surface");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->presentation == OPTICS_GFX_NATIVE_SURFACE_WEBGPU)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    if ((uint32_t)desc->presentation > (uint32_t)OPTICS_GFX_NATIVE_SURFACE_ANDROID) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "unknown presentation surface kind");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if ((desc->required_instance_extension_count && !desc->required_instance_extensions) ||
        (desc->required_device_extension_count && !desc->required_device_extensions)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "extension count requires a non-null name array");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    for (uint32_t i = 0; i < desc->required_instance_extension_count; ++i) {
        if (!desc->required_instance_extensions[i]) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "instance extension name is null");
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        }
    }
    for (uint32_t i = 0; i < desc->required_device_extension_count; ++i) {
        if (!desc->required_device_extensions[i]) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "device extension name is null");
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        }
    }
    optics_gfx_device_config config = {};
    optics_gfx_result r = parse_device_extensions(desc, &config);
    if (r != OPTICS_GFX_OK)
        return r;

    optics_gfx_device *d = calloc(1, sizeof(*d));
    if (!d) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY, "device alloc");
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    atomic_init(&d->ref_count, 1u);
    /* Zeroed by calloc, but the bindless sentinel is all-ones — the
     * lock-free fast path in optics_gfx_device_default_sampler_handle treats
     * anything else as a published handle. */
    atomic_init(&d->default_sampler_handle, OPTICS_GFX_BINDLESS_INVALID);
    d->allocator = desc->allocator;
    d->log = desc->log;
    d->log_user = desc->log_user;
    d->pipeline_cache_load = desc->pipeline_cache_load;
    d->pipeline_cache_save = desc->pipeline_cache_save;
    d->pipeline_cache_userdata = desc->pipeline_cache_userdata;
    d->frames_in_flight = desc->frames_in_flight ? desc->frames_in_flight : 2;
    d->headless = desc->headless;
    /* The ledger must exist before any counted resource can be created, so
     * it is initialised here rather than at the end of bringup (ADR-0129). */
    r = optics_gfx_observe_init(d, config.observe);
    if (r != OPTICS_GFX_OK)
        goto fail;

    /* The per-surface frame slot array is fixed at
     * OPTICS_GFX_MAX_FRAMES_IN_FLIGHT entries; values above are silently
     * clamped in optics_gfx_surface_create. Surface the clamp here so the
     * caller learns at device-bringup time, not later when a surface
     * ends up with fewer frames than requested. */
    if (desc->frames_in_flight > OPTICS_GFX_MAX_FRAMES_IN_FLIGHT) {
        d->frames_in_flight = OPTICS_GFX_MAX_FRAMES_IN_FLIGHT;
        if (d->log) {
            char buf[160];
            snprintf(buf, sizeof(buf),
                     "optics_gfx_device_create: desc->frames_in_flight=%u exceeds "
                     "OPTICS_GFX_MAX_FRAMES_IN_FLIGHT=%u; clamped (per-surface frame "
                     "slot array is fixed-size)",
                     desc->frames_in_flight, OPTICS_GFX_MAX_FRAMES_IN_FLIGHT);
            d->log(OPTICS_GFX_LOG_WARN, "optics_gfx_device_create", 0, "%s", buf, d->log_user);
        }
    }

    r = optics_gfx_vk_bootstrap(d, desc, config.drm_node, config.features);
    if (r != OPTICS_GFX_OK)
        goto fail;
    r = create_pipeline_cache(d);
    if (r != OPTICS_GFX_OK)
        goto fail;
    if (!optics_gfx_platform_mutex_init(&d->queue_lock)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BACKEND_FAILURE, "queue lock init failed");
        r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
        goto fail;
    }
    d->queue_lock_initialized = true;
    if (!optics_gfx_platform_mutex_init(&d->image_version_lock)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BACKEND_FAILURE, "image version lock init failed");
        r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
        goto fail;
    }
    d->image_version_lock_initialized = true;
#ifdef OPTICS_GFX_HAVE_DMABUF
    if (!optics_gfx_platform_mutex_init(&d->dmabuf_acquire_pool_lock)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                        "dma-buf acquire semaphore pool lock init failed");
        r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
        goto fail;
    }
    d->dmabuf_acquire_pool_lock_initialized = true;
#endif
    if (!optics_gfx_platform_mutex_init(&d->pipeline_cache_lock)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BACKEND_FAILURE, "pipeline cache lock init failed");
        r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
        goto fail;
    }
    d->pipeline_cache_lock_initialized = true;
    if (!optics_gfx_platform_mutex_init(&d->module_state_lock)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BACKEND_FAILURE, "module state lock init failed");
        r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
        goto fail;
    }
    d->module_state_lock_initialized = true;
    if (!optics_gfx_platform_mutex_init(&d->retire_lock)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BACKEND_FAILURE, "retire lock init failed");
        r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
        goto fail;
    }
    d->retire_lock_initialized = true;
    if (!optics_gfx_platform_mutex_init(&d->staging_lock)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BACKEND_FAILURE, "staging lock init failed");
        r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
        goto fail;
    }
    d->staging_lock_initialized = true;
    if (!optics_gfx_platform_mutex_init(&d->upload_lock)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BACKEND_FAILURE, "upload lock init failed");
        r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
        goto fail;
    }
    d->upload_lock_initialized = true;
    if (!optics_gfx_platform_mutex_init(&d->upload_pending_lock)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BACKEND_FAILURE, "upload pending lock init failed");
        r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
        goto fail;
    }
    d->upload_pending_lock_initialized = true;
    d->upload_pending_head = nullptr;
    atomic_init(&d->submit_serial, 0u);
    atomic_init(&d->labels_emitted, 0u);
    atomic_init(&d->completed_serial, 0u);
    d->retire_head = nullptr;
    d->retire_tail = &d->retire_head;
    r = optics_gfx_vk_allocator_init(d);
    if (r != OPTICS_GFX_OK)
        goto fail;
    r = optics_gfx_bindless_heap_init(d);
    if (r != OPTICS_GFX_OK)
        goto fail;

    if (d->log) {
        char buf[512];
        snprintf(buf, sizeof(buf),
                 "device created: %s (gfx q=%u, xfer q=%u%s, validation=%s, headless=%s, "
                 "Vulkan=%u.%u.%u, driver=0x%08x)",
                 d->props.deviceName, d->graphics_family, d->transfer_family,
                 d->transfer_dedicated ? " dedicated" : "", d->validation_enabled ? "on" : "off",
                 d->headless ? "yes" : "no", VK_API_VERSION_MAJOR(d->props.apiVersion),
                 VK_API_VERSION_MINOR(d->props.apiVersion),
                 VK_API_VERSION_PATCH(d->props.apiVersion), d->props.driverVersion);
        d->log(OPTICS_GFX_LOG_INFO, "gfx", 0, "%s", buf, d->log_user);
    }

    *out = d;
    return OPTICS_GFX_OK;

fail:
    /* Tear down partial state. */
    optics_gfx_observe_destroy(d);
#ifdef OPTICS_GFX_HAVE_DMABUF
    optics_gfx_dmabuf_acquire_semaphore_pool_destroy(d);
#endif
    optics_gfx_bindless_heap_destroy(d);
    optics_gfx_vk_allocator_destroy(d);
    if (d->upload_pending_lock_initialized) {
        optics_gfx_platform_mutex_destroy(&d->upload_pending_lock);
        d->upload_pending_lock_initialized = false;
    }
    if (d->upload_lock_initialized) {
        optics_gfx_platform_mutex_destroy(&d->upload_lock);
        d->upload_lock_initialized = false;
    }
    if (d->staging_lock_initialized) {
        optics_gfx_platform_mutex_destroy(&d->staging_lock);
        d->staging_lock_initialized = false;
    }
    if (d->retire_lock_initialized) {
        optics_gfx_platform_mutex_destroy(&d->retire_lock);
        d->retire_lock_initialized = false;
    }
    if (d->module_state_lock_initialized) {
        optics_gfx_platform_mutex_destroy(&d->module_state_lock);
        d->module_state_lock_initialized = false;
    }
    if (d->pipeline_cache_lock_initialized) {
        optics_gfx_platform_mutex_destroy(&d->pipeline_cache_lock);
        d->pipeline_cache_lock_initialized = false;
    }
    destroy_device(d);
    return r;
}

optics_gfx_device_feature_flags optics_gfx_device_enabled_features(const optics_gfx_device *d) {
    return d ? d->enabled_features : 0;
}

optics_gfx_queue_global_priority
optics_gfx_device_queue_global_priority(const optics_gfx_device *d) {
    return d ? d->queue_global_priority : OPTICS_GFX_QUEUE_GLOBAL_PRIORITY_MEDIUM;
}

optics_gfx_result optics_gfx_device_get_limits(const optics_gfx_device *d,
                                               optics_gfx_device_limits *out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = (optics_gfx_device_limits){};
    if (!d)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;

    const VkPhysicalDeviceLimits *l = &d->props.limits;
    out->max_image_dimension1d = l->maxImageDimension1D;
    out->max_image_dimension2d = l->maxImageDimension2D;
    out->max_image_dimension3d = l->maxImageDimension3D;
    out->max_color_attachments = l->maxColorAttachments;
    out->max_framebuffer_width = l->maxFramebufferWidth;
    out->max_framebuffer_height = l->maxFramebufferHeight;
    out->max_frames_in_flight = d->frames_in_flight;
    out->min_uniform_buffer_offset_alignment = l->minUniformBufferOffsetAlignment;
    out->min_storage_buffer_offset_alignment = l->minStorageBufferOffsetAlignment;
    out->buffer_image_granularity = l->bufferImageGranularity;
    out->timestamp_period_ns = d->props.limits.timestampPeriod;
    /* Queue-family timestamp support: 0 bits = timestamps unavailable on
     * the graphics queue (timestampValidBits lives on the QUEUE family,
     * not on device limits). */
    out->timestamp_valid_bits = d->graphics_queue_timestamp_valid_bits;
    return OPTICS_GFX_OK;
}

bool optics_gfx_device_get_drm_identity(const optics_gfx_device *d,
                                        optics_gfx_drm_device_identity *out_identity) {
    if (!out_identity)
        return false;
    *out_identity = (optics_gfx_drm_device_identity){};
    if (!d || (!d->drm_identity.has_primary && !d->drm_identity.has_render))
        return false;
    *out_identity = d->drm_identity;
    return true;
}

optics_gfx_device *optics_gfx_device_retain(optics_gfx_device *d) {
    if (d)
        atomic_fetch_add_explicit(&d->ref_count, 1u, memory_order_relaxed);
    return d;
}

void optics_gfx_device_release(optics_gfx_device *d) {
    if (!d)
        return;
    if (atomic_fetch_sub_explicit(&d->ref_count, 1u, memory_order_acq_rel) != 1u)
        return;

    /* A batch left open still has recorded-but-unsubmitted uploads and
     * checked-out staging buffers; flush it so resources created inside
     * it are complete before we tear down. */
    /* Final release owns the device exclusively. Collapse unbalanced
     * nested scopes so the single flush actually submits the batch. */
    if (d->upload_batch_open)
        d->upload_batch_depth = 1;
    (void)optics_gfx_uploads_flush(d);

    if (d->device)
        (void)optics_gfx_vk_wait_idle(d, nullptr);

    /* The device is idle: every deferred upload fence has signaled, so
     * draining returns the parked staging buffers to the cache and
     * destroys the remaining fences/pools/semaphores. Must run before
     * the staging pool and allocator teardown below. */
    optics_gfx_vk_upload_pending_drain(d);
    if (d->upload_pending_lock_initialized) {
        optics_gfx_platform_mutex_destroy(&d->upload_pending_lock);
        d->upload_pending_lock_initialized = false;
    }
    /* Per-module teardown before we destroy the VkDevice. The effect
     * module is torn down first because its transient images may
     * have been registered into the bindless heap and must be
     * released before the heap goes away. */
    if (d->effect_state_destroy)
        d->effect_state_destroy(d);
    if (d->canvas_state_destroy)
        d->canvas_state_destroy(d);
    if (d->module_state_lock_initialized) {
        optics_gfx_platform_mutex_destroy(&d->module_state_lock);
        d->module_state_lock_initialized = false;
    }

    optics_gfx_bindless_handle default_samp_h =
        atomic_load_explicit(&d->default_sampler_handle, memory_order_relaxed);
    if (default_samp_h != OPTICS_GFX_BINDLESS_INVALID) {
        optics_gfx_bindless_release(d, default_samp_h);
        atomic_store_explicit(&d->default_sampler_handle, OPTICS_GFX_BINDLESS_INVALID,
                              memory_order_relaxed);
    }
    if (d->default_sampler) {
        vkDestroySampler(d->device, d->default_sampler, nullptr);
        d->default_sampler = VK_NULL_HANDLE;
    }
#ifdef OPTICS_GFX_HAVE_DMABUF
    optics_gfx_dmabuf_acquire_semaphore_pool_destroy(d);
#endif
    /* The device is idle: every parked zombie is safe to destroy. This
     * must run before the bindless heap and allocator go away — zombie
     * teardown returns slots to the heap and memory to the allocator. */
    optics_gfx_device_drain_retire(d);
    if (d->retire_lock_initialized) {
        optics_gfx_platform_mutex_destroy(&d->retire_lock);
        d->retire_lock_initialized = false;
    }
    /* Idle staging entries still hold allocator memory: return it before
     * the allocator (and its leak warning) goes away. The device is idle,
     * and no thread can hold a checked-out entry once the refcount hit
     * zero, so no lock is needed here. */
    optics_gfx_vk_staging_pool_destroy(d);
    if (d->staging_lock_initialized) {
        optics_gfx_platform_mutex_destroy(&d->staging_lock);
        d->staging_lock_initialized = false;
    }
    /* flush above destroyed the batch's pool and returned its staging
     * buffers; only the lock remains. */
    if (d->upload_lock_initialized) {
        optics_gfx_platform_mutex_destroy(&d->upload_lock);
        d->upload_lock_initialized = false;
    }
    optics_gfx_bindless_heap_destroy(d);
    optics_gfx_vk_allocator_destroy(d);
    flush_pipeline_cache(d);
    if (d->pipeline_cache_lock_initialized) {
        optics_gfx_platform_mutex_destroy(&d->pipeline_cache_lock);
        d->pipeline_cache_lock_initialized = false;
    }
    /* ADR-0129 decision 3: drain reporting runs here — after the retire
     * queue has drained (so in-flight objects are not misreported as
     * leaked) and before vkDestroyDevice (after which the object names
     * injected through VK_EXT_debug_utils are unrecoverable). */
    optics_gfx_observe_report_emit(d, OPTICS_GFX_SCOPE_DEVICE);
    optics_gfx_observe_report_emit(d, OPTICS_GFX_SCOPE_CONTEXT);
    optics_gfx_observe_destroy(d);
    destroy_device(d);
}

void optics_gfx_device_memory_budget(const optics_gfx_device *d, optics_gfx_memory_budget *out) {
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    if (!d || !d->device)
        return;

    out->heap_count = d->mem_props.memoryHeapCount;
    if (out->heap_count > OPTICS_GFX_MAX_MEMORY_HEAPS)
        out->heap_count = OPTICS_GFX_MAX_MEMORY_HEAPS;

    for (uint32_t i = 0; i < out->heap_count; ++i) {
        out->heap_bytes_total[i] = d->mem_props.memoryHeaps[i].size;
    }

    out->has_budget_extension = d->mem_allocator.has_memory_budget;
    if (!d->mem_allocator.has_memory_budget)
        return;

    VkPhysicalDeviceMemoryBudgetPropertiesEXT budget_props = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT,
    };
    VkPhysicalDeviceMemoryProperties2 mem_props2 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2,
        .pNext = &budget_props,
    };
    vkGetPhysicalDeviceMemoryProperties2(d->physical_device, &mem_props2);

    for (uint32_t i = 0; i < out->heap_count && i < VK_MAX_MEMORY_HEAPS; ++i) {
        out->heap_bytes_used[i] = budget_props.heapUsage[i];
        out->heap_budget[i] = budget_props.heapBudget[i];
    }
}

/* ------------------------------------------------------------------ */
/*  Raw Vulkan accessors (vulkan.h)                                   */
/* ------------------------------------------------------------------ */

VkInstance optics_gfx_device_vk_instance(const optics_gfx_device *d) {
    return d ? d->instance : VK_NULL_HANDLE;
}
VkPhysicalDevice optics_gfx_device_vk_physical_device(const optics_gfx_device *d) {
    return d ? d->physical_device : VK_NULL_HANDLE;
}
VkDevice optics_gfx_device_vk_device(const optics_gfx_device *d) {
    return d ? d->device : VK_NULL_HANDLE;
}
VkQueue optics_gfx_device_vk_graphics_queue(const optics_gfx_device *d) {
    return d ? d->graphics_queue : VK_NULL_HANDLE;
}
uint32_t optics_gfx_device_vk_graphics_family(const optics_gfx_device *d) {
    return d ? d->graphics_family : 0;
}
VkQueue optics_gfx_device_vk_transfer_queue(const optics_gfx_device *d) {
    return d ? d->transfer_queue : VK_NULL_HANDLE;
}
uint32_t optics_gfx_device_vk_transfer_family(const optics_gfx_device *d) {
    return d ? d->transfer_family : 0;
}
bool optics_gfx_device_supports_large_points(const optics_gfx_device *d) {
    return d && d->large_points_enabled;
}
VkPipelineCache optics_gfx_device_vk_pipeline_cache(const optics_gfx_device *d) {
    return d ? d->pipeline_cache : VK_NULL_HANDLE;
}
void optics_gfx_device_vk_pipeline_cache_lock(optics_gfx_device *d) {
    if (d && d->pipeline_cache_lock_initialized)
        optics_gfx_platform_mutex_lock(&d->pipeline_cache_lock);
}
void optics_gfx_device_vk_pipeline_cache_unlock(optics_gfx_device *d) {
    if (d && d->pipeline_cache_lock_initialized)
        optics_gfx_platform_mutex_unlock(&d->pipeline_cache_lock);
}
