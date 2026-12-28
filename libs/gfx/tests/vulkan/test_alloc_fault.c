/*
 * Allocator fault-injection test.
 *
 * ELF resolves the Vulkan calls below to this executable before libvulkan.
 * Unarmed calls pass through to the driver via RTLD_NEXT.
 *
 * Covers:
 *   A. pool-block allocation failure -> OPTICS_GFX_ERROR_OUT_OF_MEMORY,
 *      structured error info, no leaked accounting, device still healthy
 *   B. reclaim-and-retry: an empty pooled block is handed back to the
 *      driver so a retry after one injected failure SUCCEEDS
 *   C. dedicated-path failure (>= 16 MiB) -> OPTICS_GFX_ERROR_OUT_OF_MEMORY
 *      after both the attempt and the reclaim-retry are failed, followed
 *      by an exact-size allocation with stricter offset alignment
 *   D. surface setup unwinds a failed frame fence without destroying
 *      the invalid output handle or leaking earlier objects
 *   E. an unsubmitted recording cannot poison a later frame, and device
 *      loss stays distinguishable from a transient allocation failure
 */
#include "gfx_test.h"
#include "optics_test.h"
#include <optics/gfx.h>
#include <optics/gfx/observe.h>
#include <optics/gfx/vulkan.h>

#include <dlfcn.h>
#include <stdatomic.h>

static atomic_int g_fail_remaining;
static atomic_uint g_injected_calls;
static thread_local bool probe_dedicated;
static thread_local VkDeviceSize required_size, allocated_size;
static thread_local bool fail_frame_fence;
static thread_local bool fail_end, fail_submit, fail_wait;

#define POISON_FENCE ((VkFence)(uintptr_t)UINTPTR_MAX)

VKAPI_ATTR VkResult VKAPI_CALL vkEndCommandBuffer(VkCommandBuffer cmd) {
    if (fail_end) {
        fail_end = false;
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    static PFN_vkEndCommandBuffer real_fn;
    if (!real_fn)
        *(void **)(&real_fn) = dlsym(RTLD_NEXT, "vkEndCommandBuffer");
    return real_fn(cmd);
}

VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2(VkQueue queue, uint32_t count,
                                              const VkSubmitInfo2 *submits, VkFence fence) {
    if (fail_submit) {
        fail_submit = false;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    static PFN_vkQueueSubmit2 real_fn;
    if (!real_fn)
        *(void **)(&real_fn) = dlsym(RTLD_NEXT, "vkQueueSubmit2");
    return real_fn(queue, count, submits, fence);
}

VKAPI_ATTR VkResult VKAPI_CALL vkWaitForFences(VkDevice device, uint32_t count,
                                               const VkFence *fences, VkBool32 all,
                                               uint64_t timeout) {
    if (fail_wait) {
        fail_wait = false;
        return VK_ERROR_DEVICE_LOST;
    }
    static PFN_vkWaitForFences real_fn;
    if (!real_fn)
        *(void **)(&real_fn) = dlsym(RTLD_NEXT, "vkWaitForFences");
    return real_fn(device, count, fences, all, timeout);
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateFence(VkDevice device, const VkFenceCreateInfo *info,
                                             const VkAllocationCallbacks *alloc, VkFence *out) {
    if (fail_frame_fence && (info->flags & VK_FENCE_CREATE_SIGNALED_BIT)) {
        fail_frame_fence = false;
        *out = POISON_FENCE;
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    static PFN_vkCreateFence real_fn;
    if (!real_fn)
        *(void **)(&real_fn) = dlsym(RTLD_NEXT, "vkCreateFence");
    return real_fn(device, info, alloc, out);
}

VKAPI_ATTR void VKAPI_CALL vkDestroyFence(VkDevice device, VkFence fence,
                                          const VkAllocationCallbacks *alloc) {
    OT_REQUIRE(fence != POISON_FENCE);
    static PFN_vkDestroyFence real_fn;
    if (!real_fn)
        *(void **)(&real_fn) = dlsym(RTLD_NEXT, "vkDestroyFence");
    real_fn(device, fence, alloc);
}

static uint64_t live_objects(optics_gfx_device *d, const char *kind) {
    optics_gfx_observe_counters counters = {};
    optics_gfx_result r = optics_gfx_observe_read_counters(
        d,
        &(optics_gfx_observe_read_counters_opts){
            .scope = OPTICS_GFX_SCOPE_DEVICE, .kind = kind, .owner = "gfx/core", .out = &counters});
    OT_REQUIRE(r == OPTICS_GFX_OK || r == OPTICS_GFX_ERROR_OUT_OF_RANGE);
    return counters.live;
}

VKAPI_ATTR void VKAPI_CALL vkGetBufferMemoryRequirements2(
    VkDevice device, const VkBufferMemoryRequirementsInfo2 *info, VkMemoryRequirements2 *out) {
    static PFN_vkGetBufferMemoryRequirements2 real_fn;
    if (!real_fn)
        *(void **)(&real_fn) = dlsym(RTLD_NEXT, "vkGetBufferMemoryRequirements2");
    real_fn(device, info, out);
    if (probe_dedicated) {
        /* Offset zero satisfies any alignment. Preserve the driver's exact size,
         * but ensure rounding it up would change the allocation on every GPU. */
        VkMemoryRequirements *mr = &out->memoryRequirements;
        required_size = mr->size;
        OT_REQUIRE(mr->alignment > 0 && mr->size <= UINT64_MAX / 2);
        while (mr->alignment <= mr->size)
            mr->alignment *= 2;
    }
}

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice device,
                                                const VkMemoryAllocateInfo *pAllocateInfo,
                                                const VkAllocationCallbacks *pAllocator,
                                                VkDeviceMemory *pMemory) {
    static PFN_vkAllocateMemory real_fn;
    if (!real_fn)
        *(void **)(&real_fn) = dlsym(RTLD_NEXT, "vkAllocateMemory");

    int remaining = atomic_load_explicit(&g_fail_remaining, memory_order_acquire);
    while (remaining > 0 &&
           !atomic_compare_exchange_weak_explicit(&g_fail_remaining, &remaining, remaining - 1,
                                                  memory_order_acq_rel, memory_order_acquire)) {
    }
    if (remaining > 0) {
        atomic_fetch_add_explicit(&g_injected_calls, 1, memory_order_relaxed);
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    if (probe_dedicated) {
        const VkMemoryDedicatedAllocateInfo *ded = pAllocateInfo->pNext;
        OT_REQUIRE(ded && ded->sType == VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO);
        OT_REQUIRE(ded->buffer != VK_NULL_HANDLE);
        allocated_size = pAllocateInfo->allocationSize;
        OT_REQUIRE(allocated_size == required_size);
    }
    return real_fn(device, pAllocateInfo, pAllocator, pMemory);
}

static void fail_next(int n) {
    atomic_store_explicit(&g_fail_remaining, n, memory_order_release);
}

int main(void) {
    optics_gfx_device *d = optics_gfx_test_make_headless_device();
    if (!d) {
        fprintf(stderr, "test_alloc_fault: no Vulkan device available; skipping\n");
        OT_SKIP("no Vulkan device");
    }

    /* --- A: pool-block vkAllocateMemory failure is reported as
     *     OPTICS_GFX_ERROR_OUT_OF_MEMORY with the VkResult preserved, leaves
     *     the allocator accounting untouched, and the device recovers
     *     for the very next request. --- */
    {
        optics_gfx_memory_stats before;
        optics_gfx_device_memory_stats(d, &before);

        fail_next(1);
        optics_gfx_buffer_desc bd = OPTICS_GFX_BUFFER_DESC_INIT;
        bd.size = 256;
        bd.usage = OPTICS_GFX_BUFFER_USAGE_UNIFORM;
        bd.location = OPTICS_GFX_BUFFER_HOST_VISIBLE;
        optics_gfx_buffer *b = nullptr;
        OT_EXPECT(optics_gfx_buffer_create(d, &bd, &b) == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
        OT_EXPECT(b == nullptr);

        optics_gfx_error_info err;
        optics_gfx_get_last_error(&err);
        OT_EXPECT(err.code == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
        OT_EXPECT(err.backend_code == VK_ERROR_OUT_OF_DEVICE_MEMORY);

        optics_gfx_memory_stats after;
        optics_gfx_device_memory_stats(d, &after);
        OT_EXPECT(after.live_allocations == before.live_allocations);
        OT_EXPECT(after.bytes_in_use == before.bytes_in_use);

        /* No injection left: the same request succeeds. */
        OT_EXPECT(optics_gfx_buffer_create(d, &bd, &b) == OPTICS_GFX_OK);
        optics_gfx_buffer_release(b);
    }

    /* --- B: reclaim-and-retry. Park an empty pooled block (create a
     *     buffer, release it, then sweep the retire zombie via an
     *     image upload). An image allocate then needs a fresh pool
     *     block; the first attempt fails (injected), the allocator
     *     reclaims the empty buffer block, and the retry must SUCCEED. --- */
    {
        optics_gfx_buffer_desc bd = OPTICS_GFX_BUFFER_DESC_INIT;
        bd.size = 256;
        bd.usage = OPTICS_GFX_BUFFER_USAGE_UNIFORM;
        bd.location = OPTICS_GFX_BUFFER_HOST_VISIBLE;
        optics_gfx_buffer *empty = nullptr;
        OT_EXPECT(optics_gfx_buffer_create(d, &bd, &empty) == OPTICS_GFX_OK);
        optics_gfx_buffer_release(empty);

        /* Advance the graphics serial past the buffer's retire zombie:
         * a real upload's fence wait sweeps it, emptying the block. */
        optics_gfx_image_desc sweep_desc = {
            .type = OPTICS_GFX_TYPE_IMAGE_DESC,
            .width = 8,
            .height = 8,
            .format = OPTICS_GFX_FORMAT_RGBA8_UNORM,
        };
        optics_gfx_image *sweeper = nullptr;
        OT_EXPECT(optics_gfx_image_create(d, &sweep_desc, &sweeper) == OPTICS_GFX_OK);

        optics_gfx_memory_stats before;
        optics_gfx_device_memory_stats(d, &before);

        fail_next(1);
        optics_gfx_image *img = nullptr;
        optics_gfx_result r = optics_gfx_image_create(d, &sweep_desc, &img);
        OT_EXPECT(r == OPTICS_GFX_OK); /* retry after reclaim recovered */
        OT_EXPECT(img != nullptr);
        OT_EXPECT(atomic_load(&g_injected_calls) > 0);

        /* No unbounded growth: the retried block replaced the reclaimed
         * one rather than piling on. */
        optics_gfx_memory_stats after;
        optics_gfx_device_memory_stats(d, &after);
        OT_EXPECT(after.live_allocations == before.live_allocations + 1);

        optics_gfx_image_release(img);
        optics_gfx_image_release(sweeper);
    }

    /* --- C: dedicated-path failure. A >= 16 MiB buffer bypasses the
     *     pool; failing both the first attempt and the reclaim-retry
     *     must surface OPTICS_GFX_ERROR_OUT_OF_MEMORY with clean accounting. --- */
    {
        optics_gfx_memory_stats before;
        optics_gfx_device_memory_stats(d, &before);

        fail_next(2);
        optics_gfx_buffer_desc bd = OPTICS_GFX_BUFFER_DESC_INIT;
        bd.size = 16u * 1024 * 1024;
        bd.usage = OPTICS_GFX_BUFFER_USAGE_STORAGE;
        bd.location = OPTICS_GFX_BUFFER_GPU_LOCAL;
        optics_gfx_buffer *big = nullptr;
        OT_EXPECT(optics_gfx_buffer_create(d, &bd, &big) == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
        OT_EXPECT(big == nullptr);

        optics_gfx_memory_stats after;
        optics_gfx_device_memory_stats(d, &after);
        OT_EXPECT(after.live_allocations == before.live_allocations);
        OT_EXPECT(after.bytes_in_use == before.bytes_in_use);

        /* Healthy again afterwards. The dedicated allocation and both
         * counters must use the exact size, without pool padding. */
        before = after;
        probe_dedicated = true;
        OT_REQUIRE(optics_gfx_buffer_create(d, &bd, &big) == OPTICS_GFX_OK);
        probe_dedicated = false;
        OT_EXPECT(required_size >= bd.size && allocated_size == required_size);
        optics_gfx_device_memory_stats(d, &after);
        OT_EXPECT(after.bytes_in_use == before.bytes_in_use + required_size);
        OT_EXPECT(after.bytes_reserved == before.bytes_reserved + required_size);
        optics_gfx_buffer_release(big);
    }

    /* D. The command pool and acquire semaphore already exist when the
     * frame fence fails. Semaphores and fences share the vk_fence row. */
    {
        OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
        const uint64_t pools = live_objects(d, "vk_cmd");
        const uint64_t fences = live_objects(d, "vk_fence");
        optics_gfx_surface_desc desc = OPTICS_GFX_SURFACE_DESC_INIT;
        desc.width = desc.height = 64;
        optics_gfx_surface *surface = nullptr;
        fail_frame_fence = true;
        OT_REQUIRE(optics_gfx_surface_create(d, &desc, &surface) ==
                   OPTICS_GFX_ERROR_BACKEND_FAILURE);
        OT_REQUIRE(!fail_frame_fence && surface == nullptr);
        optics_gfx_error_info error;
        optics_gfx_get_last_error(&error);
        OT_EXPECT(error.backend_code == VK_ERROR_OUT_OF_HOST_MEMORY);
        OT_EXPECT(live_objects(d, "vk_cmd") == pools);
        OT_EXPECT(live_objects(d, "vk_fence") == fences);

        OT_REQUIRE(optics_gfx_surface_create(d, &desc, &surface) == OPTICS_GFX_OK);
        OT_EXPECT(live_objects(d, "vk_cmd") > pools);
        OT_EXPECT(live_objects(d, "vk_fence") > fences);
        optics_gfx_surface_release(surface);
        OT_EXPECT(live_objects(d, "vk_cmd") == pools);
        OT_EXPECT(live_objects(d, "vk_fence") == fences);
    }

    /* E. Recording and queue failure both retire the frame borrow. The
     * latter also leaves a reset fence and timestamps that can never signal. */
    {
        optics_gfx_surface_desc desc = OPTICS_GFX_SURFACE_DESC_INIT;
        desc.width = desc.height = 64;
        optics_gfx_surface *surface = nullptr;
        OT_REQUIRE(optics_gfx_surface_create(d, &desc, &surface) == OPTICS_GFX_OK);
        optics_gfx_frame *frame = nullptr;
        optics_gfx_frame_begin_desc begin = OPTICS_GFX_FRAME_BEGIN_DESC_INIT;
        begin.timeout_ns = 100000000;
        optics_gfx_error_info error;
        for (unsigned i = 0; i < 3; ++i) {
            OT_REQUIRE(optics_gfx_surface_begin_frame(surface, &begin, &frame) == OPTICS_GFX_OK);
            optics_gfx_frame_timestamp_begin(frame, "rejected");
            optics_gfx_frame_timestamp_end(frame);
            fail_end = i == 0;
            fail_submit = i != 0;
            fail_frame_fence = i == 2; /* replacement fence allocation also fails */
            OT_REQUIRE(optics_gfx_frame_submit(frame) == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
            OT_EXPECT(!fail_end && !fail_submit && !fail_frame_fence);
            optics_gfx_get_last_error(&error);
            OT_EXPECT(error.code == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
            OT_EXPECT(error.backend_code ==
                      (i == 1 ? VK_ERROR_OUT_OF_DEVICE_MEMORY : VK_ERROR_OUT_OF_HOST_MEMORY));
            OT_EXPECT(optics_gfx_frame_get_state(frame) == OPTICS_GFX_FRAME_STATE_INVALID);
        }
        OT_REQUIRE(optics_gfx_surface_begin_frame(surface, &begin, &frame) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);

        fail_wait = true;
        OT_REQUIRE(optics_gfx_surface_begin_frame(surface, &begin, &frame) ==
                   OPTICS_GFX_ERROR_DEVICE_LOST);
        OT_EXPECT(!fail_wait && !frame);
        optics_gfx_get_last_error(&error);
        OT_EXPECT(error.code == OPTICS_GFX_ERROR_DEVICE_LOST);
        OT_EXPECT(error.backend_code == VK_ERROR_DEVICE_LOST);
        OT_EXPECT(optics_gfx_surface_begin_frame(surface, &begin, &frame) ==
                  OPTICS_GFX_ERROR_DEVICE_LOST);
        OT_EXPECT(optics_gfx_surface_resize(surface, 32, 32) == OPTICS_GFX_ERROR_DEVICE_LOST);
        optics_gfx_surface_release(surface);
    }

    optics_gfx_device_release(d);
    return OT_REPORT();
}
