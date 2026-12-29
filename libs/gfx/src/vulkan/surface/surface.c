/* Surface lifetime and per-frame synchronization. Windowed and offscreen
 * generations both publish their image ring through the storage helpers here. */
#include "surface_images.h"
#include "wsi.h"

#include <optics/gfx/dmabuf.h>
#include <stdckdint.h>
#include <string.h>
#ifdef __ANDROID__
#include <vulkan/vulkan_android.h>
#endif

void optics_gfx_image_storage_free(optics_gfx_device *d,
                                   optics_gfx_surface_image_storage *storage) {
    if (!storage)
        return;
    optics_gfx_internal_free(d, storage->images);
    optics_gfx_internal_free(d, storage->views);
    optics_gfx_internal_free(d, storage->layouts);
    optics_gfx_internal_free(d, storage->foreign_owned);
    optics_gfx_internal_free(d, storage->export_leases);
    optics_gfx_internal_free(d, storage->epochs);
    optics_gfx_internal_free(d, storage->sync_exported);
    optics_gfx_internal_free(d, storage->render_finished);
    optics_gfx_internal_free(d, storage->allocs);
    optics_gfx_internal_free(d, storage->bindless);
    *storage = (optics_gfx_surface_image_storage){};
}

static void *image_storage_alloc_array(optics_gfx_device *d, uint32_t count, size_t element_size) {
    size_t bytes = 0;
    if (ckd_mul(&bytes, (size_t)count, element_size))
        return nullptr;
    return optics_gfx_internal_alloc(d, bytes);
}

bool optics_gfx_image_storage_alloc(optics_gfx_device *d, uint32_t count,
                                    optics_gfx_surface_image_storage *storage) {
    *storage = (optics_gfx_surface_image_storage){};
    if (count == 0)
        return false;

    storage->images = image_storage_alloc_array(
        d, count, sizeof(*storage->images)); // NOLINT(bugprone-sizeof-expression)
    storage->views = image_storage_alloc_array(
        d, count, sizeof(*storage->views)); // NOLINT(bugprone-sizeof-expression)
    storage->layouts = image_storage_alloc_array(
        d, count, sizeof(*storage->layouts)); // NOLINT(bugprone-sizeof-expression)
    storage->foreign_owned = image_storage_alloc_array(d, count, sizeof(*storage->foreign_owned));
    storage->export_leases = image_storage_alloc_array(d, count, sizeof(*storage->export_leases));
    storage->epochs = image_storage_alloc_array(d, count, sizeof(*storage->epochs));
    storage->sync_exported = image_storage_alloc_array(
        d, count, sizeof(*storage->sync_exported)); // NOLINT(bugprone-sizeof-expression)
    storage->render_finished = image_storage_alloc_array(
        d, count, sizeof(*storage->render_finished)); // NOLINT(bugprone-sizeof-expression)
    storage->allocs = image_storage_alloc_array(
        d, count, sizeof(*storage->allocs)); // NOLINT(bugprone-sizeof-expression)
    storage->bindless = image_storage_alloc_array(d, count, sizeof(*storage->bindless));
    if (!storage->images || !storage->views || !storage->layouts || !storage->foreign_owned ||
        !storage->export_leases || !storage->epochs || !storage->sync_exported ||
        !storage->render_finished || !storage->allocs || !storage->bindless) {
        optics_gfx_image_storage_free(d, storage);
        return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        storage->bindless[i] = OPTICS_GFX_BINDLESS_INVALID;
        storage->epochs[i] = OPTICS_GFX_CONTENT_EPOCH_NONE;
    }
    storage->capacity = count;
    return true;
}

void optics_gfx_surface_take_image_storage(optics_gfx_surface *s,
                                           optics_gfx_surface_image_storage *storage,
                                           uint32_t count) {
    s->image_count = count;
    s->image_capacity = storage->capacity;
    s->images = storage->images;
    s->image_views = storage->views;
    s->image_layouts = storage->layouts;
    s->image_foreign_owned = storage->foreign_owned;
    s->image_export_leases = storage->export_leases;
    s->image_epoch = storage->epochs;
    s->image_sync_exported = storage->sync_exported;
    s->render_finished = storage->render_finished;
    s->image_allocs = storage->allocs;
    s->image_bindless = storage->bindless;
    *storage = (optics_gfx_surface_image_storage){};
}

void optics_gfx_surface_free_image_storage(optics_gfx_surface *s) {
    optics_gfx_surface_image_storage storage = {
        .capacity = s->image_capacity,
        .images = s->images,
        .views = s->image_views,
        .layouts = s->image_layouts,
        .foreign_owned = s->image_foreign_owned,
        .export_leases = s->image_export_leases,
        .epochs = s->image_epoch,
        .sync_exported = s->image_sync_exported,
        .render_finished = s->render_finished,
        .allocs = s->image_allocs,
        .bindless = s->image_bindless,
    };
    optics_gfx_image_storage_free(s->device, &storage);
    s->image_count = 0;
    s->image_capacity = 0;
    s->images = nullptr;
    s->image_views = nullptr;
    s->image_layouts = nullptr;
    s->image_foreign_owned = nullptr;
    s->image_export_leases = nullptr;
    s->image_epoch = nullptr;
    s->image_sync_exported = nullptr;
    s->render_finished = nullptr;
    s->image_allocs = nullptr;
    s->image_bindless = nullptr;
}

bool optics_gfx_surface_map_color_space(optics_gfx_color_space cs, surface_space_mapping *out) {
#define MAP(vk_, ...)                                                                              \
    do {                                                                                           \
        *out = (surface_space_mapping){(vk_), {__VA_ARGS__}};                                      \
        return true;                                                                               \
    } while (0)
    switch (cs.primaries) {
    case OPTICS_GFX_PRIMARIES_BT709:
        if (cs.transfer == OPTICS_GFX_TRANSFER_SRGB)
            MAP(VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, VK_FORMAT_B8G8R8A8_UNORM,
                VK_FORMAT_R8G8B8A8_UNORM);
        if (cs.transfer == OPTICS_GFX_TRANSFER_LINEAR)
            /* sRGB-linear and scRGB are the same {primaries, transfer};
             * the extended space is the scRGB surface intent. */
            MAP(VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT, VK_FORMAT_R16G16B16A16_SFLOAT);
        return false;
    case OPTICS_GFX_PRIMARIES_DISPLAY_P3:
        if (cs.transfer == OPTICS_GFX_TRANSFER_SRGB)
            MAP(VK_COLOR_SPACE_DISPLAY_P3_NONLINEAR_EXT, VK_FORMAT_B8G8R8A8_UNORM,
                VK_FORMAT_R8G8B8A8_UNORM);
        if (cs.transfer == OPTICS_GFX_TRANSFER_LINEAR)
            MAP(VK_COLOR_SPACE_DISPLAY_P3_LINEAR_EXT, VK_FORMAT_R16G16B16A16_SFLOAT);
        return false;
    case OPTICS_GFX_PRIMARIES_BT2020:
        if (cs.transfer == OPTICS_GFX_TRANSFER_PQ)
            MAP(VK_COLOR_SPACE_HDR10_ST2084_EXT, VK_FORMAT_A2B10G10R10_UNORM_PACK32,
                VK_FORMAT_R16G16B16A16_SFLOAT);
        if (cs.transfer == OPTICS_GFX_TRANSFER_HLG)
            MAP(VK_COLOR_SPACE_HDR10_HLG_EXT, VK_FORMAT_A2B10G10R10_UNORM_PACK32,
                VK_FORMAT_R16G16B16A16_SFLOAT);
        if (cs.transfer == OPTICS_GFX_TRANSFER_LINEAR)
            MAP(VK_COLOR_SPACE_BT2020_LINEAR_EXT, VK_FORMAT_R16G16B16A16_SFLOAT);
        return false;
    case OPTICS_GFX_PRIMARIES_ADOBE_RGB:
        if (cs.transfer == OPTICS_GFX_TRANSFER_GAMMA)
            MAP(VK_COLOR_SPACE_ADOBERGB_NONLINEAR_EXT, VK_FORMAT_B8G8R8A8_UNORM);
        if (cs.transfer == OPTICS_GFX_TRANSFER_LINEAR)
            MAP(VK_COLOR_SPACE_ADOBERGB_LINEAR_EXT, VK_FORMAT_R16G16B16A16_SFLOAT);
        return false;
    default:
        return false;
    }
#undef MAP
}

/* ------------------------------------------------------------------ */
/*  Per-frame binary semaphore reset                                  */
/* ------------------------------------------------------------------ */

/* Destroy + recreate acquire semaphores after swapchain failure. A binary
 * semaphore signalled by an acquire whose submit was discarded cannot be
 * reused. Caller must have already waited the device idle. Present-wait
 * semaphores are owned by swapchain image and recreated by swapchain setup. */
static bool reset_frame_semaphores(optics_gfx_surface *s) {
    VkSemaphoreCreateInfo sem = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (uint32_t i = 0; i < s->frames_in_flight; ++i) {
        optics_gfx_per_frame *f = &s->frames[i];
        if (f->image_acquired)
            optics_gfx_vk_semaphore_object_destroyed(s->device, f->image_acquired);
        f->image_acquired = VK_NULL_HANDLE;

        VkResult vr = optics_gfx_vk_create_semaphore(s->device, &sem, &f->image_acquired);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                               "vkCreateSemaphore (image_acquired) failed", vr);
            return false;
        }
    }
    return true;
}

/* Which buffer a windowed frame's default pass renders into. */
VkImage optics_gfx_surface_render_image(const optics_gfx_surface *s) {
    if (!s)
        return VK_NULL_HANDLE;
    if (!s->offscreen && s->content.image)
        return s->content.image;
    return s->images[s->current_image];
}

VkImageView optics_gfx_surface_render_view(const optics_gfx_surface *s) {
    if (!s)
        return VK_NULL_HANDLE;
    if (!s->offscreen && s->content.view)
        return s->content.view;
    return s->image_views[s->current_image];
}

optics_gfx_bindless_handle optics_gfx_surface_render_bindless(const optics_gfx_surface *s) {
    if (!s)
        return OPTICS_GFX_BINDLESS_INVALID;
    if (!s->offscreen && s->content.image)
        return s->content.bindless;
    return s->image_bindless[s->current_image];
}

VkImageLayout *optics_gfx_surface_render_layout_slot(optics_gfx_surface *s) {
    if (!s)
        return nullptr;
    if (!s->offscreen && s->content.image)
        return &s->content.layout;
    return &s->image_layouts[s->current_image];
}

/* ------------------------------------------------------------------ */
/*  Per-frame state                                                   */
/* ------------------------------------------------------------------ */

static void destroy_per_frame(optics_gfx_surface *s, uint32_t slot);

static optics_gfx_result init_per_frame(optics_gfx_surface *s, uint32_t slot) {
    optics_gfx_per_frame *f = &s->frames[slot];
    *f = (optics_gfx_per_frame){};

    VkCommandPoolCreateInfo pci = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex = s->device->graphics_family,
        .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
    };
    VkResult vr = optics_gfx_vk_create_command_pool(s->device, &pci, &f->pool);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreateCommandPool failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }

    VkCommandBufferAllocateInfo cbai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = f->pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 2,
    };
    VkCommandBuffer command_buffers[2] = {};
    vr = vkAllocateCommandBuffers(s->device->device, &cbai, command_buffers);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkAllocateCommandBuffers failed", vr);
        goto fail;
    }
    f->cmd = command_buffers[0];
    f->foreign_acquire_cmd = command_buffers[1];

    VkSemaphoreCreateInfo sem = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    vr = optics_gfx_vk_create_semaphore(s->device, &sem, &f->image_acquired);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreateSemaphore failed", vr);
        goto fail;
    }
    VkFenceCreateInfo fci = {
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .flags = VK_FENCE_CREATE_SIGNALED_BIT,
    };
    vr = optics_gfx_vk_create_fence(s->device, &fci, &f->in_flight);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreateFence failed", vr);
        goto fail;
    }

    /* Per-frame timestamp query pool (only if the device reports a
     * non-zero timestamp period). */
    if (s->device->graphics_queue_timestamp_valid_bits &&
        s->device->props.limits.timestampPeriod > 0.0f) {
        VkQueryPoolCreateInfo qpci = {
            .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
            .queryType = VK_QUERY_TYPE_TIMESTAMP,
            .queryCount = OPTICS_GFX_MAX_TIMESTAMPS_PER_FRAME * 2, /* begin+end */
        };
        /* Timestamps are optional. Failure leaves the query pool null. */
        (void)optics_gfx_vk_create_query_pool(s->device, &qpci, &f->query_pool);
    }

    return OPTICS_GFX_OK;

fail:
    destroy_per_frame(s, slot);
    return OPTICS_GFX_ERROR_BACKEND_FAILURE;
}

static void destroy_per_frame(optics_gfx_surface *s, uint32_t slot) {
    optics_gfx_per_frame *f = &s->frames[slot];
    optics_gfx_frame_foreign_images_destroy(s, f);
    optics_gfx_upload_timer_release(s->device, f->upload_timer);
    if (f->query_pool)
        optics_gfx_vk_query_object_destroyed(s->device, f->query_pool);
    if (f->in_flight)
        optics_gfx_vk_fence_object_destroyed(s->device, f->in_flight);
    if (f->image_acquired)
        optics_gfx_vk_semaphore_object_destroyed(s->device, f->image_acquired);
    if (f->completion_export)
        optics_gfx_vk_semaphore_object_destroyed(s->device, f->completion_export);
    if (f->pool)
        optics_gfx_vk_cmd_object_destroyed(s->device, f->pool);
    *f = (optics_gfx_per_frame){};
}

/* ------------------------------------------------------------------ */
/*  Public surface API                                                */
/* ------------------------------------------------------------------ */

/* Resolve the platform entry point on the device's own instance (ADR-0212). */
static optics_gfx_result create_native_vk_surface(optics_gfx_device *device,
                                                  const optics_gfx_surface_native_desc *native,
                                                  VkSurfaceKHR *out) {
    VkSurfaceKHR vk_surface = VK_NULL_HANDLE;
    VkResult vr = VK_ERROR_EXTENSION_NOT_PRESENT;

    switch (native->kind) {
#ifdef __ANDROID__
    case OPTICS_GFX_NATIVE_SURFACE_ANDROID: {
        if (!native->handle_a || native->handle_b)
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        const VkAndroidSurfaceCreateInfoKHR ci = {
            .sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR,
            .window = native->handle_a,
        };
        PFN_vkCreateAndroidSurfaceKHR fn = (PFN_vkCreateAndroidSurfaceKHR)vkGetInstanceProcAddr(
            device->instance, "vkCreateAndroidSurfaceKHR");
        if (!fn) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                            "vkCreateAndroidSurfaceKHR not available on instance");
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        }
        vr = fn(device->instance, &ci, nullptr, &vk_surface);
        break;
    }
#else
    case OPTICS_GFX_NATIVE_SURFACE_WAYLAND: {
        typedef VkResult(VKAPI_PTR * pfn_create_surface)(
            VkInstance, const void *, const VkAllocationCallbacks *, VkSurfaceKHR *);
        if (!native->handle_a || !native->handle_b)
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        struct {
            VkStructureType sType;
            const void *pNext;
            VkFlags flags;
            void *display;
            void *surface;
        } ci = {
            .sType =
                (VkStructureType)1000006000, /* VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR */
            .display = native->handle_a,
            .surface = native->handle_b,
        };
        pfn_create_surface fn = (pfn_create_surface)vkGetInstanceProcAddr(
            device->instance, "vkCreateWaylandSurfaceKHR");
        if (!fn) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                            "vkCreateWaylandSurfaceKHR not available on instance");
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        }
        vr = fn(device->instance, &ci, nullptr, &vk_surface);
        break;
    }
#endif
    default:
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "unknown native surface kind");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }

    if (vr != VK_SUCCESS || vk_surface == VK_NULL_HANDLE) {
        const optics_gfx_result r =
            vr == VK_SUCCESS ? OPTICS_GFX_ERROR_BACKEND_FAILURE : wsi_result(vr);
        OPTICS_GFX_FAIL_VK(r, "native VkSurfaceKHR creation failed", vr);
        return r;
    }
    OPTICS_GFX_OBSERVE_ACQUIRE(nullptr, OPTICS_GFX_SCOPE_PROCESS, OPTICS_GFX_LIFETIME_CONTEXT,
                               "vk_surface", "gfx/core", 0, OPTICS_GFX_SITE_NONE);
    *out = vk_surface;
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_surface_create(optics_gfx_device *device,
                                            const optics_gfx_surface_desc *desc,
                                            optics_gfx_surface **out) {
    if (!device || !desc || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (desc->type != OPTICS_GFX_TYPE_SURFACE_DESC) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "desc->type != OPTICS_GFX_TYPE_SURFACE_DESC");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    *out = nullptr;

    optics_gfx_surface *s = optics_gfx_internal_alloc(device, sizeof(*s));
    if (!s)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    /* The first content_image_create() also destroys any previous image.
     * Bindless slot 0 may already belong to a swapchain image (ADR-0149). */
    s->content.bindless = OPTICS_GFX_BINDLESS_INVALID;
    s->transient.bindless_handle = OPTICS_GFX_BINDLESS_INVALID;
    atomic_init(&s->ref_count, 1u);
    s->device = optics_gfx_device_retain(device);
    s->vk_surface = (VkSurfaceKHR)desc->vk_surface_khr;
    s->owns_vk_surface = false;
    s->offscreen = (desc->vk_surface_khr == nullptr); /* ADR-0013 */
    s->present_mode = OPTICS_GFX_PRESENT_MODE_NONE;
    s->readback_supported = s->offscreen;
    s->offscreen_require_readback = false;
    s->vsync = desc->vsync;
    s->last_submitted_slot = UINT32_MAX;
    s->last_readback_slot = UINT32_MAX;
    s->last_readback_completed = false;
    s->presented_epoch = OPTICS_GFX_DAMAGE_EPOCH_NONE;
    s->last_readback_region = (optics_gfx_readback_region){};
    s->frames_in_flight = device->frames_in_flight;
    if (s->frames_in_flight > OPTICS_GFX_MAX_FRAMES_IN_FLIGHT)
        s->frames_in_flight = OPTICS_GFX_MAX_FRAMES_IN_FLIGHT;

    /* Color-space preference list (ADR-0069) — honored on both windowed
     * and offscreen surfaces, so it is parsed before the branch. */
    optics_gfx_result r;
    {
        const struct {
            optics_gfx_struct_type type;
            const void *next;
        } *extension = desc->next;
        while (extension) {
            if (extension->type == OPTICS_GFX_TYPE_SURFACE_COLOR_SPACE_DESC) {
                const optics_gfx_surface_color_space_desc *color = (const void *)extension;
                if (s->requested_spaces || !color->spaces || color->space_count == 0) {
                    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                    "expected one nonempty surface color-space list");
                    r = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                    goto fail;
                }
                for (uint32_t i = 0; i < color->space_count; ++i) {
                    if (!optics_gfx_color_space_is_valid(color->spaces[i])) {
                        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                        "surface color-space extension holds an invalid space");
                        r = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                        goto fail;
                    }
                }
                size_t bytes;
                if (ckd_mul(&bytes, (size_t)color->space_count, sizeof(*s->requested_spaces))) {
                    r = OPTICS_GFX_ERROR_OUT_OF_RANGE;
                    goto fail;
                }
                s->requested_spaces = optics_gfx_internal_alloc(device, bytes);
                if (!s->requested_spaces) {
                    r = OPTICS_GFX_ERROR_OUT_OF_MEMORY;
                    goto fail;
                }
                memcpy(s->requested_spaces, color->spaces, bytes);
                s->requested_space_count = color->space_count;
            } else if (extension->type == OPTICS_GFX_TYPE_SURFACE_OUTPUT_COLOR_DESC) {
                const optics_gfx_surface_output_color_desc *outc = (const void *)extension;
                optics_gfx_color_space space = outc->content_space;
                if (outc->icc) {
                    if (!optics_gfx_icc_profile_color_space(outc->icc, &space)) {
                        OPTICS_GFX_FAIL(
                            OPTICS_GFX_ERROR_UNSUPPORTED,
                            "output override needs a parametric-extractable ICC profile");
                        r = OPTICS_GFX_ERROR_UNSUPPORTED;
                        goto fail;
                    }
                }
                if (!optics_gfx_color_space_is_valid(space)) {
                    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                    "output override space is invalid");
                    r = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                    goto fail;
                }
                s->output_override = space;
                s->has_output_override = true;
            } else if (extension->type == OPTICS_GFX_TYPE_SURFACE_NATIVE_DESC) {
                const optics_gfx_surface_native_desc *native = (const void *)extension;
                if (s->vk_surface != VK_NULL_HANDLE) {
                    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                    "surface native extension conflicts with vk_surface_khr");
                    r = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                    goto fail;
                }
                r = create_native_vk_surface(device, native, &s->vk_surface);
                if (r != OPTICS_GFX_OK)
                    goto fail;
                s->owns_vk_surface = true;
                s->offscreen = false;
                s->readback_supported = false;
            } else if (extension->type == OPTICS_GFX_TYPE_SURFACE_HDR_DESC) {
                const optics_gfx_surface_hdr_desc *hdr = (const void *)extension;
                if (!(hdr->sdr_white_nits >= 0.0f)) {
                    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                    "sdr_white_nits must be >= 0");
                    r = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                    goto fail;
                }
                s->sdr_white_nits = hdr->sdr_white_nits;
                s->hdr_metadata_present = hdr->has_metadata;
                if (hdr->has_metadata) {
                    s->hdr_metadata = (VkHdrMetadataEXT){
                        .sType = VK_STRUCTURE_TYPE_HDR_METADATA_EXT,
                        .displayPrimaryRed = {hdr->mastering.rx, hdr->mastering.ry},
                        .displayPrimaryGreen = {hdr->mastering.gx, hdr->mastering.gy},
                        .displayPrimaryBlue = {hdr->mastering.bx, hdr->mastering.by},
                        .whitePoint = {hdr->mastering.wx, hdr->mastering.wy},
                        .maxLuminance = hdr->max_luminance,
                        .minLuminance = hdr->min_luminance,
                        .maxContentLightLevel = hdr->max_cll,
                        .maxFrameAverageLightLevel = hdr->max_fall,
                    };
                }
            }
            extension = extension->next;
        }
    }

    if (s->offscreen) {
        const struct {
            optics_gfx_struct_type type;
            const void *next;
        } *extension = desc->next;
        while (extension) {
            if (extension->type == OPTICS_GFX_TYPE_SURFACE_DMABUF_DESC) {
                const optics_gfx_surface_dmabuf_desc *dmabuf = (const void *)extension;
                if (s->offscreen_allowed_modifiers || !dmabuf->modifiers ||
                    dmabuf->modifier_count == 0) {
                    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                    "expected one nonempty surface dma-buf modifier list");
                    r = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                    goto fail;
                }
                size_t bytes;
                if (ckd_mul(&bytes, (size_t)dmabuf->modifier_count, sizeof(uint64_t))) {
                    r = OPTICS_GFX_ERROR_OUT_OF_RANGE;
                    goto fail;
                }
                s->offscreen_allowed_modifiers = optics_gfx_internal_alloc(device, bytes);
                if (!s->offscreen_allowed_modifiers) {
                    r = OPTICS_GFX_ERROR_OUT_OF_MEMORY;
                    goto fail;
                }
                memcpy(s->offscreen_allowed_modifiers, dmabuf->modifiers, bytes);
                s->offscreen_allowed_modifier_count = dmabuf->modifier_count;
            } else if (extension->type == OPTICS_GFX_TYPE_SURFACE_READBACK_DESC) {
                const optics_gfx_surface_readback_desc *readback = (const void *)extension;
                s->offscreen_require_readback = readback->require_readback;
            } else if (extension->type == OPTICS_GFX_TYPE_SURFACE_OFFSCREEN_FORMAT_DESC) {
                const optics_gfx_surface_offscreen_format_desc *fmt = (const void *)extension;
                if (s->offscreen_formats || !fmt->formats || fmt->format_count == 0) {
                    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                    "expected one nonempty offscreen format list");
                    r = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                    goto fail;
                }
                for (uint32_t i = 0; i < fmt->format_count; ++i) {
                    switch (fmt->formats[i]) {
                    case OPTICS_GFX_FORMAT_RGBA8_UNORM:
                    case OPTICS_GFX_FORMAT_BGRA8_UNORM:
                    case OPTICS_GFX_FORMAT_RGB10A2_UNORM:
                    case OPTICS_GFX_FORMAT_RGBA16_SFLOAT:
                        break;
                    default:
                        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                        "offscreen-format extension holds an unsuitable format");
                        r = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                        goto fail;
                    }
                }
                size_t bytes;
                if (ckd_mul(&bytes, (size_t)fmt->format_count, sizeof(*s->offscreen_formats))) {
                    r = OPTICS_GFX_ERROR_OUT_OF_RANGE;
                    goto fail;
                }
                s->offscreen_formats = optics_gfx_internal_alloc(device, bytes);
                if (!s->offscreen_formats) {
                    r = OPTICS_GFX_ERROR_OUT_OF_MEMORY;
                    goto fail;
                }
                memcpy(s->offscreen_formats, fmt->formats, bytes);
                s->offscreen_format_count = fmt->format_count;
            }
            extension = extension->next;
        }
        if (s->offscreen_require_readback && s->offscreen_allowed_modifier_count > 0) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                            "surface readback and dma-buf extensions conflict");
            r = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            goto fail;
        }
        r = optics_gfx_surface_create_offscreen(s, desc->width, desc->height);
        if (r != OPTICS_GFX_OK)
            goto fail;
    } else {
        /* Reject offscreen-only extensions chained on a windowed/native surface. */
        const struct {
            optics_gfx_struct_type type;
            const void *next;
        } *extension = desc->next;
        while (extension) {
            if (extension->type == OPTICS_GFX_TYPE_SURFACE_DMABUF_DESC ||
                extension->type == OPTICS_GFX_TYPE_SURFACE_READBACK_DESC ||
                extension->type == OPTICS_GFX_TYPE_SURFACE_OFFSCREEN_FORMAT_DESC) {
                OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                "offscreen surface extension conflicts with windowed surface");
                r = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                goto fail;
            }
            extension = extension->next;
        }
        /* Confirm the graphics queue can present to this surface. */
        VkBool32 supported = VK_FALSE;
        VkResult vr = vkGetPhysicalDeviceSurfaceSupportKHR(
            device->physical_device, device->graphics_family, s->vk_surface, &supported);
        if (vr != VK_SUCCESS) {
            r = wsi_result(vr);
            OPTICS_GFX_FAIL_VK(r, "vkGetPhysicalDeviceSurfaceSupportKHR failed", vr);
            goto fail;
        }
        if (!supported) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                            "graphics queue family does not support presentation to this surface");
            /* Same fail path as every other error below: the extension
             * loop may already have populated requested_spaces /
             * offscreen_allowed_modifiers / offscreen_formats before we
             * reached the queue check — an inline free here would skip
             * them and leak. */
            r = OPTICS_GFX_ERROR_UNSUPPORTED;
            goto fail;
        }

        r = optics_gfx_surface_create_swapchain(s, desc->width, desc->height);
        if (r != OPTICS_GFX_OK)
            goto fail;
    }

    for (uint32_t i = 0; i < s->frames_in_flight; ++i) {
        r = init_per_frame(s, i);
        if (r != OPTICS_GFX_OK)
            goto fail;
    }

    r = optics_gfx_transient_ring_init(&s->transient, device, 0); /* 0 = default size */
    if (r != OPTICS_GFX_OK)
        goto fail;

    *out = s;
    return OPTICS_GFX_OK;

fail:
    optics_gfx_transient_ring_destroy(&s->transient, device);
    for (uint32_t i = 0; i < s->frames_in_flight; ++i)
        destroy_per_frame(s, i);
    if (s->offscreen)
        optics_gfx_surface_destroy_offscreen(s);
    else
        optics_gfx_surface_destroy_swapchain(s);
    if (s->owns_vk_surface && s->vk_surface != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(device->instance, s->vk_surface, nullptr);
        OPTICS_GFX_OBSERVE_RELEASE(nullptr, OPTICS_GFX_SCOPE_PROCESS, "vk_surface", "gfx/core", 0);
        s->vk_surface = VK_NULL_HANDLE;
    }
    optics_gfx_internal_free(device, s->requested_spaces);
    optics_gfx_internal_free(device, s->offscreen_allowed_modifiers);
    optics_gfx_internal_free(device, s->offscreen_formats);
    optics_gfx_device_release(s->device);
    optics_gfx_internal_free(device, s);
    return r;
}

optics_gfx_surface *optics_gfx_surface_retain(optics_gfx_surface *s) {
    if (s)
        atomic_fetch_add_explicit(&s->ref_count, 1u, memory_order_relaxed);
    return s;
}

/* Wait until the GPU is provably done with every batch that could
 * still reference this surface, without stalling unrelated device work.
 *
 * Offscreen surfaces have no presentation engine: every batch that can
 * touch the surface's images and transient ring was submitted on the
 * graphics queue guarded by a per-slot in_flight fence, so waiting
 * those fences is sufficient (persistent readback copies share the frame
 * fence; legacy one-shot readbacks complete before they return).
 *
 * Windowed surfaces must also cover the presentation engine, which can
 * keep reading a presented image after the frame's fence signals; only
 * a queue wait proves that. It is still narrower than the device-wide
 * vkDeviceWaitIdle used previously: the transfer queue and unrelated
 * devices keep running. */
static VkResult surface_wait_quiescent(optics_gfx_surface *s) {
    optics_gfx_device *d = s->device;
    if (!s->offscreen) {
        /* Snapshot the serial under the submit lock. A second window can
         * submit immediately after unlock and its batch may still be live. */
        optics_gfx_platform_mutex_lock(&d->queue_lock);
        const VkResult result = vkQueueWaitIdle(d->graphics_queue);
        const uint64_t serial = atomic_load_explicit(&d->submit_serial, memory_order_acquire);
        optics_gfx_platform_mutex_unlock(&d->queue_lock);
        if (result == VK_SUCCESS)
            optics_gfx_vk_note_graphics_completed(d, serial);
        return result;
    }
    uint64_t max_serial = 0;
    for (uint32_t i = 0; i < s->frames_in_flight; ++i) {
        optics_gfx_per_frame *pf = &s->frames[i];
        if (!pf->in_flight)
            continue;
        const VkResult result = vkWaitForFences(d->device, 1, &pf->in_flight, VK_TRUE, UINT64_MAX);
        if (result != VK_SUCCESS)
            return result;
        if (pf->submitted_serial > max_serial)
            max_serial = pf->submitted_serial;
    }
    if (max_serial)
        optics_gfx_vk_note_graphics_completed(d, max_serial);
    return VK_SUCCESS;
}

void optics_gfx_surface_release(optics_gfx_surface *s) {
    if (!s)
        return;
    if (atomic_fetch_sub_explicit(&s->ref_count, 1u, memory_order_acq_rel) != 1u)
        return;

    (void)surface_wait_quiescent(s);
    if (s->frame_slot.state == OPTICS_GFX_FRAME_STATE_RECORDING) {
        optics_gfx_frame_leave_recording(&s->frame_slot, false);
        s->frame_slot.state = OPTICS_GFX_FRAME_STATE_INVALID;
    }
    optics_gfx_transient_ring_destroy(&s->transient, s->device);
    for (uint32_t i = 0; i < s->frames_in_flight; ++i)
        destroy_per_frame(s, i);
    if (s->offscreen)
        optics_gfx_surface_destroy_offscreen(s);
    else
        optics_gfx_surface_destroy_swapchain(s);
    optics_gfx_device *dev = s->device;
    if (s->owns_vk_surface && s->vk_surface != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(dev->instance, s->vk_surface, nullptr);
        OPTICS_GFX_OBSERVE_RELEASE(nullptr, OPTICS_GFX_SCOPE_PROCESS, "vk_surface", "gfx/core", 0);
        s->vk_surface = VK_NULL_HANDLE;
    }
    optics_gfx_internal_free(dev, s->requested_spaces);
    optics_gfx_internal_free(dev, s->offscreen_allowed_modifiers);
    optics_gfx_internal_free(dev, s->offscreen_formats);
    optics_gfx_internal_free(dev, s);
    optics_gfx_device_release(dev);
}

optics_gfx_result optics_gfx_surface_resize(optics_gfx_surface *s, uint32_t w, uint32_t h) {
    if (!s || !w || !h)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (s->wsi_error == OPTICS_GFX_ERROR_NATIVE_SURFACE_LOST ||
        s->wsi_error == OPTICS_GFX_ERROR_DEVICE_LOST)
        return s->wsi_error;

    if (s->image_export_leases) {
        for (uint32_t i = 0; i < s->image_count; ++i) {
            if (s->image_export_leases[i] > 0) {
                OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BUSY,
                                "cannot resize a surface with an exported image lease outstanding");
                return OPTICS_GFX_ERROR_BUSY;
            }
        }
    }
    const VkResult idle = surface_wait_quiescent(s);
    if (idle != VK_SUCCESS) {
        const optics_gfx_result r = wsi_result(idle);
        OPTICS_GFX_FAIL_VK(r, "surface wait before resize failed", idle);
        if (r == OPTICS_GFX_ERROR_DEVICE_LOST)
            s->wsi_error = r;
        return r;
    }
    if (s->frame_slot.state == OPTICS_GFX_FRAME_STATE_RECORDING) {
        optics_gfx_frame_leave_recording(&s->frame_slot, false);
    }
    s->frame_active = false;
    s->frame_slot.state = OPTICS_GFX_FRAME_STATE_INVALID;
    if (s->offscreen) {
        s->current_frame = 0;
        s->last_submitted_slot = UINT32_MAX; /* old contents are gone */
        s->last_readback_slot = UINT32_MAX;
        s->last_readback_completed = false;
        s->last_readback_region = (optics_gfx_readback_region){};
        return optics_gfx_surface_create_offscreen(s, w, h);
    }
    /* Discard any acquire signal left by a frame that never submitted.
     * Block acquisition until both the semaphores and ring are ready. */
    s->wsi_error = OPTICS_GFX_ERROR_SURFACE_LOST;
    if (!reset_frame_semaphores(s)) {
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    s->current_frame = 0;
    s->wsi_error = optics_gfx_surface_create_swapchain(s, w, h);
    return s->wsi_error;
}

void optics_gfx_surface_get_info(const optics_gfx_surface *s, optics_gfx_surface_info *out) {
    if (!out)
        return;
    if (!s) {
        *out = (optics_gfx_surface_info){};
        return;
    }
    out->width = s->extent.width;
    out->height = s->extent.height;
    out->image_count = s->image_count;
    out->hdr = s->hdr_actual;
    out->rotation = wsi_rotation(s->pre_transform);
    out->color_space = s->output_color_space;
    out->content_space = s->content_space;
    out->format = optics_gfx_format_from_vk(s->format);
    out->present_mode = s->present_mode;
}

uint32_t optics_gfx_surface_last_slot(const optics_gfx_surface *s) {
    return s ? s->last_submitted_slot : UINT32_MAX;
}

void optics_gfx_surface_invalidate_damage(optics_gfx_surface *s) {
    if (!s)
        return;
    optics_gfx_damage_history_reset(&s->damage_history);
    for (uint32_t i = 0; i < s->image_count; ++i)
        s->image_epoch[i] = OPTICS_GFX_DAMAGE_EPOCH_NONE;
    s->presented_epoch = OPTICS_GFX_DAMAGE_EPOCH_NONE;
    s->frame_slot.epoch = 0;
    s->frame_slot.repaint.count = 0;
    s->frame_slot.repaint_full = false;
}

/* ------------------------------------------------------------------ */
/*  Raw VK accessors (vulkan.h)                                       */
/* ------------------------------------------------------------------ */

VkSurfaceKHR optics_gfx_surface_vk_handle(const optics_gfx_surface *s) {
    return s ? s->vk_surface : VK_NULL_HANDLE;
}
VkSwapchainKHR optics_gfx_surface_vk_swapchain(const optics_gfx_surface *s) {
    return s ? s->swapchain : VK_NULL_HANDLE;
}
VkFormat optics_gfx_surface_vk_format(const optics_gfx_surface *s) {
    return s ? s->format : VK_FORMAT_UNDEFINED;
}
