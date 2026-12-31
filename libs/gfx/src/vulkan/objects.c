/* The graphics queue owns released resources until their final submission retires.
 * The Vulkan object ledger records destruction at that point (ADR-0197). */
#include "device.h"

#include <stdlib.h>
#include <string.h>

/* Name an object from the ledger (ADR-0132). Renders into device-owned
 * storage and calls the driver in one step, so no caller can hand the driver a
 * stack buffer: the previous shape was
 *
 *     char name[80];
 *     snprintf(name, sizeof(name), ...);
 *     optics_gfx_vk_set_name(d, type, handle, name);   // name dies on return
 *
 * which relies on the driver copying the string. That is not a contract.
 */
void optics_gfx_vk_set_name_from_ledger(optics_gfx_device *d, VkObjectType type, uint64_t handle,
                                        optics_gfx_scope scope, const char *kind,
                                        const char *owner) {
    const char *name = optics_gfx_observe_name_object(d, scope, kind, owner);
    if (!name)
        return;
    optics_gfx_vk_set_name(d, type, handle, name);
}

/* Command-buffer section labels (ADR-0133).
 *
 * A label is what turns "this draw was slow" into "the backdrop material's
 * second plate was slow". It is the only diagnostic here that annotates the
 * *recording*, not the object, so it covers passes the ledger cannot see.
 *
 * Cost when off: one branch. Cost when on: one driver call per pass, which is
 * negligible against the pass itself. The CPU canvas backend has no command
 * buffer and never reaches these. */
void optics_gfx_vk_cmd_begin_label(optics_gfx_device *d, VkCommandBuffer cmd, const char *label) {
    if (!d || cmd == VK_NULL_HANDLE || !label)
        return;
    if ((d->observe.capabilities & (uint32_t)OPTICS_GFX_OBSERVE_PASS_LABELS) == 0)
        return;
    if (!d->pfn_cmd_begin_label || !d->has_debug_utils)
        return;
    VkDebugUtilsLabelEXT li = {
        .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT,
        .pLabelName = label,
        .color = {0.25f, 0.5f, 1.0f, 1.0f},
    };
    d->pfn_cmd_begin_label(cmd, &li);
    atomic_fetch_add_explicit(&d->labels_emitted, 1u, memory_order_relaxed);
}

uint64_t optics_gfx_device_labels_emitted(const optics_gfx_device *d) {
    return d ? (uint64_t)atomic_load_explicit(&d->labels_emitted, memory_order_relaxed) : 0u;
}

void optics_gfx_vk_cmd_end_label(optics_gfx_device *d, VkCommandBuffer cmd) {
    if (!d || cmd == VK_NULL_HANDLE)
        return;
    if ((d->observe.capabilities & (uint32_t)OPTICS_GFX_OBSERVE_PASS_LABELS) == 0)
        return;
    if (!d->pfn_cmd_end_label || !d->has_debug_utils)
        return;
    d->pfn_cmd_end_label(cmd);
}

void optics_gfx_vk_set_name(optics_gfx_device *d, VkObjectType type, uint64_t handle,
                            const char *name) {
    if (!d || !name || handle == 0 || !d->pfn_set_name)
        return;
    VkDebugUtilsObjectNameInfoEXT ni = {
        .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT,
        .objectType = type,
        .objectHandle = handle,
        .pObjectName = name,
    };
    d->pfn_set_name(d->device, &ni);
}

VkResult optics_gfx_vk_wait_idle(optics_gfx_device *d, uint64_t *completed) {
    /* vkDeviceWaitIdle is host access to every queue, so the Vulkan
     * threading rules require it to be externally synchronised with
     * vkQueueSubmit2. queue_lock already serialises all submits; hold it
     * across the wait. Without this, a wait racing a concurrent submit
     * faults inside the driver (observed as an ANV double-free in
     * anv_async_submit_fini). The lock is released before touching the
     * retire watermark so no queue_lock -> retire_lock ordering arises. */
    optics_gfx_platform_mutex_lock(&d->queue_lock);
    VkResult result = vkDeviceWaitIdle(d->device);
    if (result == VK_SUCCESS && completed)
        *completed = atomic_load_explicit(&d->submit_serial, memory_order_acquire);
    optics_gfx_platform_mutex_unlock(&d->queue_lock);
    return result;
}

optics_gfx_result optics_gfx_device_wait_idle(const optics_gfx_device *d) {
    if (!d)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_device *mut = (optics_gfx_device *)d;
    uint64_t completed = 0;
    VkResult result = optics_gfx_vk_wait_idle(mut, &completed);
    if (result == VK_ERROR_DEVICE_LOST)
        return OPTICS_GFX_ERROR_DEVICE_LOST;
    if (result == VK_ERROR_OUT_OF_HOST_MEMORY || result == VK_ERROR_OUT_OF_DEVICE_MEMORY)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    if (result != VK_SUCCESS)
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;

    /* A new submit may already have acquired queue_lock. Reclaim only
     * through the serial captured under that lock, including resources
     * released while recycling the completed uploads. */
    optics_gfx_vk_note_graphics_completed(mut, completed);
    optics_gfx_vk_upload_pending_drain(mut);
    optics_gfx_device_sweep_retire(mut);
    return OPTICS_GFX_OK;
}

uint64_t optics_gfx_vk_note_graphics_submission(optics_gfx_device *d) {
    /* Callers hold queue_lock around vkQueueSubmit2, so serials are
     * assigned in true queue order. */
    return atomic_fetch_add_explicit(&d->submit_serial, 1u, memory_order_acq_rel) + 1u;
}

void optics_gfx_vk_note_graphics_completed(optics_gfx_device *d, uint64_t serial) {
    uint64_t completed = atomic_load_explicit(&d->completed_serial, memory_order_acquire);
    while (completed < serial &&
           !atomic_compare_exchange_weak_explicit(&d->completed_serial, &completed, serial,
                                                  memory_order_acq_rel, memory_order_acquire)) {
    }
    optics_gfx_device_sweep_retire(d);
}

/* True while any surface on this device is between begin_frame and submit.
 *
 * A release that happens during recording must assume the recording frame may
 * already reference the resource, so its retire tag has to cover that frame's
 * submission. With no recording frame nothing can still reference it. */
static bool device_has_recording_frame(const optics_gfx_device *d) {
    return atomic_load_explicit(&d->recording_frames, memory_order_acquire) != 0u;
}

/* Tag `z` one past the current submission serial and append it to the
 * retire FIFO. Tagging under the lock keeps list order non-decreasing
 * even when releases race on different threads. Batches submitted before
 * this release carry serials <= submit_serial; a frame that is still
 * recording (and may have referenced the resource earlier this frame)
 * gets the *next* serial, so tag one past the counter to cover it. Later
 * batches cannot reference the resource — its refcount reached zero, so
 * no live reference remains to be recorded.
 *
 * The `+ 1` covers a recording frame only. A device with no frame in
 * recording state has nothing that could still reference the resource, so the
 * tag is the current serial and the release becomes reclaimable as soon as every
 * submission has completed — which is exactly what optics_gfx_device_wait_idle
 * establishes. Without that distinction a host that released its last material
 * and waited for idle kept the memory until it submitted another (empty) frame,
 * making wait_idle an unreliable reclamation point.
 *
 * Backpressure: the FIFO holds real GPU memory alive, so it has a hard
 * entry bound (OPTICS_GFX_RETIRE_MAX_PENDING). The bound is only reachable
 * when the watermark is frozen — the host stopped submitting frames (or
 * no fence ever completes) while resources keep being released. Passing
 * the bound forces a full drain: wait for the queue, advance the
 * watermark, destroy everything. That stall is deliberate and strictly
 * better than the alternative (unbounded GPU memory growth while the
 * host is idle), and the normal path never comes near it: with frames
 * in flight the watermark advances every begin_frame and the queue
 * holds at most a few frames' worth of releases. */
static void zombie_park(optics_gfx_device *d, optics_gfx_retire_zombie *z) {
    uint32_t pending;
    z->next = nullptr;
    bool recording = device_has_recording_frame(d);
    optics_gfx_platform_mutex_lock(&d->retire_lock);
    z->retire_after =
        atomic_load_explicit(&d->submit_serial, memory_order_acquire) + (recording ? 1u : 0u);
    *d->retire_tail = z;
    d->retire_tail = &z->next;
    d->retire_pending++;
    pending = d->retire_pending;
    optics_gfx_platform_mutex_unlock(&d->retire_lock);

    if (pending >= OPTICS_GFX_RETIRE_MAX_PENDING) {
        /* Keep submissions excluded through the sweep. A plain
         * optics_gfx_device_wait_idle() only advances completed_serial to the
         * latest submitted batch, while zombies are deliberately tagged one
         * serial beyond it to cover a frame that is still recording. At the
         * hard bound we take the documented slow path: no resource whose
         * refcount reached zero may remain referenced by a recording frame,
         * so after the device is idle the whole parked set is safe to drain.
         * zombie_park releases retire_lock before reaching this point, so the
         * queue_lock -> retire_lock order below has no inverse in this path. */
        optics_gfx_platform_mutex_lock(&d->queue_lock);
        vkDeviceWaitIdle(d->device);
        optics_gfx_vk_note_graphics_completed(
            d, atomic_load_explicit(&d->submit_serial, memory_order_acquire));
        optics_gfx_device_drain_retire(d);
        optics_gfx_platform_mutex_unlock(&d->queue_lock);
    }
}

/* These ledger rows count handles. The memory allocator tracks bytes. */
#define OPTICS_GFX_VK_OBJECT_ACQUIRE(d_, kind_)                                                    \
    OPTICS_GFX_OBSERVE_ACQUIRE((d_), OPTICS_GFX_SCOPE_DEVICE, OPTICS_GFX_LIFETIME_CONTEXT,         \
                               (kind_), "gfx/core", 0, OPTICS_GFX_SITE_VK_PIPELINE)
#define OPTICS_GFX_VK_OBJECT_RELEASE(d_, kind_)                                                    \
    OPTICS_GFX_OBSERVE_RELEASE((d_), OPTICS_GFX_SCOPE_DEVICE, (kind_), "gfx/core", 0)

VkResult optics_gfx_vk_create_graphics_pipeline(optics_gfx_device *d,
                                                const VkGraphicsPipelineCreateInfo *info,
                                                VkPipeline *out) {
    VkPipeline handle;
    optics_gfx_device_vk_pipeline_cache_lock(d);
    VkResult result =
        vkCreateGraphicsPipelines(d->device, d->pipeline_cache, 1, info, nullptr, &handle);
    optics_gfx_device_vk_pipeline_cache_unlock(d);
    if (result == VK_SUCCESS)
        OPTICS_GFX_VK_OBJECT_ACQUIRE(d, "vk_pipeline");
    *out = result == VK_SUCCESS ? handle : VK_NULL_HANDLE;
    return result;
}

VkResult optics_gfx_vk_create_compute_pipeline(optics_gfx_device *d,
                                               const VkComputePipelineCreateInfo *info,
                                               VkPipeline *out) {
    VkPipeline handle;
    optics_gfx_device_vk_pipeline_cache_lock(d);
    VkResult result =
        vkCreateComputePipelines(d->device, d->pipeline_cache, 1, info, nullptr, &handle);
    optics_gfx_device_vk_pipeline_cache_unlock(d);
    if (result == VK_SUCCESS)
        OPTICS_GFX_VK_OBJECT_ACQUIRE(d, "vk_pipeline");
    *out = result == VK_SUCCESS ? handle : VK_NULL_HANDLE;
    return result;
}

void optics_gfx_vk_pipeline_object_destroyed(optics_gfx_device *d, VkPipeline pipeline) {
    if (!d || pipeline == VK_NULL_HANDLE)
        return;
    vkDestroyPipeline(d->device, pipeline, nullptr);
    OPTICS_GFX_VK_OBJECT_RELEASE(d, "vk_pipeline");
}

VkResult optics_gfx_vk_create_pipeline_layout(optics_gfx_device *d,
                                              const VkPipelineLayoutCreateInfo *info,
                                              VkPipelineLayout *out) {
    VkPipelineLayout handle;
    VkResult result = vkCreatePipelineLayout(d->device, info, nullptr, &handle);
    if (result == VK_SUCCESS)
        OPTICS_GFX_VK_OBJECT_ACQUIRE(d, "vk_layout");
    *out = result == VK_SUCCESS ? handle : VK_NULL_HANDLE;
    return result;
}

void optics_gfx_vk_layout_object_destroyed(optics_gfx_device *d, VkPipelineLayout layout) {
    if (!d || layout == VK_NULL_HANDLE)
        return;
    vkDestroyPipelineLayout(d->device, layout, nullptr);
    OPTICS_GFX_VK_OBJECT_RELEASE(d, "vk_layout");
}

VkResult optics_gfx_vk_create_command_pool(optics_gfx_device *d,
                                           const VkCommandPoolCreateInfo *info,
                                           VkCommandPool *out) {
    VkCommandPool handle;
    VkResult result = vkCreateCommandPool(d->device, info, nullptr, &handle);
    if (result == VK_SUCCESS)
        OPTICS_GFX_VK_OBJECT_ACQUIRE(d, "vk_cmd");
    *out = result == VK_SUCCESS ? handle : VK_NULL_HANDLE;
    return result;
}

void optics_gfx_vk_cmd_object_destroyed(optics_gfx_device *d, VkCommandPool pool) {
    if (!d || pool == VK_NULL_HANDLE)
        return;
    /* Destroying a pool frees the command buffers allocated from it, which is why
     * the row counts pools and not buffers. */
    vkDestroyCommandPool(d->device, pool, nullptr);
    OPTICS_GFX_VK_OBJECT_RELEASE(d, "vk_cmd");
}

VkResult optics_gfx_vk_create_fence(optics_gfx_device *d, const VkFenceCreateInfo *info,
                                    VkFence *out) {
    VkFence handle;
    VkResult result = vkCreateFence(d->device, info, nullptr, &handle);
    if (result == VK_SUCCESS)
        OPTICS_GFX_VK_OBJECT_ACQUIRE(d, "vk_fence");
    *out = result == VK_SUCCESS ? handle : VK_NULL_HANDLE;
    return result;
}

void optics_gfx_vk_fence_object_destroyed(optics_gfx_device *d, VkFence fence) {
    if (!d || fence == VK_NULL_HANDLE)
        return;
    vkDestroyFence(d->device, fence, nullptr);
    OPTICS_GFX_VK_OBJECT_RELEASE(d, "vk_fence");
}

VkResult optics_gfx_vk_create_semaphore(optics_gfx_device *d, const VkSemaphoreCreateInfo *info,
                                        VkSemaphore *out) {
    VkSemaphore handle;
    VkResult result = vkCreateSemaphore(d->device, info, nullptr, &handle);
    if (result == VK_SUCCESS)
        OPTICS_GFX_VK_OBJECT_ACQUIRE(d, "vk_fence");
    *out = result == VK_SUCCESS ? handle : VK_NULL_HANDLE;
    return result;
}

void optics_gfx_vk_semaphore_object_destroyed(optics_gfx_device *d, VkSemaphore semaphore) {
    if (!d || semaphore == VK_NULL_HANDLE)
        return;
    vkDestroySemaphore(d->device, semaphore, nullptr);
    OPTICS_GFX_VK_OBJECT_RELEASE(d, "vk_fence");
}

VkResult optics_gfx_vk_create_query_pool(optics_gfx_device *d, const VkQueryPoolCreateInfo *info,
                                         VkQueryPool *out) {
    VkQueryPool handle;
    VkResult result = vkCreateQueryPool(d->device, info, nullptr, &handle);
    if (result == VK_SUCCESS)
        OPTICS_GFX_VK_OBJECT_ACQUIRE(d, "vk_query");
    *out = result == VK_SUCCESS ? handle : VK_NULL_HANDLE;
    return result;
}

void optics_gfx_vk_query_object_destroyed(optics_gfx_device *d, VkQueryPool pool) {
    if (!d || pool == VK_NULL_HANDLE)
        return;
    vkDestroyQueryPool(d->device, pool, nullptr);
    OPTICS_GFX_VK_OBJECT_RELEASE(d, "vk_query");
}

VkResult optics_gfx_vk_create_swapchain(optics_gfx_device *d, const VkSwapchainCreateInfoKHR *info,
                                        VkSwapchainKHR *out) {
    VkSwapchainKHR handle;
    VkResult result = vkCreateSwapchainKHR(d->device, info, nullptr, &handle);
    if (result == VK_SUCCESS)
        OPTICS_GFX_VK_OBJECT_ACQUIRE(d, "vk_swapchain");
    *out = result == VK_SUCCESS ? handle : VK_NULL_HANDLE;
    return result;
}

void optics_gfx_vk_swapchain_object_destroyed(optics_gfx_device *d, VkSwapchainKHR swapchain) {
    if (!d || swapchain == VK_NULL_HANDLE)
        return;
    vkDestroySwapchainKHR(d->device, swapchain, nullptr);
    OPTICS_GFX_VK_OBJECT_RELEASE(d, "vk_swapchain");
}

void optics_gfx_vk_retire_pipeline(optics_gfx_device *d, VkPipeline pipeline) {
    if (!d || pipeline == VK_NULL_HANDLE)
        return;
    optics_gfx_retire_zombie *z = optics_gfx_internal_alloc(d, sizeof(*z));
    if (!z) {
        /* OOM fallback mirrors the image path: block, then destroy. */
        (void)optics_gfx_vk_wait_idle(d, nullptr);
        optics_gfx_vk_pipeline_object_destroyed(d, pipeline);
        return;
    }
    memset(z, 0, sizeof *z);
    z->pipeline = pipeline;
    z->bindless = OPTICS_GFX_BINDLESS_INVALID;
    z->bindless_chroma = OPTICS_GFX_BINDLESS_INVALID;
    z->bindless_storage = OPTICS_GFX_BINDLESS_INVALID;
    zombie_park(d, z);
}

void optics_gfx_device_retire_image(optics_gfx_device *d, const optics_gfx_vk_image_parts *parts) {
    optics_gfx_retire_zombie *z = optics_gfx_internal_alloc(d, sizeof(*z));
    if (!z) {
        /* Nowhere safe to park the pieces: the queue may still reference
         * them, but leaking the wrapper must not leak the GPU objects.
         * Blocking here is the lesser evil and only reachable on OOM. */
        (void)optics_gfx_vk_wait_idle(d, nullptr);
        const uint32_t slots[] = {parts->bindless, parts->bindless_chroma, parts->bindless_storage};
        for (size_t i = 0; i < sizeof slots / sizeof slots[0]; ++i) {
            if (slots[i] != OPTICS_GFX_BINDLESS_INVALID)
                optics_gfx_bindless_release(d, slots[i]);
        }
        if (parts->view)
            vkDestroyImageView(d->device, parts->view, nullptr);
        if (parts->view_chroma)
            vkDestroyImageView(d->device, parts->view_chroma, nullptr);
        if (parts->image)
            vkDestroyImage(d->device, parts->image, nullptr);
        if (parts->image_chroma)
            vkDestroyImage(d->device, parts->image_chroma, nullptr);
        if (parts->alloc.memory) {
            optics_gfx_vk_alloc copy = parts->alloc;
            optics_gfx_vk_deallocate(d, &copy); /* releases its own ledger row */
        }
        for (uint32_t i = 0; i < OPTICS_GFX_VK_MAX_MEMORY_PLANES; ++i) {
            if (parts->imported_memory[i])
                vkFreeMemory(d->device, parts->imported_memory[i], nullptr);
        }
        if (parts->imported_size)
            optics_gfx_vk_allocator_unnote_external(d, parts->imported_size);
        return;
    }
    z->view = parts->view;
    z->view_chroma = parts->view_chroma;
    z->image = parts->image;
    z->image_chroma = parts->image_chroma;
    z->alloc = parts->alloc;
    memcpy(z->imported_memory, parts->imported_memory, sizeof z->imported_memory);
    z->imported_size = parts->imported_size;
    z->bindless = parts->bindless;
    z->bindless_chroma = parts->bindless_chroma;
    z->bindless_storage = parts->bindless_storage;
    zombie_park(d, z);
}

void optics_gfx_device_retire_buffer(optics_gfx_device *d, VkBuffer buffer,
                                     const optics_gfx_vk_alloc *alloc) {
    optics_gfx_retire_zombie *z = optics_gfx_internal_alloc(d, sizeof(*z));
    if (!z) {
        /* Same OOM trade-off as optics_gfx_device_retire_image: block until
         * the queue is idle rather than leak the GPU objects. */
        (void)optics_gfx_vk_wait_idle(d, nullptr);
        if (buffer)
            vkDestroyBuffer(d->device, buffer, nullptr);
        if (alloc && alloc->memory) {
            optics_gfx_vk_alloc copy = *alloc;
            optics_gfx_vk_deallocate(d, &copy);
        }
        return;
    }
    z->buffer = buffer;
    z->alloc = alloc ? *alloc : (optics_gfx_vk_alloc){};
    z->bindless = OPTICS_GFX_BINDLESS_INVALID;
    z->bindless_chroma = OPTICS_GFX_BINDLESS_INVALID;
    z->bindless_storage = OPTICS_GFX_BINDLESS_INVALID;
    zombie_park(d, z);
}

void optics_gfx_device_retire_sampler(optics_gfx_device *d, VkSampler sampler, uint32_t bindless) {
    optics_gfx_retire_zombie *z = optics_gfx_internal_alloc(d, sizeof(*z));
    if (!z) {
        /* Same OOM trade-off as optics_gfx_device_retire_image: block until
         * the queue is idle rather than leak the GPU objects. */
        (void)optics_gfx_vk_wait_idle(d, nullptr);
        if (bindless != OPTICS_GFX_BINDLESS_INVALID)
            optics_gfx_vk_bindless_reclaim(d, bindless);
        if (sampler)
            vkDestroySampler(d->device, sampler, nullptr);
        return;
    }
    z->sampler = sampler;
    z->bindless = bindless;
    z->bindless_chroma = OPTICS_GFX_BINDLESS_INVALID;
    z->bindless_storage = OPTICS_GFX_BINDLESS_INVALID;
    zombie_park(d, z);
}

static void zombie_destroy(optics_gfx_device *d, optics_gfx_retire_zombie *z) {
    /* The ledger is settled here, not at the release call: a retired object
     * is no longer owned by the resource but is still allocated, so counting
     * it out at release time would let the ledger claim the device drained
     * while the GPU memory is provably still held. That is the difference
     * between a leak report and a lie (ADR-0129 decision 3). */
    if (z->bindless != OPTICS_GFX_BINDLESS_INVALID)
        optics_gfx_vk_bindless_reclaim(d, z->bindless);
    if (z->bindless_chroma != OPTICS_GFX_BINDLESS_INVALID)
        optics_gfx_bindless_release(d, z->bindless_chroma);
    if (z->bindless_storage != OPTICS_GFX_BINDLESS_INVALID)
        optics_gfx_bindless_release(d, z->bindless_storage);
    if (z->view)
        vkDestroyImageView(d->device, z->view, nullptr);
    if (z->view_chroma)
        vkDestroyImageView(d->device, z->view_chroma, nullptr);
    if (z->image)
        vkDestroyImage(d->device, z->image, nullptr);
    if (z->image_chroma)
        vkDestroyImage(d->device, z->image_chroma, nullptr);
    if (z->buffer)
        vkDestroyBuffer(d->device, z->buffer, nullptr);
    if (z->sampler)
        vkDestroySampler(d->device, z->sampler, nullptr);
    if (z->pipeline)
        optics_gfx_vk_pipeline_object_destroyed(d, z->pipeline);
    if (z->alloc.memory)
        optics_gfx_vk_deallocate(d, &z->alloc); /* releases its own ledger row */
    for (uint32_t i = 0; i < OPTICS_GFX_VK_MAX_MEMORY_PLANES; ++i) {
        if (z->imported_memory[i])
            vkFreeMemory(d->device, z->imported_memory[i], nullptr);
    }
    if (z->imported_size)
        optics_gfx_vk_allocator_unnote_external(d, z->imported_size);
    optics_gfx_internal_free(d, z);
}

static void sweep_retire_below(optics_gfx_device *d, uint64_t completed) {
    optics_gfx_platform_mutex_lock(&d->retire_lock);
    optics_gfx_retire_zombie *last_ready = nullptr;
    for (optics_gfx_retire_zombie *z = d->retire_head; z && z->retire_after <= completed;
         z = z->next) {
        last_ready = z;
        d->retire_pending--;
    }
    optics_gfx_retire_zombie *ready = nullptr;
    if (last_ready) {
        ready = d->retire_head;
        d->retire_head = last_ready->next;
        last_ready->next = nullptr;
        if (!d->retire_head)
            d->retire_tail = &d->retire_head;
    }
    optics_gfx_platform_mutex_unlock(&d->retire_lock);
    while (ready) {
        optics_gfx_retire_zombie *next = ready->next;
        zombie_destroy(d, ready);
        ready = next;
    }
}

void optics_gfx_device_sweep_retire(optics_gfx_device *d) {
    sweep_retire_below(d, atomic_load_explicit(&d->completed_serial, memory_order_acquire));
}

void optics_gfx_device_drain_retire(optics_gfx_device *d) {
    sweep_retire_below(d, UINT64_MAX);
}
