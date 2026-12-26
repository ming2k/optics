/* Transient command pools and staging buffers are recycled only when
 * the associated fence has signalled. The transfer commands live in upload.c. */
#include "frame.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Submit `cmd` on `queue` with optional wait/signal semaphores, then wait on a
 * fresh fence. A finite timeout is still reported to the caller, but before
 * returning we wait the queue idle so every object referenced by the submit is
 * safe to destroy. This trades a potentially longer stall on a wedged driver
 * for correct Vulkan object lifetimes; a future asynchronous retire queue can
 * restore strict timeout latency without reintroducing use-after-submit. */
VkResult optics_gfx_vk_submit_and_wait(optics_gfx_device *d, VkQueue queue, VkCommandBuffer cmd,
                                       VkSemaphore wait_sem, VkPipelineStageFlags2 wait_stage,
                                       VkSemaphore signal_sem, VkPipelineStageFlags2 signal_stage) {
    VkFence fence = VK_NULL_HANDLE;
    VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkResult fr = vkCreateFence(d->device, &fci, nullptr, &fence);
    if (fr != VK_SUCCESS)
        return fr;
    optics_gfx_vk_fence_object_created(d, fence);

    VkSemaphoreSubmitInfo wait_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = wait_sem,
        .stageMask = wait_stage,
    };
    VkSemaphoreSubmitInfo signal_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = signal_sem,
        .stageMask = signal_stage,
    };
    VkCommandBufferSubmitInfo cbsi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
        .commandBuffer = cmd,
    };
    VkSubmitInfo2 si = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .waitSemaphoreInfoCount = wait_sem ? 1 : 0,
        .pWaitSemaphoreInfos = wait_sem ? &wait_info : nullptr,
        .signalSemaphoreInfoCount = signal_sem ? 1 : 0,
        .pSignalSemaphoreInfos = signal_sem ? &signal_info : nullptr,
        .commandBufferInfoCount = 1,
        .pCommandBufferInfos = &cbsi,
    };
    optics_gfx_platform_mutex_lock(&d->queue_lock);
    VkResult vr = vkQueueSubmit2(queue, 1, &si, fence);
    /* Graphics-queue batches retire every earlier batch in FIFO order;
     * remember this one's serial so the fence wait below can raise the
     * retire watermark. Transfer-queue submissions are unordered against
     * graphics work and must not move that watermark. */
    uint64_t graphics_serial = 0;
    if (vr == VK_SUCCESS && queue == d->graphics_queue)
        graphics_serial = optics_gfx_vk_note_graphics_submission(d);
    optics_gfx_platform_mutex_unlock(&d->queue_lock);
    if (vr == VK_SUCCESS) {
        vr = vkWaitForFences(d->device, 1, &fence, VK_TRUE, OPTICS_GFX_DEFAULT_FRAME_TIMEOUT_NS);
        if (vr == VK_SUCCESS && graphics_serial)
            optics_gfx_vk_note_graphics_completed(d, graphics_serial);
        if (vr != VK_SUCCESS && vr != VK_ERROR_DEVICE_LOST) {
            VkResult wait_result = vr;
            optics_gfx_platform_mutex_lock(&d->queue_lock);
            VkResult idle = vkQueueWaitIdle(queue);
            optics_gfx_platform_mutex_unlock(&d->queue_lock);
            if (idle == VK_SUCCESS && graphics_serial)
                optics_gfx_vk_note_graphics_completed(d, graphics_serial);
            /* Preserve timeout/error semantics once completion is proven. If
             * idle itself fails, surface the stronger backend/device error. */
            vr = idle == VK_SUCCESS ? wait_result : idle;
        }
    }
    optics_gfx_vk_fence_object_destroyed(d, fence);
    return vr;
}

/* Convenience for the common single-queue case. */
VkResult optics_gfx_vk_submit_one_shot_and_wait(optics_gfx_device *d, VkCommandBuffer cmd) {
    return optics_gfx_vk_submit_and_wait(d, d->graphics_queue, cmd, VK_NULL_HANDLE, 0,
                                         VK_NULL_HANDLE, 0);
}

optics_gfx_result optics_gfx_vk_submit_result(VkResult vr) {
    if (vr == VK_SUCCESS)
        return OPTICS_GFX_OK;
    if (vr == VK_TIMEOUT)
        return OPTICS_GFX_ERROR_TIMEOUT;
    if (vr == VK_ERROR_DEVICE_LOST)
        return OPTICS_GFX_ERROR_DEVICE_LOST;
    if (vr == VK_ERROR_OUT_OF_HOST_MEMORY || vr == VK_ERROR_OUT_OF_DEVICE_MEMORY)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    return OPTICS_GFX_ERROR_BACKEND_FAILURE;
}

/* ------------------------------------------------------------------ */
/*  Transient command pool cache                                      */
/*                                                                    */
/*  One-shot submissions used to pay a vkCreateCommandPool +           */
/*  vkDestroyCommandPool pair apiece; the text atlas flush hits this   */
/*  path every frame a new glyph appears. Idle pools are parked on the */
/*  device — with their command buffers freed, then reset — and       */
/*  handed out by queue family. Mirrors the staging-buffer cache        */
/*  below: a checked-out pool is owned by the caller and comes back    */
/*  only once the GPU provably retired every batch recorded from it    */
/*  (the pending-upload fence, or never-submitted failure paths), so   */
/*  the reset on return can never clobber in-flight commands. The      */
/*  idle list shares staging_lock (a leaf lock taken by the same       */
/*  recycle paths) and is drained at device teardown by               */
/*  optics_gfx_vk_staging_pool_destroy. Command buffers allocated from a     */
/*  cached pool are freed before the pool is parked: a reset pool      */
/*  keeps its allocated buffers alive, and re-allocating on re-acquire */
/*  then grows per-buffer driver state without bound on Intel ANV.     */
/* ------------------------------------------------------------------ */

/* Most pools parked idle before returns destroy instead of caching.
 * One per queue family covers steady state; the cap only bounds
 * bursty concurrent one-shot uploads. */
#define OPTICS_GFX_VK_TRANSIENT_POOL_CACHE_CAP 8u

/* Each pool owns one command buffer. Free it before resetting the pool
 * to avoid accumulating driver-side state across reuses. */
void optics_gfx_vk_recycle_transient_cmd(optics_gfx_device *d, VkCommandPool pool, uint32_t family,
                                         VkCommandBuffer cmd) {
    if (!pool)
        return;
    if (cmd)
        vkFreeCommandBuffers(d->device, pool, 1, &cmd);
    if (family == UINT32_MAX) {
        optics_gfx_vk_cmd_object_destroyed(d, pool);
        return;
    }
    vkResetCommandPool(d->device, pool, 0);
    optics_gfx_transient_pool *e = optics_gfx_internal_alloc(d, sizeof(*e));
    if (!e) {
        optics_gfx_vk_cmd_object_destroyed(d, pool);
        return;
    }
    e->pool = pool;
    e->family = family;
    optics_gfx_platform_mutex_lock(&d->staging_lock);
    if (d->transient_pool_idle_count >= OPTICS_GFX_VK_TRANSIENT_POOL_CACHE_CAP) {
        optics_gfx_platform_mutex_unlock(&d->staging_lock);
        optics_gfx_internal_free(d, e);
        optics_gfx_vk_cmd_object_destroyed(d, pool);
        return;
    }
    e->next = d->transient_pool_idle;
    d->transient_pool_idle = e;
    d->transient_pool_idle_count++;
    optics_gfx_platform_mutex_unlock(&d->staging_lock);
}

/* Pop an idle pool created for `family`, VK_NULL_HANDLE when none is
 * parked. Returned pools are already reset. */
static VkCommandPool transient_pool_acquire(optics_gfx_device *d, uint32_t family) {
    optics_gfx_platform_mutex_lock(&d->staging_lock);
    for (optics_gfx_transient_pool **pp = &d->transient_pool_idle; *pp; pp = &(*pp)->next) {
        if ((*pp)->family != family)
            continue;
        optics_gfx_transient_pool *e = *pp;
        *pp = e->next;
        d->transient_pool_idle_count--;
        optics_gfx_platform_mutex_unlock(&d->staging_lock);
        VkCommandPool pool = e->pool;
        optics_gfx_internal_free(d, e);
        return pool;
    }
    optics_gfx_platform_mutex_unlock(&d->staging_lock);
    return VK_NULL_HANDLE;
}

/* Teardown only (device idle): destroy every parked pool. Called from
 * optics_gfx_vk_staging_pool_destroy, which device teardown already runs. */
static void transient_pool_cache_destroy(optics_gfx_device *d) {
    optics_gfx_transient_pool *idle = d->transient_pool_idle;
    d->transient_pool_idle = nullptr;
    d->transient_pool_idle_count = 0;
    while (idle) {
        optics_gfx_transient_pool *next = idle->next;
        optics_gfx_vk_cmd_object_destroyed(d, idle->pool);
        optics_gfx_internal_free(d, idle);
        idle = next;
    }
}

/* Allocate a transient pool + one primary command buffer on the
 * given queue family; the pool is reused from the device cache when
 * one is parked for the family. Out params zeroed on failure. The
 * returned pool is caller-owned exactly like a fresh one: the caller
 * either destroys it or returns it through the pending-upload
 * recycle. */
VkResult optics_gfx_vk_new_transient_cmd(optics_gfx_device *d, uint32_t family,
                                         VkCommandPool *out_pool, VkCommandBuffer *out_cmd) {
    *out_pool = transient_pool_acquire(d, family);
    *out_cmd = VK_NULL_HANDLE;
    if (*out_pool == VK_NULL_HANDLE) {
        VkCommandPoolCreateInfo pci = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .queueFamilyIndex = family,
            .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
        };
        VkResult vr = vkCreateCommandPool(d->device, &pci, nullptr, out_pool);
        if (vr != VK_SUCCESS)
            return vr;
        optics_gfx_vk_cmd_object_created(d, *out_pool);
    }
    VkCommandBufferAllocateInfo cbai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = *out_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    VkResult vr = vkAllocateCommandBuffers(d->device, &cbai, out_cmd);
    if (vr != VK_SUCCESS) {
        optics_gfx_vk_cmd_object_destroyed(d, *out_pool);
        *out_pool = VK_NULL_HANDLE;
        return vr;
    }
    VkCommandBufferBeginInfo cbbi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    vr = vkBeginCommandBuffer(*out_cmd, &cbbi);
    if (vr != VK_SUCCESS) {
        optics_gfx_vk_cmd_object_destroyed(d, *out_pool);
        *out_pool = VK_NULL_HANDLE;
        *out_cmd = VK_NULL_HANDLE;
        return vr;
    }
    return VK_SUCCESS;
}

/* ------------------------------------------------------------------ */
/*  Staging buffer cache                                              */
/* ------------------------------------------------------------------ */

/* Total bytes the idle staging cache may hold before releases destroy
 * instead of caching. 64 MiB bounds worst-case host memory pinned by
 * idle staging while comfortably holding a few large texture uploads. */
#define OPTICS_GFX_VK_STAGING_CACHE_CAP (64ull * 1024 * 1024)

static void staging_destroy(optics_gfx_device *d, optics_gfx_staging_buf *sb) {
    if (!sb)
        return;
    if (sb->buffer)
        vkDestroyBuffer(d->device, sb->buffer, nullptr);
    if (sb->alloc.memory)
        optics_gfx_vk_deallocate(d, &sb->alloc);
    optics_gfx_internal_free(d, sb);
}

/* Pick the best host-visible memory properties supported by the device for a
 * staging buffer without triggering speculative allocation failures or
 * polluting last-error state.
 *
 * Buffers that may be read back by the CPU — readback targets (TRANSFER_DST)
 * and persistent UploadBuffers — must prefer HOST_CACHED memory so CPU reads
 * hit normal write-back caches instead of stalling at ~140 MB/s on uncached
 * write-combining (WC) memory (e.g. Intel Arrow Lake / Meteor Lake i915). */
static VkMemoryPropertyFlags staging_memory_props(const optics_gfx_device *d,
                                                  VkBufferUsageFlags usage, bool prefer_cached) {
    const VkMemoryPropertyFlags coherent =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (!prefer_cached && !(usage & VK_BUFFER_USAGE_TRANSFER_DST_BIT))
        return coherent;
    const VkMemoryPropertyFlags cached_coherent = coherent | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    const VkMemoryPropertyFlags cached_only =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    bool has_cached_only = false;
    for (uint32_t i = 0; i < d->mem_props.memoryTypeCount; ++i) {
        VkMemoryPropertyFlags flags = d->mem_props.memoryTypes[i].propertyFlags;
        if ((flags & cached_coherent) == cached_coherent)
            return cached_coherent;
        if ((flags & cached_only) == cached_only)
            has_cached_only = true;
    }
    return has_cached_only ? cached_only : coherent;
}

static optics_gfx_result staging_acquire(optics_gfx_device *d, VkDeviceSize size,
                                         VkBufferUsageFlags usage, bool exact, bool prefer_cached,
                                         optics_gfx_staging_buf **out) {
    *out = nullptr;

    const VkMemoryPropertyFlags props = staging_memory_props(d, usage, prefer_cached);
    const bool want_cached = (props & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) != 0;

    /* Smallest-fit idle entry with matching usage and cacheability. */
    optics_gfx_platform_mutex_lock(&d->staging_lock);
    optics_gfx_staging_buf **best = nullptr;
    for (optics_gfx_staging_buf **pp = &d->staging_idle; *pp; pp = &(*pp)->next) {
        if ((*pp)->usage != usage || (*pp)->host_cached != want_cached || (*pp)->capacity < size ||
            (exact && (*pp)->capacity != size))
            continue;
        if (!best || (*pp)->capacity < (*best)->capacity)
            best = pp;
    }
    if (best) {
        optics_gfx_staging_buf *sb = *best;
        *best = sb->next;
        d->staging_idle_bytes -= sb->capacity;
        optics_gfx_platform_mutex_unlock(&d->staging_lock);
        sb->next = nullptr;
        atomic_store_explicit(&sb->refs, 1, memory_order_relaxed);
        *out = sb;
        return OPTICS_GFX_OK;
    }
    optics_gfx_platform_mutex_unlock(&d->staging_lock);

    optics_gfx_staging_buf *sb = optics_gfx_internal_alloc(d, sizeof(*sb));
    if (!sb)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    bool allocated_cached = want_cached;
    optics_gfx_result r = optics_gfx_vk_alloc_buffer(
        d, size, usage, props, /*wants_device_address=*/false, &sb->buffer, &sb->alloc);
    if (r == OPTICS_GFX_ERROR_UNSUPPORTED &&
        props != (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
        allocated_cached = false;
        r = optics_gfx_vk_alloc_buffer(d, size, usage,
                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                           VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                       /*wants_device_address=*/false, &sb->buffer, &sb->alloc);
    }
    if (r != OPTICS_GFX_OK) {
        optics_gfx_internal_free(d, sb);
        return r;
    }
    atomic_init(&sb->refs, 1);
    sb->capacity = size;
    sb->usage = usage;
    sb->host_cached = allocated_cached;
    sb->next = nullptr;
    /* Ledger-derived name (ADR-0132). Staging buffers are pooled and reused,
     * so the per-instance name is what makes one distinguishable from another
     * in a capture; the size is already in the ledger's byte column. */
    optics_gfx_vk_set_name_from_ledger(d, VK_OBJECT_TYPE_BUFFER, (uint64_t)sb->buffer,
                                       OPTICS_GFX_SCOPE_DEVICE, "vk_staging", "gfx/core");
    *out = sb;
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_vk_staging_acquire(optics_gfx_device *d, VkDeviceSize size,
                                                VkBufferUsageFlags usage,
                                                optics_gfx_staging_buf **out) {
    return staging_acquire(d, size, usage, false, false, out);
}

void optics_gfx_vk_staging_release(optics_gfx_device *d, optics_gfx_staging_buf *sb) {
    if (!sb || atomic_fetch_sub_explicit(&sb->refs, 1, memory_order_acq_rel) != 1)
        return;
    optics_gfx_platform_mutex_lock(&d->staging_lock);
    if (d->staging_idle_bytes + sb->capacity > OPTICS_GFX_VK_STAGING_CACHE_CAP) {
        optics_gfx_platform_mutex_unlock(&d->staging_lock);
        staging_destroy(d, sb);
        return;
    }
    sb->next = d->staging_idle;
    d->staging_idle = sb;
    d->staging_idle_bytes += sb->capacity;
    optics_gfx_platform_mutex_unlock(&d->staging_lock);
}

void optics_gfx_vk_staging_pool_destroy(optics_gfx_device *d) {
    optics_gfx_staging_buf *idle = d->staging_idle;
    d->staging_idle = nullptr;
    d->staging_idle_bytes = 0;
    while (idle) {
        optics_gfx_staging_buf *next = idle->next;
        staging_destroy(d, idle);
        idle = next;
    }
    /* Same lifetime as the idle staging entries: device is idle, so
     * parked transient pools are safe to destroy too. */
    transient_pool_cache_destroy(d);
    for (uint32_t i = 0; i < d->oneshot_slot_count; ++i) {
        if (d->oneshot_slots[i].pool)
            optics_gfx_vk_cmd_object_destroyed(d, d->oneshot_slots[i].pool);
    }
    optics_gfx_internal_free(d, d->oneshot_slots);
    d->oneshot_slots = nullptr;
    d->oneshot_slot_count = 0;
}

/* ------------------------------------------------------------------ */
/*  Deferred upload retirement                                        */
/*                                                                    */
/*  One-shot uploads and flushed batches never block the caller on a   */
/*  fence: the copy is submitted with a fence and everything the batch */
/*  references (staging buffers, command pools, QFOT semaphores) is    */
/*  parked on d->upload_pending_head. Queue submission order alone     */
/*  makes the copies visible to later same-queue work (frames,         */
/*  readback), so no wait is needed for correctness — only for buffer  */
/*  reuse, which the fence + lazy sweep below provide.                 */
/* ------------------------------------------------------------------ */

/* Recycle the resources of one upload batch whose fence has signaled
 * (or that was never submitted). fence may be VK_NULL_HANDLE. Pools
 * with a known queue family return to the transient pool cache (the
 * fence proves their batches retired); the rest are destroyed. The
 * command buffers are freed first — see optics_gfx_vk_recycle_transient_cmd. */
static void upload_pending_recycle(optics_gfx_device *d, VkFence fence, VkCommandPool pool,
                                   uint32_t pool_family, VkCommandBuffer pool_cmd,
                                   VkCommandPool pool2, uint32_t pool2_family,
                                   VkCommandBuffer pool2_cmd, VkSemaphore sem,
                                   optics_gfx_staging_buf *stagings) {
    if (fence)
        optics_gfx_vk_fence_object_destroyed(d, fence);
    optics_gfx_vk_recycle_transient_cmd(d, pool, pool_family, pool_cmd);
    optics_gfx_vk_recycle_transient_cmd(d, pool2, pool2_family, pool2_cmd);
    if (sem)
        optics_gfx_vk_semaphore_object_destroyed(d, sem);
    while (stagings) {
        optics_gfx_staging_buf *next = stagings->next;
        stagings->next = nullptr;
        optics_gfx_vk_staging_release(d, stagings);
        stagings = next;
    }
}

static void pending_finish(optics_gfx_device *d, optics_gfx_upload_pending *p) {
    if (p->serial)
        optics_gfx_vk_note_graphics_completed(d, p->serial);
    upload_pending_recycle(d, p->fence, p->pool, p->pool_family, p->pool_cmd, p->pool2,
                           p->pool2_family, p->pool2_cmd, p->sem, p->stagings);
    optics_gfx_upload_timer_release(d, p->timer);
    optics_gfx_internal_free(d, p);
}

/* Non-blocking sweep: recycle every parked upload whose fence already
 * signaled. A signaled graphics-queue fence also proves every earlier
 * graphics batch complete (the queue is FIFO), so the retire watermark
 * advances with it — this is what sweeps retire-queue zombies outside
 * the frame path. The upload entry points call this so steady-state
 * operation bounds the pending list to the uploads genuinely in
 * flight. */
void optics_gfx_vk_upload_pending_sweep(optics_gfx_device *d) {
    optics_gfx_platform_mutex_lock(&d->upload_pending_lock);
    optics_gfx_upload_pending **pp = &d->upload_pending_head;
    while (*pp) {
        optics_gfx_upload_pending *p = *pp;
        if (vkGetFenceStatus(d->device, p->fence) == VK_SUCCESS) {
            *pp = p->next;
            pending_finish(d, p);
        } else {
            pp = &p->next;
        }
    }
    optics_gfx_platform_mutex_unlock(&d->upload_pending_lock);
}

optics_gfx_result optics_gfx_upload_buffer_acquire(optics_gfx_device *d,
                                                   const optics_gfx_upload_buffer_opts *opts,
                                                   optics_gfx_upload_buffer **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!d || !opts || !opts->bytes)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_staging_buf *sb;
    /* Prefer HOST_CACHED memory so callers that read back partial snapshots
     * (e.g. compositor SHM surface repair) hit normal CPU caches instead of
     * stalling on uncached WC memory. Non-coherent cached mappings are flushed
     * explicitly in `optics_gfx_vk_upload_to_image` before GPU reads. */
    optics_gfx_result r =
        staging_acquire(d, opts->bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, true, &sb);
    if (r != OPTICS_GFX_OK)
        return r;
    if (!sb->alloc.mapped) {
        optics_gfx_vk_staging_release(d, sb);
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    if (!sb->host_cached && d->log) {
        static atomic_flag wc_warned = ATOMIC_FLAG_INIT;
        if (!atomic_flag_test_and_set_explicit(&wc_warned, memory_order_relaxed)) {
            d->log(OPTICS_GFX_LOG_WARN, "gfx/upload", 0, "%s",
                   "UploadBuffer fell back to uncached host-visible memory; "
                   "CPU readbacks from retained snapshots may stall on WC reads",
                   d->log_user);
        }
    }
    sb->owner = optics_gfx_device_retain(d);
    sb->length = opts->bytes;
    memset(sb->alloc.mapped, 0, sb->length);
    *out = sb;
    return OPTICS_GFX_OK;
}

void optics_gfx_upload_buffer_release(optics_gfx_upload_buffer *buffer) {
    if (!buffer)
        return;
    optics_gfx_device *d = buffer->owner;
    optics_gfx_vk_staging_release(d, buffer);
    optics_gfx_device_release(d);
}

const void *optics_gfx_upload_buffer_data(const optics_gfx_upload_buffer *buffer) {
    return buffer ? buffer->alloc.mapped : nullptr;
}

void *optics_gfx_upload_buffer_try_write(optics_gfx_upload_buffer *buffer) {
    if (!buffer)
        return nullptr;
    if (atomic_load_explicit(&buffer->refs, memory_order_acquire) != 1)
        optics_gfx_vk_upload_pending_sweep(buffer->owner);
    return atomic_load_explicit(&buffer->refs, memory_order_acquire) == 1 ? buffer->alloc.mapped
                                                                          : nullptr;
}

void optics_gfx_vk_upload_pending_drain(optics_gfx_device *d) {
    for (;;) {
        optics_gfx_platform_mutex_lock(&d->upload_pending_lock);
        optics_gfx_upload_pending *p = d->upload_pending_head;
        /* Keep compute batches counted while diagnostics wait for them. */
        if (p && p->compute) {
            VkResult vr = vkWaitForFences(d->device, 1, &p->fence, VK_TRUE,
                                          OPTICS_GFX_DEFAULT_FRAME_TIMEOUT_NS);
            if (vr != VK_SUCCESS && vr != VK_ERROR_DEVICE_LOST) {
                optics_gfx_platform_mutex_unlock(&d->upload_pending_lock);
                return;
            }
        }
        if (p)
            d->upload_pending_head = p->next;
        optics_gfx_platform_mutex_unlock(&d->upload_pending_lock);
        if (!p)
            break;
        if (!p->compute)
            vkWaitForFences(d->device, 1, &p->fence, VK_TRUE, UINT64_MAX);
        pending_finish(d, p);
    }
}

/* Park a just-submitted upload batch for deferred retirement; the fence
 * must be the one the batch was submitted with, `serial` its graphics
 * submission serial (0 for transfer-queue batches). The pool family
 * tags let the recycle path return the pools to the transient pool
 * cache. On host OOM, wait the fence inline and recycle immediately —
 * the slow path the old code had everywhere, taken only when a small
 * allocation fails. */
static void park_upload(optics_gfx_device *d, VkFence fence, VkCommandPool pool,
                        uint32_t pool_family, VkCommandBuffer pool_cmd, VkCommandPool pool2,
                        uint32_t pool2_family, VkCommandBuffer pool2_cmd, VkSemaphore sem,
                        optics_gfx_staging_buf *stagings, uint64_t serial,
                        optics_gfx_upload_timer *timer) {
    optics_gfx_upload_pending *p = optics_gfx_internal_alloc(d, sizeof(*p));
    if (!p) {
        vkWaitForFences(d->device, 1, &fence, VK_TRUE, UINT64_MAX);
        if (serial)
            optics_gfx_vk_note_graphics_completed(d, serial);
        upload_pending_recycle(d, fence, pool, pool_family, pool_cmd, pool2, pool2_family,
                               pool2_cmd, sem, stagings);
        optics_gfx_upload_timer_release(d, timer);
        return;
    }
    *p = (optics_gfx_upload_pending){
        .timer = timer,
        .fence = fence,
        .pool = pool,
        .pool2 = pool2,
        .pool_family = pool_family,
        .pool2_family = pool2_family,
        .pool_cmd = pool_cmd,
        .pool2_cmd = pool2_cmd,
        .sem = sem,
        .stagings = stagings,
        .serial = serial,
    };
    optics_gfx_platform_mutex_lock(&d->upload_pending_lock);
    p->next = d->upload_pending_head;
    d->upload_pending_head = p;
    optics_gfx_platform_mutex_unlock(&d->upload_pending_lock);
}

void optics_gfx_vk_upload_pending_park_families(optics_gfx_device *d, VkFence fence,
                                                VkCommandPool pool, uint32_t pool_family,
                                                VkCommandBuffer pool_cmd, VkCommandPool pool2,
                                                uint32_t pool2_family, VkCommandBuffer pool2_cmd,
                                                VkSemaphore sem, optics_gfx_staging_buf *stagings,
                                                uint64_t serial) {
    park_upload(d, fence, pool, pool_family, pool_cmd, pool2, pool2_family, pool2_cmd, sem,
                stagings, serial, nullptr);
}

/* Fence + queue submission shared by every deferred upload path. On
 * success *out_fence (when non-NULL) receives a fence that signals when
 * the batch retires; on failure nothing is pending, the fence is
 * destroyed, and the caller recycles the batch's resources inline.
 * Graphics-queue submissions are assigned a retire-watermark serial
 * (*out_serial, 0 when NULL or when submitting elsewhere) in true queue
 * order; parking it lets the sweep advance the completed watermark when
 * the fence signals. */
VkResult optics_gfx_vk_submit_upload(optics_gfx_device *d, VkQueue queue, VkCommandBuffer cmd,
                                     VkSemaphore wait_sem, VkPipelineStageFlags2 wait_stage,
                                     VkSemaphore signal_sem, VkPipelineStageFlags2 signal_stage,
                                     VkFence *out_fence, uint64_t *out_serial) {
    if (out_fence)
        *out_fence = VK_NULL_HANDLE;
    if (out_serial)
        *out_serial = 0;
    VkFence fence = VK_NULL_HANDLE;
    if (out_fence) {
        VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkResult fr = vkCreateFence(d->device, &fci, nullptr, &fence);
        if (fr != VK_SUCCESS)
            return fr;
        optics_gfx_vk_fence_object_created(d, fence);
    }
    VkSemaphoreSubmitInfo wait_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = wait_sem,
        .stageMask = wait_stage,
    };
    VkSemaphoreSubmitInfo signal_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = signal_sem,
        .stageMask = signal_stage,
    };
    VkCommandBufferSubmitInfo cbsi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
        .commandBuffer = cmd,
    };
    VkSubmitInfo2 si = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .waitSemaphoreInfoCount = wait_sem ? 1 : 0,
        .pWaitSemaphoreInfos = wait_sem ? &wait_info : nullptr,
        .signalSemaphoreInfoCount = signal_sem ? 1 : 0,
        .pSignalSemaphoreInfos = signal_sem ? &signal_info : nullptr,
        .commandBufferInfoCount = 1,
        .pCommandBufferInfos = &cbsi,
    };
    optics_gfx_platform_mutex_lock(&d->queue_lock);
    VkResult vr = vkQueueSubmit2(queue, 1, &si, fence);
    uint64_t serial = 0;
    if (vr == VK_SUCCESS && queue == d->graphics_queue && out_serial)
        serial = optics_gfx_vk_note_graphics_submission(d);
    optics_gfx_platform_mutex_unlock(&d->queue_lock);
    if (vr != VK_SUCCESS) {
        if (fence)
            optics_gfx_vk_fence_object_destroyed(d, fence);
        return vr;
    }
    if (out_fence)
        *out_fence = fence;
    if (out_serial)
        *out_serial = serial;
    return VK_SUCCESS;
}

#define OPTICS_GFX_COMPUTE_MAX_PENDING 8u

VkResult optics_gfx_vk_submit_compute(optics_gfx_device *d, VkCommandPool pool,
                                      VkCommandBuffer cmd) {
    /* Allocate before submit so even host OOM leaves nothing new in flight.
     * Hold the pending lock across admission, submit and publication. This
     * keeps the bound exact across producers and prevents a concurrent
     * sweep from destroying a fence while we wait on it. */
    optics_gfx_upload_pending *p = optics_gfx_internal_alloc(d, sizeof(*p));
    if (!p)
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    *p = (optics_gfx_upload_pending){
        .compute = true,
        .pool = pool,
        .pool_family = d->graphics_family,
        .pool_cmd = cmd,
    };
    VkResult vr = VK_SUCCESS;
    optics_gfx_platform_mutex_lock(&d->upload_pending_lock);
    unsigned count = 0;
    for (optics_gfx_upload_pending **it = &d->upload_pending_head; *it; it = &(*it)->next) {
        if (!(*it)->compute || ++count < OPTICS_GFX_COMPUTE_MAX_PENDING)
            continue;
        /* Newest first. Wait only for the oldest compute batch. */
        optics_gfx_upload_pending *oldest = *it;
        vr = vkWaitForFences(d->device, 1, &oldest->fence, VK_TRUE,
                             OPTICS_GFX_DEFAULT_FRAME_TIMEOUT_NS);
        if (vr == VK_SUCCESS) {
            *it = oldest->next;
            pending_finish(d, oldest);
        }
        break;
    }
    if (vr == VK_SUCCESS)
        vr = optics_gfx_vk_submit_upload(d, d->graphics_queue, cmd, VK_NULL_HANDLE, 0,
                                         VK_NULL_HANDLE, 0, &p->fence, &p->serial);
    if (vr == VK_SUCCESS) {
        p->next = d->upload_pending_head;
        d->upload_pending_head = p;
    }
    optics_gfx_platform_mutex_unlock(&d->upload_pending_lock);
    if (vr != VK_SUCCESS)
        optics_gfx_internal_free(d, p);
    return vr;
}

/* ------------------------------------------------------------------ */
/*  Upload batch (public optics_gfx_uploads_begin / optics_gfx_uploads_flush)     */
/* ------------------------------------------------------------------ */

void optics_gfx_upload_timer_release(optics_gfx_device *d, optics_gfx_upload_timer *timer) {
    if (timer && atomic_fetch_sub_explicit(&timer->refs, 1, memory_order_acq_rel) == 1) {
        optics_gfx_vk_query_object_destroyed(d, timer->pool);
        optics_gfx_internal_free(d, timer);
    }
}

void optics_gfx_frame_timestamp_uploads(optics_gfx_frame *frame, const char *label) {
    if (!frame || !label || !frame->surface || frame->state != OPTICS_GFX_FRAME_STATE_RECORDING)
        return;
    optics_gfx_per_frame *pf = &frame->surface->frames[frame->slot];
    optics_gfx_device *d = frame->surface->device;
    if (!pf->query_pool || (pf->upload_timer && pf->upload_timer->label))
        return;
    if (!pf->upload_timer) {
        optics_gfx_upload_timer *timer = optics_gfx_internal_alloc(d, sizeof(*timer));
        if (!timer)
            return;
        VkQueryPoolCreateInfo info = {.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                                      .queryType = VK_QUERY_TYPE_TIMESTAMP,
                                      .queryCount = 2 * OPTICS_GFX_MAX_TIMESTAMPS_PER_FRAME};
        if (vkCreateQueryPool(d->device, &info, nullptr, &timer->pool) != VK_SUCCESS) {
            optics_gfx_internal_free(d, timer);
            return;
        }
        optics_gfx_vk_query_object_created(d, timer->pool);
        atomic_init(&timer->refs, 1);
        pf->upload_timer = timer;
    }
    optics_gfx_upload_timer *timer = pf->upload_timer;
    if (atomic_load_explicit(&timer->refs, memory_order_acquire) != 1) {
        optics_gfx_vk_upload_pending_sweep(d);
        if (atomic_load_explicit(&timer->refs, memory_order_acquire) != 1)
            return;
    }
    timer->count = 0;
    timer->label = label;
    vkResetQueryPool(d->device, timer->pool, 0, 2 * OPTICS_GFX_MAX_TIMESTAMPS_PER_FRAME);
}

void optics_gfx_upload_timer_collect(optics_gfx_device *d, optics_gfx_upload_timer *timer,
                                     optics_gfx_timestamp_result *result) {
    if (timer->count > OPTICS_GFX_MAX_TIMESTAMPS_PER_FRAME)
        return;
    if (timer->count) {
        optics_gfx_vk_upload_pending_sweep(d);
        if (atomic_load_explicit(&timer->refs, memory_order_acquire) != 1)
            return;
        uint64_t raw[2 * OPTICS_GFX_MAX_TIMESTAMPS_PER_FRAME];
        if (vkGetQueryPoolResults(d->device, timer->pool, 0, 2 * timer->count, sizeof(raw), raw,
                                  sizeof(raw[0]), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS)
            return;
        for (uint32_t i = 0; i < timer->count; ++i)
            result->ms += optics_gfx_timestamp_ms(d, raw[2 * i], raw[2 * i + 1]);
    }
    result->label = timer->label;
}

static void timestamp_batch_start(optics_gfx_device *d) {
    optics_gfx_frame *frame = optics_gfx_frame_current();
    if (!frame || frame->surface->device != d)
        return;
    optics_gfx_upload_timer *timer = frame->surface->frames[frame->slot].upload_timer;
    if (!timer || !timer->label || timer->count > OPTICS_GFX_MAX_TIMESTAMPS_PER_FRAME)
        return;
    uint32_t index = timer->count++;
    if (index == OPTICS_GFX_MAX_TIMESTAMPS_PER_FRAME)
        return; /* Discard the whole sample on overflow. */
    atomic_fetch_add_explicit(&timer->refs, 1, memory_order_relaxed);
    d->upload_batch_timer = timer;
    d->upload_batch_end = 2 * index + 1;
    vkCmdWriteTimestamp(d->upload_batch_cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, timer->pool,
                        2 * index);
}

/* Called with upload_lock held, just before the first command in a batch.
 * A texture-cache hit can open and close a scope without recording work. */
void optics_gfx_vk_flush_batch_images(optics_gfx_device *d) {
    uint32_t count = d->upload_batch_image_count;
    if (count == 0)
        return;
    VkCommandBuffer cmd = d->upload_batch_cmd;
    VkImageMemoryBarrier2 barriers[OPTICS_GFX_UPLOAD_BATCH_MAX_IMAGES];
    for (uint32_t i = 0; i < count; ++i) {
        const optics_gfx_upload_batch_image *u = &d->upload_batch_images[i];
        bool from_shader = u->old_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barriers[i] = (VkImageMemoryBarrier2){
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask =
                from_shader ? OPTICS_GFX_IMAGE_SHADER_STAGES : VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
            .srcAccessMask = from_shader ? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT : 0,
            .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .oldLayout = u->old_layout,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .image = u->dst,
            .subresourceRange =
                {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .levelCount = 1,
                    .layerCount = 1,
                },
        };
    }
    VkDependencyInfo di = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = count,
        .pImageMemoryBarriers = barriers,
    };
    vkCmdPipelineBarrier2(cmd, &di);

    for (uint32_t i = 0; i < count; ++i) {
        const optics_gfx_upload_batch_image *u = &d->upload_batch_images[i];
        VkBufferImageCopy region = {
            .bufferOffset = u->offset,
            .bufferRowLength = u->pitch,
            .imageSubresource =
                {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .mipLevel = 0,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
            .imageOffset = {u->ox, u->oy, 0},
            .imageExtent = {u->w, u->h, 1},
        };
        vkCmdCopyBufferToImage(cmd, u->staging, u->dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                               &region);
    }

    for (uint32_t i = 0; i < count; ++i) {
        barriers[i].srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        barriers[i].srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barriers[i].dstStageMask = OPTICS_GFX_IMAGE_SHADER_STAGES;
        barriers[i].dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        barriers[i].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barriers[i].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    vkCmdPipelineBarrier2(cmd, &di);
    d->upload_batch_image_count = 0;
}

VkResult optics_gfx_vk_ensure_batch_cmd(optics_gfx_device *d) {
    if (d->upload_batch_cmd)
        return VK_SUCCESS;
    VkResult vr = optics_gfx_vk_new_transient_cmd(d, d->graphics_family, &d->upload_batch_pool,
                                                  &d->upload_batch_cmd);
    if (vr != VK_SUCCESS)
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "upload batch cmd alloc failed", vr);
    else
        timestamp_batch_start(d);
    return vr;
}

optics_gfx_result optics_gfx_uploads_begin(optics_gfx_device *d) {
    if (!d)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    bool outermost = false;
    optics_gfx_platform_mutex_lock(&d->upload_lock);
    outermost = !atomic_load_explicit(&d->upload_batch_open, memory_order_relaxed);
    atomic_store_explicit(&d->upload_batch_open, true, memory_order_release);
    d->upload_batch_depth++;
    optics_gfx_platform_mutex_unlock(&d->upload_lock);
    if (outermost)
        optics_gfx_vk_upload_pending_sweep(d);
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_uploads_flush(optics_gfx_device *d) {
    if (!d)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_vk_upload_pending_sweep(d);
    optics_gfx_platform_mutex_lock(&d->upload_lock);
    if (!atomic_load_explicit(&d->upload_batch_open, memory_order_relaxed)) {
        optics_gfx_platform_mutex_unlock(&d->upload_lock);
        return OPTICS_GFX_OK;
    }
    if (d->upload_batch_depth > 1) {
        /* Inner scope close: the outermost flush submits everything. */
        d->upload_batch_depth--;
        optics_gfx_platform_mutex_unlock(&d->upload_lock);
        return OPTICS_GFX_OK;
    }
    /* Detach the batch state first: the submit below is device-global
     * queue work, not batch state, and a concurrent uploads_begin must
     * not wait on it. */
    optics_gfx_vk_flush_batch_images(d);
    VkCommandBuffer cmd = d->upload_batch_cmd;
    VkCommandPool pool = d->upload_batch_pool;
    optics_gfx_staging_buf *stagings = d->upload_batch_stagings;
    optics_gfx_upload_timer *timer = d->upload_batch_timer;
    if (timer) {
        vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, timer->pool,
                            d->upload_batch_end);
        d->upload_batch_timer = nullptr;
    }
    d->upload_batch_pool = VK_NULL_HANDLE;
    d->upload_batch_cmd = VK_NULL_HANDLE;
    d->upload_batch_stagings = nullptr;
    atomic_store_explicit(&d->upload_batch_open, false, memory_order_release);
    d->upload_batch_depth = 0;
    optics_gfx_platform_mutex_unlock(&d->upload_lock);
    if (!cmd)
        return OPTICS_GFX_OK;

    /* Deferred submit, no fence wait. Later same-queue work (the frame
     * that follows in begin_frame, readback) is ordered after the copies
     * by queue submission order alone; the parked fence only gates
     * staging-buffer reuse, which the lazy sweep handles. */
    VkResult vr = vkEndCommandBuffer(cmd);
    VkFence fence = VK_NULL_HANDLE;
    uint64_t serial = 0;
    if (vr == VK_SUCCESS)
        vr = optics_gfx_vk_submit_upload(d, d->graphics_queue, cmd, VK_NULL_HANDLE, 0,
                                         VK_NULL_HANDLE, 0, &fence, &serial);
    if (vr == VK_SUCCESS) {
        park_upload(d, fence, pool, d->graphics_family, cmd, VK_NULL_HANDLE, 0, VK_NULL_HANDLE,
                    VK_NULL_HANDLE, stagings, serial, timer);
        return OPTICS_GFX_OK;
    }
    optics_gfx_upload_timer_release(d, timer);
    /* End/submit failure: nothing reached the GPU, so the batch's
     * resources are safe to recycle inline. */
    upload_pending_recycle(d, VK_NULL_HANDLE, pool, d->graphics_family, cmd, VK_NULL_HANDLE, 0,
                           VK_NULL_HANDLE, VK_NULL_HANDLE, stagings);
    optics_gfx_result r = optics_gfx_vk_submit_result(vr);
    OPTICS_GFX_FAIL_VK(r, "upload batch submit failed", vr);
    return r;
}

/* ------------------------------------------------------------------ */
/*  Public one-shot submission (optics_gfx_oneshot_*, vulkan.h)             */
/* ------------------------------------------------------------------ */
/* Thin, safe publication of the sequence this file already implements:
 * transient pool -> ONE_TIME_SUBMIT begin -> graphics-queue submit with
 * a finite fence wait -> recycle. Headless effect users previously had
 * no gfx path for this at all (effect.h demanded a caller-supplied
 * one-shot command buffer and a prior vkQueueWaitIdle while owning the
 * only queues). */

OPTICS_GFX_API optics_gfx_result optics_gfx_oneshot_begin(optics_gfx_device *d,
                                                          VkCommandBuffer *out_cmd) {
    if (!d || !out_cmd)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_cmd = VK_NULL_HANDLE;

    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkResult vr = optics_gfx_vk_new_transient_cmd(d, d->graphics_family, &pool, &cmd);
    if (vr != VK_SUCCESS) {
        optics_gfx_result r = optics_gfx_vk_submit_result(vr);
        OPTICS_GFX_FAIL_VK(r, "optics_gfx_oneshot_begin: transient command buffer failed", vr);
        return r;
    }

    /* The pool must outlive the caller's recording and come back to the
     * cache only after submit; park it on the handle the caller passes
     * back. VkCommandBuffer is an opaque pointer, so we cannot attach
     * state to it — instead remember the (cmd -> pool) pair in a small
     * side table guarded by staging_lock, mirroring how upload batches
     * track theirs. */
    optics_gfx_platform_mutex_lock(&d->staging_lock);
    /* Grow-on-demand open-addressed table; slots freed at recycle. */
    if (!d->oneshot_slots) {
        d->oneshot_slots = optics_gfx_internal_alloc(d, sizeof(*d->oneshot_slots) * 8);
        if (!d->oneshot_slots) {
            optics_gfx_platform_mutex_unlock(&d->staging_lock);
            optics_gfx_vk_recycle_transient_cmd(d, pool, d->graphics_family, cmd);
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        }
        d->oneshot_slot_count = 8;
        memset(d->oneshot_slots, 0, sizeof(*d->oneshot_slots) * d->oneshot_slot_count);
    }
    uint32_t slot = UINT32_MAX;
    for (uint32_t i = 0; i < d->oneshot_slot_count; ++i) {
        if (!d->oneshot_slots[i].cmd) {
            slot = i;
            break;
        }
    }
    if (slot == UINT32_MAX) {
        uint32_t new_count = d->oneshot_slot_count * 2;
        __typeof__(d->oneshot_slots) grown =
            optics_gfx_internal_alloc(d, sizeof(*grown) * new_count);
        if (!grown) {
            optics_gfx_platform_mutex_unlock(&d->staging_lock);
            optics_gfx_vk_recycle_transient_cmd(d, pool, d->graphics_family, cmd);
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        }
        memset(grown, 0, sizeof(*grown) * new_count);
        memcpy(grown, d->oneshot_slots, sizeof(*grown) * d->oneshot_slot_count);
        optics_gfx_internal_free(d, d->oneshot_slots);
        d->oneshot_slots = grown;
        slot = d->oneshot_slot_count;
        d->oneshot_slot_count = new_count;
    }
    d->oneshot_slots[slot].pool = pool;
    d->oneshot_slots[slot].cmd = cmd;
    optics_gfx_platform_mutex_unlock(&d->staging_lock);

    *out_cmd = cmd;
    return OPTICS_GFX_OK;
}

static optics_gfx_result fluxi_oneshot_take(optics_gfx_device *d, VkCommandBuffer cmd,
                                            VkCommandPool *out_pool) {
    *out_pool = VK_NULL_HANDLE;
    if (!d || cmd == VK_NULL_HANDLE)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_platform_mutex_lock(&d->staging_lock);
    for (uint32_t i = 0; i < d->oneshot_slot_count; ++i) {
        if (d->oneshot_slots && d->oneshot_slots[i].cmd == cmd) {
            *out_pool = d->oneshot_slots[i].pool;
            d->oneshot_slots[i].cmd = VK_NULL_HANDLE;
            d->oneshot_slots[i].pool = VK_NULL_HANDLE;
            optics_gfx_platform_mutex_unlock(&d->staging_lock);
            return OPTICS_GFX_OK;
        }
    }
    optics_gfx_platform_mutex_unlock(&d->staging_lock);
    return OPTICS_GFX_ERROR_INVALID_ARGUMENT; /* not from optics_gfx_oneshot_begin */
}

OPTICS_GFX_API optics_gfx_result optics_gfx_oneshot_submit_and_end(optics_gfx_device *d,
                                                                   VkCommandBuffer cmd) {
    VkCommandPool pool = VK_NULL_HANDLE;
    optics_gfx_result take = fluxi_oneshot_take(d, cmd, &pool);
    if (take != OPTICS_GFX_OK) {
        OPTICS_GFX_FAIL(take,
                        "optics_gfx_oneshot_submit_and_end: cmd not from optics_gfx_oneshot_begin");
        return take;
    }

    VkResult vr = vkEndCommandBuffer(cmd);
    if (vr != VK_SUCCESS) {
        optics_gfx_vk_recycle_transient_cmd(d, pool, d->graphics_family, cmd);
        optics_gfx_result r = optics_gfx_vk_submit_result(vr);
        OPTICS_GFX_FAIL_VK(r, "optics_gfx_oneshot_submit_and_end: vkEndCommandBuffer failed", vr);
        return r;
    }

    vr = optics_gfx_vk_submit_and_wait(d, d->graphics_queue, cmd, VK_NULL_HANDLE, 0, VK_NULL_HANDLE,
                                       0);
    /* submit_and_wait guarantees the batch completed (or timed out with a
     * queue-idle fallback), so the pool is safe to recycle either way. */
    optics_gfx_vk_recycle_transient_cmd(d, pool, d->graphics_family, cmd);
    if (vr != VK_SUCCESS) {
        optics_gfx_result r = optics_gfx_vk_submit_result(vr);
        OPTICS_GFX_FAIL_VK(r, "optics_gfx_oneshot_submit_and_end: submit/wait failed", vr);
        return r;
    }
    return OPTICS_GFX_OK;
}

OPTICS_GFX_API optics_gfx_result optics_gfx_oneshot_run(optics_gfx_device *d,
                                                        optics_gfx_oneshot_record_fn record,
                                                        void *userdata) {
    if (!record)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    optics_gfx_result r = optics_gfx_oneshot_begin(d, &cmd);
    if (r != OPTICS_GFX_OK)
        return r;
    record(cmd, userdata);
    return optics_gfx_oneshot_submit_and_end(d, cmd);
}
