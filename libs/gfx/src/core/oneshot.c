/*
 * One-shot GPU submission helpers.
 *
 * Used by:
 *   - optics_gfx_vk_upload_to_buffer / optics_gfx_vk_upload_to_image (initial mesh /
 *     image uploads and image sub-region updates)
 *   - optics_gfx_vk_transition_image_layout (no-data layout transitions)
 *   - optics_gfx_surface_read_pixels (offscreen readback in surface.c)
 *
 * The submit-and-wait + transient command-buffer allocators are
 * exported through internal.h because readback (in surface.c) and the
 * upload paths share them.
 */
#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/*  Submit infrastructure                                             */
/*                                                                    */
/*  Shared with surface.c (readback). Bodies file-local.              */
/* ------------------------------------------------------------------ */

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

static optics_gfx_result submit_result(VkResult vr) {
    if (vr == VK_SUCCESS)
        return OPTICS_GFX_OK;
    if (vr == VK_TIMEOUT)
        return OPTICS_GFX_ERROR_TIMEOUT;
    if (vr == VK_ERROR_DEVICE_LOST)
        return OPTICS_GFX_ERROR_DEVICE_LOST;
    return OPTICS_GFX_ERROR_BACKEND_FAILURE;
}

/* Pick the queue family + queue for one-shot uploads. When a
 * dedicated transfer queue exists, prefer it; the destination
 * resource needs a queue-family ownership transfer barrier to the
 * graphics family before the next graphics-side use. */
bool optics_gfx_vk_prefer_transfer_queue(const optics_gfx_device *d) {
    return d->transfer_dedicated && d->transfer_family != d->graphics_family;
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

/* Return a pool to the cache (family known) or destroy it (family
 * unknown — pools parked by callers of the plain park API, e.g. the
 * dma-buf import path). The caller must guarantee no batch recorded
 * from the pool is still in flight. cmd/cmd2 are command buffers still
 * allocated from the pool; they are freed (not reset) so the pool
 * returns to the cache with zero allocated command buffers. Keeping
 * them allocated across a reset+re-acquire cycle leaks driver-side
 * per-command-buffer state cumulatively on Intel ANV (~72 KiB per
 * cycle), which is why the cache cannot rely on vkResetCommandPool
 * alone. */
static void transient_pool_release(optics_gfx_device *d, VkCommandPool pool, uint32_t family,
                                   VkCommandBuffer cmd, VkCommandBuffer cmd2) {
    if (!pool)
        return;
    if (cmd || cmd2) {
        VkCommandBuffer bufs[2];
        uint32_t n = 0;
        if (cmd)
            bufs[n++] = cmd;
        if (cmd2)
            bufs[n++] = cmd2;
        vkFreeCommandBuffers(d->device, pool, n, bufs);
    }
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
 * command buffers are freed first — see transient_pool_release. */
static void upload_pending_recycle(optics_gfx_device *d, VkFence fence, VkCommandPool pool,
                                   uint32_t pool_family, VkCommandBuffer pool_cmd,
                                   VkCommandPool pool2, uint32_t pool2_family,
                                   VkCommandBuffer pool2_cmd, VkSemaphore sem,
                                   optics_gfx_staging_buf *stagings) {
    if (fence)
        optics_gfx_vk_fence_object_destroyed(d, fence);
    transient_pool_release(d, pool, pool_family, pool_cmd, VK_NULL_HANDLE);
    transient_pool_release(d, pool2, pool2_family, pool2_cmd, VK_NULL_HANDLE);
    if (sem)
        optics_gfx_vk_semaphore_object_destroyed(d, sem);
    while (stagings) {
        optics_gfx_staging_buf *next = stagings->next;
        stagings->next = nullptr;
        optics_gfx_vk_staging_release(d, stagings);
        stagings = next;
    }
}

/* Non-blocking sweep: recycle every parked upload whose fence already
 * signaled. A signaled graphics-queue fence also proves every earlier
 * graphics batch complete (the queue is FIFO), so the retire watermark
 * advances with it — this is what sweeps retire-queue zombies outside
 * the frame path. The upload entry points call this so steady-state
 * operation bounds the pending list to the uploads genuinely in
 * flight. */
static void upload_pending_sweep(optics_gfx_device *d) {
    optics_gfx_platform_mutex_lock(&d->upload_pending_lock);
    optics_gfx_upload_pending **pp = &d->upload_pending_head;
    while (*pp) {
        optics_gfx_upload_pending *p = *pp;
        if (vkGetFenceStatus(d->device, p->fence) == VK_SUCCESS) {
            *pp = p->next;
            p->next = nullptr;
            if (p->serial)
                optics_gfx_vk_note_graphics_completed(d, p->serial);
            upload_pending_recycle(d, p->fence, p->pool, p->pool_family, p->pool_cmd, p->pool2,
                                   p->pool2_family, p->pool2_cmd, p->sem, p->stagings);
            optics_gfx_upload_timer_release(d, p->timer);
            optics_gfx_internal_free(d, p);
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
        upload_pending_sweep(buffer->owner);
    return atomic_load_explicit(&buffer->refs, memory_order_acquire) == 1 ? buffer->alloc.mapped
                                                                          : nullptr;
}

void optics_gfx_vk_upload_pending_drain(optics_gfx_device *d) {
    for (;;) {
        optics_gfx_platform_mutex_lock(&d->upload_pending_lock);
        optics_gfx_upload_pending *p = d->upload_pending_head;
        if (p)
            d->upload_pending_head = p->next;
        optics_gfx_platform_mutex_unlock(&d->upload_pending_lock);
        if (!p)
            break;
        p->next = nullptr;
        vkWaitForFences(d->device, 1, &p->fence, VK_TRUE, UINT64_MAX);
        if (p->serial)
            optics_gfx_vk_note_graphics_completed(d, p->serial);
        upload_pending_recycle(d, p->fence, p->pool, p->pool_family, p->pool_cmd, p->pool2,
                               p->pool2_family, p->pool2_cmd, p->sem, p->stagings);
        optics_gfx_upload_timer_release(d, p->timer);
        optics_gfx_internal_free(d, p);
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

/* ------------------------------------------------------------------ */
/*  Upload batch (public optics_gfx_uploads_begin / optics_gfx_uploads_flush)     */
/* ------------------------------------------------------------------ */

void optics_gfx_vk_upload_batch_attach_staging(optics_gfx_device *d, optics_gfx_staging_buf *sb) {
    sb->next = d->upload_batch_stagings;
    d->upload_batch_stagings = sb;
}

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
        upload_pending_sweep(d);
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
        upload_pending_sweep(d);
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
static void flush_upload_batch_images(optics_gfx_device *d) {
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
            .srcStageMask = from_shader ? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
                                        : VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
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
        barriers[i].dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        barriers[i].dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        barriers[i].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barriers[i].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    vkCmdPipelineBarrier2(cmd, &di);
    d->upload_batch_image_count = 0;
}

static VkResult ensure_upload_batch_cmd(optics_gfx_device *d) {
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
        upload_pending_sweep(d);
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_uploads_flush(optics_gfx_device *d) {
    if (!d)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    upload_pending_sweep(d);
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
    flush_upload_batch_images(d);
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
    optics_gfx_result r = submit_result(vr);
    OPTICS_GFX_FAIL_VK(r, "upload batch submit failed", vr);
    return r;
}

/* ------------------------------------------------------------------ */
/*  One-shot buffer upload                                            */
/* ------------------------------------------------------------------ */

/* Make a vkCmdCopyBuffer's transfer write visible to every later read
 * consumer of a gfx buffer (vertex/index fetches, uniform/storage reads,
 * buffer-reference loads). Same-queue submission order alone orders
 * execution but carries no memory visibility, so the copy needs an explicit
 * transfer-write -> shader-read dependency — the buffer counterpart of
 * record_image_upload's post barrier. Shared by the direct graphics-queue
 * path and by upload batches (which record graphics-side too). */
static void record_buffer_copy_barrier(VkCommandBuffer cmd) {
    /* Recycled slab ranges may become a copy source or destination through
     * a different VkBuffer. A buffer-scoped barrier cannot cover aliases. */
    VkMemoryBarrier2 post = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
        .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT |
                        VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT |
                         VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT |
                         VK_ACCESS_2_UNIFORM_READ_BIT | VK_ACCESS_2_SHADER_READ_BIT,
    };
    VkDependencyInfo di = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1,
        .pMemoryBarriers = &post,
    };
    vkCmdPipelineBarrier2(cmd, &di);
}

static VkResult flush_staging_range(optics_gfx_device *d, const optics_gfx_staging_buf *staging,
                                    VkDeviceSize offset, VkDeviceSize span) {
    if (staging->alloc.host_coherent || span == 0)
        return VK_SUCCESS;
    VkDeviceSize atom = d->props.limits.nonCoherentAtomSize;
    if (atom == 0)
        atom = 1;
    VkDeviceSize rel_start = (offset / atom) * atom;
    VkDeviceSize rel_end = offset + span;
    if (rel_end > staging->alloc.size)
        rel_end = staging->alloc.size;
    VkDeviceSize rem = rel_end % atom;
    if (rem != 0) {
        VkDeviceSize aligned = rel_end + (atom - rem);
        rel_end = aligned <= staging->alloc.size ? aligned : staging->alloc.size;
    }
    VkMappedMemoryRange range = {
        .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
        .memory = staging->alloc.memory,
        .offset = staging->alloc.offset + rel_start,
        .size = rel_end - rel_start,
    };
    return vkFlushMappedMemoryRanges(d->device, 1, &range);
}

optics_gfx_result optics_gfx_vk_upload_to_buffer(optics_gfx_device *d, VkBuffer dst,
                                                 VkDeviceSize offset, const void *data,
                                                 VkDeviceSize size) {
    if (size == 0)
        return OPTICS_GFX_OK;

    upload_pending_sweep(d);
    optics_gfx_staging_buf *staging = nullptr;
    VkCommandPool xfer_pool = VK_NULL_HANDLE;
    VkCommandBuffer xfer_cmd = VK_NULL_HANDLE;
    VkCommandPool gfx_pool = VK_NULL_HANDLE;
    VkCommandBuffer gfx_cmd = VK_NULL_HANDLE;
    VkSemaphore handoff = VK_NULL_HANDLE;
    VkResult vr = VK_SUCCESS;
    /* Hoisted above every goto fail: the fail path releases pools by
     * family, so the declaration must precede any jump to it. */
    bool use_xfer = optics_gfx_vk_prefer_transfer_queue(d);
    optics_gfx_result r =
        optics_gfx_vk_staging_acquire(d, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &staging);
    if (r != OPTICS_GFX_OK)
        return r;

    /* HOST_VISIBLE staging buffers are always pre-mapped by the
     * allocator (one mapping per VkDeviceMemory, set at block-create
     * time). If this is NULL the allocator invariant is broken. */
    if (!staging->alloc.mapped) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                        "staging allocation came back un-mapped (allocator invariant violated)");
        vr = VK_ERROR_UNKNOWN;
        goto fail;
    }
    memcpy(staging->alloc.mapped, data, size);
    vr = flush_staging_range(d, staging, 0, size);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                           "vkFlushMappedMemoryRanges failed for buffer upload", vr);
        goto fail;
    }

    /* Batch mode: record into the open batch and return. The staging
     * buffer stays checked out (chained on the batch) until the flush's
     * parked fence proves the GPU is done reading it. */
    optics_gfx_platform_mutex_lock(&d->upload_lock);
    if (atomic_load_explicit(&d->upload_batch_open, memory_order_relaxed)) {
        vr = ensure_upload_batch_cmd(d);
        if (vr != VK_SUCCESS) {
            optics_gfx_platform_mutex_unlock(&d->upload_lock);
            goto fail;
        }
        flush_upload_batch_images(d);
        VkBufferCopy region = {.srcOffset = 0, .dstOffset = offset, .size = size};
        vkCmdCopyBuffer(d->upload_batch_cmd, staging->buffer, dst, 1, &region);
        record_buffer_copy_barrier(d->upload_batch_cmd);
        optics_gfx_vk_upload_batch_attach_staging(d, staging);
        optics_gfx_platform_mutex_unlock(&d->upload_lock);
        return OPTICS_GFX_OK;
    }
    optics_gfx_platform_mutex_unlock(&d->upload_lock);

    vr = optics_gfx_vk_new_transient_cmd(d, use_xfer ? d->transfer_family : d->graphics_family,
                                         &xfer_pool, &xfer_cmd);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "upload cmd alloc failed", vr);
        goto fail;
    }

    VkBufferCopy region = {.srcOffset = 0, .dstOffset = offset, .size = size};
    vkCmdCopyBuffer(xfer_cmd, staging->buffer, dst, 1, &region);

    if (use_xfer) {
        /* Release ownership transfer-family -> graphics-family. */
        VkBufferMemoryBarrier2 rel = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .dstStageMask = 0, /* required for release half of QFOT */
            .dstAccessMask = 0,
            .srcQueueFamilyIndex = d->transfer_family,
            .dstQueueFamilyIndex = d->graphics_family,
            .buffer = dst,
            .offset = offset,
            .size = size,
        };
        VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                               .bufferMemoryBarrierCount = 1,
                               .pBufferMemoryBarriers = &rel};
        vkCmdPipelineBarrier2(xfer_cmd, &di);
    } else {
        /* Same-queue direct upload: execution order with later batches is
         * implicit, visibility is not — make the transfer write readable by
         * the frame work that follows on the graphics queue. */
        record_buffer_copy_barrier(xfer_cmd);
    }

    vr = vkEndCommandBuffer(xfer_cmd);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkEndCommandBuffer (upload) failed",
                           vr);
        goto fail;
    }

    if (use_xfer) {
        VkSemaphoreCreateInfo sci = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        vr = vkCreateSemaphore(d->device, &sci, nullptr, &handoff);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                               "vkCreateSemaphore (upload handoff) failed", vr);
            goto fail;
        }
        optics_gfx_vk_semaphore_object_created(d, handoff);
        /* Acquire on graphics. */
        vr = optics_gfx_vk_new_transient_cmd(d, d->graphics_family, &gfx_pool, &gfx_cmd);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "upload acquire cmd alloc failed",
                               vr);
            goto fail;
        }
        VkBufferMemoryBarrier2 acq = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
            .srcStageMask = 0, /* required for acquire half of QFOT */
            .srcAccessMask = 0,
            .dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT,
            .srcQueueFamilyIndex = d->transfer_family,
            .dstQueueFamilyIndex = d->graphics_family,
            .buffer = dst,
            .offset = offset,
            .size = size,
        };
        VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                               .bufferMemoryBarrierCount = 1,
                               .pBufferMemoryBarriers = &acq};
        vkCmdPipelineBarrier2(gfx_cmd, &di);
        vr = vkEndCommandBuffer(gfx_cmd);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                               "vkEndCommandBuffer (acquire) failed", vr);
            goto fail;
        }
        /* Submit transfer-then-graphics with the handoff semaphore, all
         * deferred. The single fence parked on the graphics submit covers
         * both batches: the graphics batch only starts after the handoff
         * semaphore (signalled by the transfer batch) fires. */
        vr = optics_gfx_vk_submit_upload(d, d->transfer_queue, xfer_cmd, VK_NULL_HANDLE, 0, handoff,
                                         VK_PIPELINE_STAGE_2_COPY_BIT, nullptr, nullptr);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "transfer-queue submit failed",
                               vr);
            goto fail;
        }
        VkFence gfence = VK_NULL_HANDLE;
        uint64_t gserial = 0;
        vr = optics_gfx_vk_submit_upload(d, d->graphics_queue, gfx_cmd, handoff,
                                         VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_NULL_HANDLE, 0,
                                         &gfence, &gserial);
        if (vr == VK_SUCCESS) {
            optics_gfx_vk_upload_pending_park_families(d, gfence, xfer_pool, d->transfer_family,
                                                       xfer_cmd, gfx_pool, d->graphics_family,
                                                       gfx_cmd, handoff, staging, gserial);
            return OPTICS_GFX_OK;
        }
        /* The transfer batch is in flight and references the staging
         * buffer and its command pool; drain the transfer queue before
         * the fail path recycles them. */
        optics_gfx_platform_mutex_lock(&d->queue_lock);
        vkQueueWaitIdle(d->transfer_queue);
        optics_gfx_platform_mutex_unlock(&d->queue_lock);
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "graphics-queue acquire submit failed",
                           vr);
        goto fail;
    } else {
        VkFence fence = VK_NULL_HANDLE;
        uint64_t serial = 0;
        vr = optics_gfx_vk_submit_upload(d, d->graphics_queue, xfer_cmd, VK_NULL_HANDLE, 0,
                                         VK_NULL_HANDLE, 0, &fence, &serial);
        if (vr == VK_SUCCESS) {
            optics_gfx_vk_upload_pending_park_families(d, fence, xfer_pool, d->graphics_family,
                                                       xfer_cmd, VK_NULL_HANDLE, 0, VK_NULL_HANDLE,
                                                       VK_NULL_HANDLE, staging, serial);
            return OPTICS_GFX_OK;
        }
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "upload submit failed", vr);
        goto fail;
    }

fail:
    if (handoff)
        optics_gfx_vk_semaphore_object_destroyed(d, handoff);
    /* Failure paths only (the success paths parked everything and
     * returned above): no submission is pending, so pools and the
     * staging buffer go straight back to their caches. */
    transient_pool_release(d, gfx_pool, d->graphics_family, gfx_cmd, VK_NULL_HANDLE);
    transient_pool_release(d, xfer_pool, use_xfer ? d->transfer_family : d->graphics_family,
                           xfer_cmd, VK_NULL_HANDLE);
    optics_gfx_vk_staging_release(d, staging);
    return submit_result(vr);
}

/* ------------------------------------------------------------------ */
/*  One-shot image upload                                             */
/* ------------------------------------------------------------------ */

/* Record the complete single-queue upload for one image into `cmd`:
 * old_layout -> TRANSFER_DST, buffer->image copy, TRANSFER_DST ->
 * SHADER_READ_ONLY. srcAccess covers prior shader reads when updating
 * an already-sampled image. Shared by the synchronous graphics-queue
 * path and by upload batches (which always record graphics-side). */
static void record_image_upload(VkCommandBuffer cmd, VkBuffer staging, VkImage dst, int32_t ox,
                                int32_t oy, uint32_t w, uint32_t h, VkImageLayout old_layout,
                                VkDeviceSize offset, uint32_t pitch) {
    bool from_shader = old_layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkImageMemoryBarrier2 pre = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = from_shader ? VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
                                    : VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
        .srcAccessMask = from_shader ? VK_ACCESS_2_SHADER_SAMPLED_READ_BIT : 0,
        .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
        .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .oldLayout = old_layout,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        .image = dst,
        .subresourceRange =
            {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .levelCount = 1,
                .layerCount = 1,
            },
    };
    VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                           .imageMemoryBarrierCount = 1,
                           .pImageMemoryBarriers = &pre};
    vkCmdPipelineBarrier2(cmd, &di);

    VkBufferImageCopy region = {
        .bufferOffset = offset,
        .bufferRowLength = pitch,
        .imageSubresource =
            {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .mipLevel = 0,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
        .imageOffset = {ox, oy, 0},
        .imageExtent = {w, h, 1},
    };
    vkCmdCopyBufferToImage(cmd, staging, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    VkImageMemoryBarrier2 post = pre;
    post.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    post.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    post.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    post.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    post.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    post.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    di.pImageMemoryBarriers = &post;
    vkCmdPipelineBarrier2(cmd, &di);
}

/* Pack `src` into the mapped staging memory: one memcpy when the rows are
 * already tight and straight, otherwise row by row (premultiplying straight
 * RGBA8 alpha with `(c * a + 127) / 255` for GPU texture sampling). */
static void upload_pack_rows(uint8_t *dst, uint32_t width, uint32_t height,
                             const optics_gfx_vk_upload_src *src) {
    const size_t row_min = src->bytes / height;
    const size_t stride = src->row_bytes ? src->row_bytes : row_min;
    if (!src->premultiply && stride == row_min) {
        memcpy(dst, src->data, src->bytes);
        return;
    }
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t *row = (const uint8_t *)src->data + y * stride;
        if (!src->premultiply) {
            memcpy(dst, row, row_min);
            dst += row_min;
            continue;
        }
        for (uint32_t x = 0; x < width; ++x, dst += 4u) {
            const uint8_t *s = row + (size_t)x * 4u;
            const uint8_t a = s[3];
            if (a == 255u || a == 0u) {
                memcpy(dst, s, 4);
            } else {
                dst[0] = (uint8_t)((s[0] * a + 127u) / 255u);
                dst[1] = (uint8_t)((s[1] * a + 127u) / 255u);
                dst[2] = (uint8_t)((s[2] * a + 127u) / 255u);
                dst[3] = a;
            }
        }
    }
}

optics_gfx_result optics_gfx_vk_upload_to_image(optics_gfx_device *d,
                                                struct optics_gfx_image *plan_destination,
                                                VkImage dst, int32_t offset_x, int32_t offset_y,
                                                uint32_t width, uint32_t height,
                                                VkImageLayout old_layout,
                                                const optics_gfx_vk_upload_src *src) {
    const size_t bytes = src->bytes;
    if (bytes == 0 || height == 0)
        return OPTICS_GFX_OK;

    if (!atomic_load_explicit(&d->upload_batch_open, memory_order_acquire) ||
        (src->staging && atomic_load_explicit(&src->staging->refs, memory_order_acquire) != 1)) {
        upload_pending_sweep(d);
    }
    optics_gfx_staging_buf *staging = nullptr;
    VkCommandPool xfer_pool = VK_NULL_HANDLE;
    VkCommandBuffer xfer_cmd = VK_NULL_HANDLE;
    VkCommandPool gfx_pool = VK_NULL_HANDLE;
    VkCommandBuffer gfx_cmd = VK_NULL_HANDLE;
    VkSemaphore handoff = VK_NULL_HANDLE;
    VkResult vr = VK_SUCCESS;
    /* Hoisted above every goto fail: the fail path releases pools by
     * family, so the declaration must precede any jump to it. See the
     * comment below for the transfer-queue policy itself. */
    bool use_xfer =
        optics_gfx_vk_prefer_transfer_queue(d) && old_layout == VK_IMAGE_LAYOUT_UNDEFINED;
    /* One intrusive staging link can belong to only one submission. */
    unsigned expected = 1;
    if (src->staging &&
        atomic_compare_exchange_strong_explicit(&src->staging->refs, &expected, 2,
                                                memory_order_acq_rel, memory_order_acquire)) {
        staging = src->staging;
    } else {
        optics_gfx_result r =
            optics_gfx_vk_staging_acquire(d, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &staging);
        if (r != OPTICS_GFX_OK)
            return r;
    }

    /* ADR-0089 1B-2B: the managed copy is an explicit UPLOAD node when a frame
     * is recording on this thread. Record and validate it before any command
     * is emitted: an upload the plan cannot describe must not become a hidden
     * write. The staging buffer is the node's read side (version 0: buffers
     * have no version identity yet). */
    if (!staging->alloc.mapped) {
        OPTICS_GFX_FAIL(
            OPTICS_GFX_ERROR_BACKEND_FAILURE,
            "image staging allocation came back un-mapped (allocator invariant violated)");
        vr = VK_ERROR_UNKNOWN;
        goto fail;
    }
    VkDeviceSize offset = 0;
    uint32_t pitch = 0;
    VkDeviceSize flush_span = bytes;
    if (staging == src->staging) {
        offset = (const uint8_t *)src->data - (const uint8_t *)staging->alloc.mapped;
        pitch = optics_gfx_image_width(plan_destination);
        if (height > 1 && src->row_bytes) {
            size_t row_min = bytes / height;
            flush_span = (VkDeviceSize)(height - 1) * src->row_bytes + row_min;
        }
    } else {
        upload_pack_rows(staging->alloc.mapped, width, height, src);
    }
    vr = flush_staging_range(d, staging, offset, flush_span);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                           "vkFlushMappedMemoryRanges failed for image upload", vr);
        goto fail;
    }

    if (plan_destination) {
        optics_gfx_frame *frame = optics_gfx_frame_current();
        if (frame) {
            optics_gfx_result pr = optics_gfx_frame_plan_upload(
                frame, plan_destination, offset_x, offset_y, width, height, staging->buffer);
            if (pr != OPTICS_GFX_OK) {
                optics_gfx_vk_staging_release(d, staging);
                return pr;
            }
        }
    }

    /* Batch mode: record the full single-queue sequence into the open
     * batch; the staging buffer stays checked out until flush. */
    optics_gfx_platform_mutex_lock(&d->upload_lock);
    if (atomic_load_explicit(&d->upload_batch_open, memory_order_relaxed)) {
        vr = ensure_upload_batch_cmd(d);
        if (vr != VK_SUCCESS) {
            optics_gfx_platform_mutex_unlock(&d->upload_lock);
            goto fail;
        }
        bool conflict = d->upload_batch_image_count >= OPTICS_GFX_UPLOAD_BATCH_MAX_IMAGES;
        for (uint32_t i = 0; !conflict && i < d->upload_batch_image_count; ++i) {
            if (d->upload_batch_images[i].dst == dst)
                conflict = true;
        }
        if (conflict)
            flush_upload_batch_images(d);
        d->upload_batch_images[d->upload_batch_image_count++] = (optics_gfx_upload_batch_image){
            .staging = staging->buffer,
            .dst = dst,
            .offset = offset,
            .pitch = pitch,
            .ox = offset_x,
            .oy = offset_y,
            .w = width,
            .h = height,
            .old_layout = old_layout,
        };
        optics_gfx_vk_upload_batch_attach_staging(d, staging);
        optics_gfx_platform_mutex_unlock(&d->upload_lock);
        return OPTICS_GFX_OK;
    }
    optics_gfx_platform_mutex_unlock(&d->upload_lock);

    /* When the image is already SHADER_READ_ONLY_OPTIMAL we're updating
     * a resource that may still be sampled by an in-flight frame on the
     * graphics queue. Same-queue submissions are implicitly ordered, so
     * a graphics-queue submission correctly waits on the prior frame's
     * fragment-shader reads before the layout transition. A dedicated
     * transfer queue has *no* implicit ordering against the graphics
     * queue, so the SHADER_READ → TRANSFER_DST transition would race
     * with in-flight reads. The proper fix on a transfer queue is a
     * graphics-release → transfer-acquire QFOT dance, but that costs
     * two extra submissions + two semaphores + four barriers — strictly
     * worse than just recording the update on the graphics queue, which
     * is what every production renderer does for live-image updates.
     * Initial-upload path (old_layout==UNDEFINED) keeps the transfer
     * queue since the resource is not yet in flight. */
    vr = optics_gfx_vk_new_transient_cmd(d, use_xfer ? d->transfer_family : d->graphics_family,
                                         &xfer_pool, &xfer_cmd);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "image upload cmd alloc failed", vr);
        goto fail;
    }

    /* Record the copy sequence: dual-queue (transfer + QFOT) for initial
     * uploads when a dedicated transfer queue exists, otherwise the
     * single-queue sequence shared with the batch path. */
    if (use_xfer) {
        /* old_layout -> TRANSFER_DST, copy, then the release-ownership
         * barrier; the matching acquire (+ final transition to
         * SHADER_READ_ONLY) is recorded on the graphics queue. This
         * path only runs for old_layout == UNDEFINED. */
        VkImageMemoryBarrier2 pre = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
            .srcAccessMask = 0,
            .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .oldLayout = old_layout,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .image = dst,
            .subresourceRange =
                {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .levelCount = 1,
                    .layerCount = 1,
                },
        };
        VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                               .imageMemoryBarrierCount = 1,
                               .pImageMemoryBarriers = &pre};
        vkCmdPipelineBarrier2(xfer_cmd, &di);

        VkBufferImageCopy region = {
            .bufferOffset = 0,
            .imageSubresource =
                {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .mipLevel = 0,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
            .imageOffset = {offset_x, offset_y, 0},
            .imageExtent = {width, height, 1},
        };
        vkCmdCopyBufferToImage(xfer_cmd, staging->buffer, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               1, &region);

        VkImageMemoryBarrier2 rel = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .dstStageMask = 0,
            .dstAccessMask = 0,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = d->transfer_family,
            .dstQueueFamilyIndex = d->graphics_family,
            .image = dst,
            .subresourceRange =
                {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .levelCount = 1,
                    .layerCount = 1,
                },
        };
        di.pImageMemoryBarriers = &rel;
        vkCmdPipelineBarrier2(xfer_cmd, &di);
    } else {
        record_image_upload(xfer_cmd, staging->buffer, dst, offset_x, offset_y, width, height,
                            old_layout, offset, pitch);
    }

    vr = vkEndCommandBuffer(xfer_cmd);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                           "vkEndCommandBuffer (image upload) failed", vr);
        goto fail;
    }

    if (use_xfer) {
        VkSemaphoreCreateInfo sci = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        vr = vkCreateSemaphore(d->device, &sci, nullptr, &handoff);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                               "vkCreateSemaphore (image handoff) failed", vr);
            goto fail;
        }
        optics_gfx_vk_semaphore_object_created(d, handoff);
        /* Graphics-queue: acquire + final layout transition. */
        vr = optics_gfx_vk_new_transient_cmd(d, d->graphics_family, &gfx_pool, &gfx_cmd);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "image acquire cmd alloc failed",
                               vr);
            goto fail;
        }
        VkImageMemoryBarrier2 acq = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = 0,
            .srcAccessMask = 0,
            .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            .dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .srcQueueFamilyIndex = d->transfer_family,
            .dstQueueFamilyIndex = d->graphics_family,
            .image = dst,
            .subresourceRange =
                {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .levelCount = 1,
                    .layerCount = 1,
                },
        };
        VkDependencyInfo di = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                               .imageMemoryBarrierCount = 1,
                               .pImageMemoryBarriers = &acq};
        vkCmdPipelineBarrier2(gfx_cmd, &di);
        vr = vkEndCommandBuffer(gfx_cmd);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                               "vkEndCommandBuffer (acquire) failed", vr);
            goto fail;
        }
        /* Deferred transfer-then-graphics with the handoff semaphore; the
         * single fence parked on the graphics submit covers both batches
         * (the graphics batch waits on the transfer-signalled handoff). */
        vr = optics_gfx_vk_submit_upload(d, d->transfer_queue, xfer_cmd, VK_NULL_HANDLE, 0, handoff,
                                         VK_PIPELINE_STAGE_2_COPY_BIT, nullptr, nullptr);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                               "transfer-queue image submit failed", vr);
            goto fail;
        }
        VkFence gfence = VK_NULL_HANDLE;
        uint64_t gserial = 0;
        vr = optics_gfx_vk_submit_upload(d, d->graphics_queue, gfx_cmd, handoff,
                                         VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_NULL_HANDLE, 0,
                                         &gfence, &gserial);
        if (vr == VK_SUCCESS) {
            optics_gfx_vk_upload_pending_park_families(d, gfence, xfer_pool, d->transfer_family,
                                                       xfer_cmd, gfx_pool, d->graphics_family,
                                                       gfx_cmd, handoff, staging, gserial);
            return OPTICS_GFX_OK;
        }
        /* The transfer batch is in flight and still reads the staging
         * buffer and its command pool; drain it before recycling. */
        optics_gfx_platform_mutex_lock(&d->queue_lock);
        vkQueueWaitIdle(d->transfer_queue);
        optics_gfx_platform_mutex_unlock(&d->queue_lock);
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "graphics-queue image acquire failed",
                           vr);
        goto fail;
    } else {
        VkFence fence = VK_NULL_HANDLE;
        uint64_t serial = 0;
        vr = optics_gfx_vk_submit_upload(d, d->graphics_queue, xfer_cmd, VK_NULL_HANDLE, 0,
                                         VK_NULL_HANDLE, 0, &fence, &serial);
        if (vr == VK_SUCCESS) {
            optics_gfx_vk_upload_pending_park_families(d, fence, xfer_pool, d->graphics_family,
                                                       xfer_cmd, VK_NULL_HANDLE, 0, VK_NULL_HANDLE,
                                                       VK_NULL_HANDLE, staging, serial);
            return OPTICS_GFX_OK;
        }
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "image upload submit failed", vr);
        goto fail;
    }

fail:
    if (handoff)
        optics_gfx_vk_semaphore_object_destroyed(d, handoff);
    /* Failure paths only: no submission is pending (any successful
     * transfer submit was drained above), so pools and the staging
     * buffer go straight back to their caches. */
    transient_pool_release(d, gfx_pool, d->graphics_family, gfx_cmd, VK_NULL_HANDLE);
    transient_pool_release(d, xfer_pool, use_xfer ? d->transfer_family : d->graphics_family,
                           xfer_cmd, VK_NULL_HANDLE);
    optics_gfx_vk_staging_release(d, staging);
    return submit_result(vr);
}

/* ------------------------------------------------------------------ */
/*  One-shot layout transition                                        */
/* ------------------------------------------------------------------ */

/* Record one layout-transition barrier into `cmd`. Shared by the
 * one-shot path and by upload batches. */
static void record_layout_transition(VkCommandBuffer cmd, VkImage img, VkImageLayout old_layout,
                                     VkImageLayout new_layout) {
    VkImageMemoryBarrier2 b = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
        .srcAccessMask = 0,
        .dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
        .dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
        .oldLayout = old_layout,
        .newLayout = new_layout,
        .image = img,
        .subresourceRange =
            {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .levelCount = 1,
                .layerCount = 1,
            },
    };
    VkDependencyInfo di = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &b,
    };
    vkCmdPipelineBarrier2(cmd, &di);
}

optics_gfx_result optics_gfx_vk_transition_image_layout(optics_gfx_device *d, VkImage img,
                                                        VkImageLayout old_layout,
                                                        VkImageLayout new_layout) {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkResult vr;

    upload_pending_sweep(d);
    /* Batch mode: record the barrier and return; flush submits it. */
    optics_gfx_platform_mutex_lock(&d->upload_lock);
    if (atomic_load_explicit(&d->upload_batch_open, memory_order_relaxed)) {
        vr = ensure_upload_batch_cmd(d);
        if (vr == VK_SUCCESS) {
            flush_upload_batch_images(d);
            record_layout_transition(d->upload_batch_cmd, img, old_layout, new_layout);
        }
        optics_gfx_platform_mutex_unlock(&d->upload_lock);
        return submit_result(vr);
    }
    optics_gfx_platform_mutex_unlock(&d->upload_lock);

    vr = optics_gfx_vk_new_transient_cmd(d, d->graphics_family, &pool, &cmd);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "transition cmd alloc failed", vr);
        goto fail;
    }

    record_layout_transition(cmd, img, old_layout, new_layout);

    vr = vkEndCommandBuffer(cmd);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "transition vkEndCommandBuffer failed",
                           vr);
        goto fail;
    }

    {
        VkFence fence = VK_NULL_HANDLE;
        uint64_t serial = 0;
        vr = optics_gfx_vk_submit_upload(d, d->graphics_queue, cmd, VK_NULL_HANDLE, 0,
                                         VK_NULL_HANDLE, 0, &fence, &serial);
        if (vr == VK_SUCCESS) {
            optics_gfx_vk_upload_pending_park_families(d, fence, pool, d->graphics_family, cmd,
                                                       VK_NULL_HANDLE, 0, VK_NULL_HANDLE,
                                                       VK_NULL_HANDLE, nullptr, serial);
            return OPTICS_GFX_OK;
        }
    }

fail:
    /* Nothing from the pool was submitted (or the submit failed), so
     * it goes straight back to the transient pool cache. */
    transient_pool_release(d, pool, d->graphics_family, cmd, VK_NULL_HANDLE);
    if (vr != VK_SUCCESS) {
        optics_gfx_result r = submit_result(vr);
        OPTICS_GFX_FAIL_VK(r, "image layout transition failed", vr);
        return r;
    }
    return OPTICS_GFX_OK;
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
        optics_gfx_result r = submit_result(vr);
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
            transient_pool_release(d, pool, d->graphics_family, cmd, VK_NULL_HANDLE);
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
            transient_pool_release(d, pool, d->graphics_family, cmd, VK_NULL_HANDLE);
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
        transient_pool_release(d, pool, d->graphics_family, cmd, VK_NULL_HANDLE);
        optics_gfx_result r = submit_result(vr);
        OPTICS_GFX_FAIL_VK(r, "optics_gfx_oneshot_submit_and_end: vkEndCommandBuffer failed", vr);
        return r;
    }

    vr = optics_gfx_vk_submit_and_wait(d, d->graphics_queue, cmd, VK_NULL_HANDLE, 0, VK_NULL_HANDLE,
                                       0);
    /* submit_and_wait guarantees the batch completed (or timed out with a
     * queue-idle fallback), so the pool is safe to recycle either way. */
    transient_pool_release(d, pool, d->graphics_family, cmd, VK_NULL_HANDLE);
    if (vr != VK_SUCCESS) {
        optics_gfx_result r = submit_result(vr);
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
