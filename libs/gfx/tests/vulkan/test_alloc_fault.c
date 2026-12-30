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
 *   F. image creation failures never publish or destroy invalid handles
 *   G. host allocation failure during recording and deferred destruction
 *   H. a failed offscreen resize preserves the previous ring and snapshot
 *   I. dma-buf lease and semaphore failures permit retry on the same slot
 */
#include "gfx_test.h"
#include "optics_test.h"
#include <optics/gfx.h>
#include <optics/gfx/dmabuf.h>
#include <optics/gfx/observe.h>
#include <optics/gfx/vulkan.h>

#include <dlfcn.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <unistd.h>

static atomic_int g_fail_remaining;
static atomic_uint g_injected_calls;
static thread_local bool probe_dedicated;
static thread_local VkDeviceSize required_size, allocated_size;
static thread_local bool fail_frame_fence;
static thread_local bool fail_end, fail_submit, fail_wait;
static thread_local bool fail_image, fail_view, fail_host;
static thread_local bool fail_export_semaphore, fail_staging, fail_modifier_query;
static thread_local bool lose_device_on_bind;

#define POISON_FENCE ((VkFence)(uintptr_t)UINTPTR_MAX)
#define POISON_IMAGE ((VkImage)(uintptr_t)UINTPTR_MAX)
#define POISON_VIEW ((VkImageView)(uintptr_t)UINTPTR_MAX)
#define POISON_SEMAPHORE ((VkSemaphore)(uintptr_t)UINTPTR_MAX)
#define POISON_MEMORY ((VkDeviceMemory)(uintptr_t)UINTPTR_MAX)

VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceImageFormatProperties2(
    VkPhysicalDevice device, const VkPhysicalDeviceImageFormatInfo2 *info,
    VkImageFormatProperties2 *properties) {
    if (fail_modifier_query && info->tiling == VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT) {
        fail_modifier_query = false;
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    static PFN_vkGetPhysicalDeviceImageFormatProperties2 real_fn;
    if (!real_fn)
        *(void **)(&real_fn) = dlsym(RTLD_NEXT, "vkGetPhysicalDeviceImageFormatProperties2");
    return real_fn(device, info, properties);
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateSemaphore(VkDevice d, const VkSemaphoreCreateInfo *info,
                                                 const VkAllocationCallbacks *alloc,
                                                 VkSemaphore *out) {
    if (fail_export_semaphore && info->pNext) {
        fail_export_semaphore = false;
        *out = POISON_SEMAPHORE;
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    static PFN_vkCreateSemaphore real_fn;
    if (!real_fn)
        *(void **)(&real_fn) = dlsym(RTLD_NEXT, "vkCreateSemaphore");
    return real_fn(d, info, alloc, out);
}

VKAPI_ATTR void VKAPI_CALL vkDestroySemaphore(VkDevice d, VkSemaphore semaphore,
                                              const VkAllocationCallbacks *alloc) {
    OT_REQUIRE(semaphore != POISON_SEMAPHORE);
    static PFN_vkDestroySemaphore real_fn;
    if (!real_fn)
        *(void **)(&real_fn) = dlsym(RTLD_NEXT, "vkDestroySemaphore");
    real_fn(d, semaphore, alloc);
}

VKAPI_ATTR VkResult VKAPI_CALL vkBindImageMemory(VkDevice d, VkImage image, VkDeviceMemory memory,
                                                 VkDeviceSize offset) {
    if (lose_device_on_bind) {
        lose_device_on_bind = false;
        return VK_ERROR_DEVICE_LOST;
    }
    static PFN_vkBindImageMemory real_fn;
    if (!real_fn)
        *(void **)(&real_fn) = dlsym(RTLD_NEXT, "vkBindImageMemory");
    return real_fn(d, image, memory, offset);
}

VKAPI_ATTR void VKAPI_CALL vkFreeMemory(VkDevice d, VkDeviceMemory memory,
                                        const VkAllocationCallbacks *alloc) {
    OT_REQUIRE(memory != POISON_MEMORY);
    static PFN_vkFreeMemory real_fn;
    if (!real_fn)
        *(void **)(&real_fn) = dlsym(RTLD_NEXT, "vkFreeMemory");
    real_fn(d, memory, alloc);
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateBuffer(VkDevice d, const VkBufferCreateInfo *info,
                                              const VkAllocationCallbacks *alloc, VkBuffer *out) {
    if (fail_staging && (info->usage & VK_BUFFER_USAGE_TRANSFER_DST_BIT)) {
        fail_staging = false;
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    static PFN_vkCreateBuffer real_fn;
    if (!real_fn)
        *(void **)(&real_fn) = dlsym(RTLD_NEXT, "vkCreateBuffer");
    return real_fn(d, info, alloc, out);
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(VkDevice d, const VkImageCreateInfo *info,
                                             const VkAllocationCallbacks *alloc, VkImage *out) {
    if (fail_image) {
        fail_image = false;
        *out = POISON_IMAGE;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    static PFN_vkCreateImage real_fn;
    if (!real_fn)
        *(void **)(&real_fn) = dlsym(RTLD_NEXT, "vkCreateImage");
    return real_fn(d, info, alloc, out);
}

VKAPI_ATTR void VKAPI_CALL vkDestroyImage(VkDevice d, VkImage image,
                                          const VkAllocationCallbacks *alloc) {
    OT_REQUIRE(image != POISON_IMAGE);
    static PFN_vkDestroyImage real_fn;
    if (!real_fn)
        *(void **)(&real_fn) = dlsym(RTLD_NEXT, "vkDestroyImage");
    real_fn(d, image, alloc);
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(VkDevice d, const VkImageViewCreateInfo *info,
                                                 const VkAllocationCallbacks *alloc,
                                                 VkImageView *out) {
    if (fail_view) {
        fail_view = false;
        *out = POISON_VIEW;
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    static PFN_vkCreateImageView real_fn;
    if (!real_fn)
        *(void **)(&real_fn) = dlsym(RTLD_NEXT, "vkCreateImageView");
    return real_fn(d, info, alloc, out);
}

VKAPI_ATTR void VKAPI_CALL vkDestroyImageView(VkDevice d, VkImageView view,
                                              const VkAllocationCallbacks *alloc) {
    OT_REQUIRE(view != POISON_VIEW);
    static PFN_vkDestroyImageView real_fn;
    if (!real_fn)
        *(void **)(&real_fn) = dlsym(RTLD_NEXT, "vkDestroyImageView");
    real_fn(d, view, alloc);
}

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
        *pMemory = POISON_MEMORY;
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

static void image_failures(optics_gfx_device *d) {
    optics_gfx_image_desc desc = OPTICS_GFX_IMAGE_DESC_INIT;
    desc.width = desc.height = 8;
    desc.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
    optics_gfx_image *image = nullptr;
    const uint64_t before = live_objects(d, "vk_image");
    optics_gfx_device_limits limits;
    OT_REQUIRE(optics_gfx_device_get_limits(d, &limits) == OPTICS_GFX_OK);
    if (limits.max_image_dimension2d < UINT32_MAX) {
        desc.width = limits.max_image_dimension2d + 1;
        fail_image = true;
        OT_REQUIRE(optics_gfx_image_create(d, &desc, &image) == OPTICS_GFX_ERROR_OUT_OF_RANGE);
        OT_EXPECT(fail_image && !image); /* rejected before calling the driver */
        fail_image = false;
        desc.width = 8;
    }
    for (unsigned i = 0; i < 2; ++i) {
        fail_image = i == 0;
        fail_view = i == 1;
        OT_REQUIRE(optics_gfx_image_create(d, &desc, &image) == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
        OT_EXPECT(!fail_image && !fail_view && !image);
        optics_gfx_error_info error;
        optics_gfx_get_last_error(&error);
        OT_EXPECT(error.backend_code ==
                  (i == 0 ? VK_ERROR_OUT_OF_DEVICE_MEMORY : VK_ERROR_OUT_OF_HOST_MEMORY));
        OT_EXPECT(live_objects(d, "vk_image") == before);
    }
    OT_REQUIRE(optics_gfx_image_create(d, &desc, &image) == OPTICS_GFX_OK);
    optics_gfx_image_release(image);
}

static void *host_alloc(size_t bytes, void *user) {
    (void)user;
    if (fail_host) {
        fail_host = false;
        return nullptr;
    }
    return malloc(bytes);
}

static void host_free(void *ptr, void *user) {
    (void)user;
    free(ptr);
}

static void resize_failures(optics_gfx_device *d) {
    optics_gfx_surface_readback_desc rb = OPTICS_GFX_SURFACE_READBACK_DESC_INIT;
    rb.require_readback = true;
    optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
    sd.width = sd.height = 8;
    sd.next = &rb;
    optics_gfx_surface *s = nullptr;
    OT_REQUIRE(optics_gfx_surface_create(d, &sd, &s) == OPTICS_GFX_OK);
    const uint64_t images = live_objects(d, "vk_image");
    optics_gfx_frame *frame = nullptr;
    for (unsigned i = 0; i < 4; ++i) {
        OT_REQUIRE(optics_gfx_surface_begin_frame(s, nullptr, &frame) == OPTICS_GFX_OK);
        optics_gfx_pass_attachment color = {
            .load_op = OPTICS_GFX_LOAD_CLEAR,
            .store_op = OPTICS_GFX_STORE_STORE,
            .clear_color = {(float)(i % 2), 0.0f, 0.0f, 1.0f},
        };
        optics_gfx_pass_desc pass = {
            .type = OPTICS_GFX_TYPE_PASS_DESC,
            .color_attachment_count = 1,
            .color_attachments = &color,
        };
        optics_gfx_frame_begin_pass(frame, &pass);
        optics_gfx_frame_end_pass(frame);
        OT_REQUIRE(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
        fail_host = i == 0;
        fail_image = i == 1;
        fail_view = i == 2;
        fail_staging = i == 3;
        OT_REQUIRE(optics_gfx_surface_resize(s, 512, 512) == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
        OT_REQUIRE(!fail_host && !fail_image && !fail_view && !fail_staging);
        optics_gfx_surface_info info = {};
        optics_gfx_surface_get_info(s, &info);
        OT_REQUIRE(info.width == 8 && info.height == 8 && info.image_count == 1);
        OT_EXPECT(live_objects(d, "vk_image") == images);
        uint8_t pixels[8 * 8 * 4] = {};
        OT_REQUIRE(optics_gfx_surface_read_pixels(s, pixels, sizeof(pixels)) == OPTICS_GFX_OK);
        OT_EXPECT(pixels[0] == (i % 2) * 255 && pixels[3] == 255);
    }
    OT_REQUIRE(optics_gfx_surface_begin_frame(s, nullptr, &frame) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_surface_resize(s, UINT32_MAX, 16) == OPTICS_GFX_ERROR_OUT_OF_RANGE);
    OT_EXPECT(optics_gfx_frame_get_state(frame) == OPTICS_GFX_FRAME_STATE_RECORDING);
    OT_REQUIRE(optics_gfx_surface_resize(s, 16, 16) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_frame_get_state(frame) == OPTICS_GFX_FRAME_STATE_INVALID);
    bool ready;
    OT_EXPECT(optics_gfx_surface_read_pixels_ready(s, &ready) == OPTICS_GFX_ERROR_INVALID_STATE);
    OT_REQUIRE(optics_gfx_surface_begin_frame(s, nullptr, &frame) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
    optics_gfx_surface_release(s);
}

static void export_failures(optics_gfx_device *d) {
    if (!optics_gfx_dmabuf_sync_supported(d))
        return;
    optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
    sd.width = sd.height = 32;
    optics_gfx_surface *s = nullptr;
    OT_REQUIRE(optics_gfx_surface_create(d, &sd, &s) == OPTICS_GFX_OK);
    if (!optics_gfx_surface_exportable(s)) {
        optics_gfx_surface_release(s);
        return;
    }
    optics_gfx_frame *frame = nullptr;
    OT_REQUIRE(optics_gfx_surface_begin_frame(s, nullptr, &frame) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
    fail_export_semaphore = true;
    OT_REQUIRE(optics_gfx_surface_begin_frame(s, nullptr, &frame) ==
               OPTICS_GFX_ERROR_OUT_OF_MEMORY);
    OT_REQUIRE(!fail_export_semaphore && !frame);
    OT_REQUIRE(optics_gfx_surface_begin_frame(s, nullptr, &frame) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
    /* Modifier negotiation must not treat host OOM as permission to
     * choose a different format or drop the old exportable ring. */
    fail_host = true;
    OT_REQUIRE(optics_gfx_surface_resize(s, 64, 64) == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
    OT_REQUIRE(!fail_host && optics_gfx_surface_exportable(s));
    fail_modifier_query = true;
    OT_REQUIRE(optics_gfx_surface_resize(s, 64, 64) == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
    OT_REQUIRE(!fail_modifier_query && optics_gfx_surface_exportable(s));
    for (unsigned i = 0; i < 4; ++i) {
        fail_image = i == 0;
        if (i == 1)
            fail_next(1);
        fail_view = i == 2;
        fail_export_semaphore = i == 3;
        OT_REQUIRE(optics_gfx_surface_resize(s, 64, 64) == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
        OT_REQUIRE(!fail_image && !fail_view && !fail_export_semaphore);
        OT_REQUIRE(optics_gfx_surface_exportable(s));
        optics_gfx_error_info error;
        optics_gfx_get_last_error(&error);
        OT_EXPECT(error.code == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
        OT_EXPECT(error.backend_code ==
                  (i < 2 ? VK_ERROR_OUT_OF_DEVICE_MEMORY : VK_ERROR_OUT_OF_HOST_MEMORY));
    }
    int memory = -1, sync_fd = -1;
    optics_gfx_surface_dmabuf_lease *lease = nullptr;
    fail_host = true;
    OT_REQUIRE(optics_gfx_surface_export_dmabuf_explicit(s, &memory, &sync_fd, &lease) ==
               OPTICS_GFX_ERROR_OUT_OF_MEMORY);
    OT_REQUIRE(!fail_host && memory == -1 && sync_fd == -1 && !lease);
    OT_REQUIRE(optics_gfx_surface_export_dmabuf_explicit(s, &memory, &sync_fd, &lease) ==
               OPTICS_GFX_OK);
    OT_REQUIRE(lease && memory >= 0);
    close(memory);
    if (sync_fd >= 0)
        close(sync_fd);
    optics_gfx_surface_dmabuf_lease_release(lease);
    lose_device_on_bind = true;
    OT_REQUIRE(optics_gfx_surface_resize(s, 64, 64) == OPTICS_GFX_ERROR_DEVICE_LOST);
    OT_REQUIRE(!lose_device_on_bind);
    OT_EXPECT(optics_gfx_surface_begin_frame(s, nullptr, &frame) == OPTICS_GFX_ERROR_DEVICE_LOST);
    OT_EXPECT(optics_gfx_surface_resize(s, 32, 32) == OPTICS_GFX_ERROR_DEVICE_LOST);
    optics_gfx_surface_release(s);
}

static void host_failures(optics_gfx_device *other) {
    optics_gfx_device_desc dd = OPTICS_GFX_DEVICE_DESC_INIT;
    optics_gfx_device_features_desc features = OPTICS_GFX_DEVICE_FEATURES_DESC_INIT;
    features.optional =
        OPTICS_GFX_DEVICE_FEATURE_DMABUF | OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE;
    dd.next = &features;
    dd.headless = true;
    dd.frames_in_flight = 1;
    dd.allocator = (optics_gfx_allocator){.alloc = host_alloc, .free = host_free};
    optics_gfx_device *d = nullptr;
    OT_REQUIRE(optics_gfx_device_create(&dd, &d) == OPTICS_GFX_OK);
    resize_failures(d);
    export_failures(d);
    optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
    sd.width = sd.height = 8;
    optics_gfx_surface *s = nullptr;
    OT_REQUIRE(optics_gfx_surface_create(d, &sd, &s) == OPTICS_GFX_OK);
    optics_gfx_target_desc td = OPTICS_GFX_TARGET_DESC_INIT;
    td.width = td.height = 8;
    td.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
    td.usage = OPTICS_GFX_TARGET_COLOR;
    optics_gfx_target *local = nullptr, *foreign = nullptr;
    OT_REQUIRE(optics_gfx_target_create(d, &td, &local) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_target_create(other, &td, &foreign) == OPTICS_GFX_OK);
    optics_gfx_frame *f = nullptr;
    OT_REQUIRE(optics_gfx_surface_begin_frame(s, nullptr, &f) == OPTICS_GFX_OK);
    optics_gfx_frame_prepare_target(f, foreign);
    optics_gfx_frame_begin_pass(f, nullptr);
    OT_EXPECT(!optics_gfx_frame_has_active_pass(f));
    OT_REQUIRE(optics_gfx_frame_submit(f) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    optics_gfx_target_release(foreign);

    OT_REQUIRE(optics_gfx_surface_begin_frame(s, nullptr, &f) == OPTICS_GFX_OK);
    fail_host = true; /* first allocation of the frame's resource list */
    optics_gfx_frame_prepare_target(f, local);
    OT_REQUIRE(!fail_host);
    OT_REQUIRE(optics_gfx_frame_submit(f) == OPTICS_GFX_ERROR_OUT_OF_MEMORY);

    optics_gfx_canvas_desc cd = OPTICS_GFX_CANVAS_DESC_INIT;
    cd.surface = s;
    optics_gfx_canvas *canvas = nullptr;
    OT_REQUIRE(optics_gfx_canvas_create(&cd, &canvas) == OPTICS_GFX_OK);
    optics_gfx_canvas_pass_desc pass = OPTICS_GFX_CANVAS_PASS_DESC_INIT;
    OT_REQUIRE(optics_gfx_surface_begin_frame(s, nullptr, &f) == OPTICS_GFX_OK);
    pass.frame = f;
    optics_gfx_frame_begin_pass(f, nullptr);
    OT_EXPECT(optics_gfx_canvas_begin(canvas, &pass) == OPTICS_GFX_ERROR_INVALID_STATE);
    optics_gfx_frame_prepare_target(f, local);
    OT_REQUIRE(optics_gfx_frame_submit(f) == OPTICS_GFX_ERROR_INVALID_STATE);

    OT_REQUIRE(optics_gfx_surface_begin_frame(s, nullptr, &f) == OPTICS_GFX_OK);
    pass.frame = f;
    OT_REQUIRE(optics_gfx_canvas_begin(canvas, &pass) == OPTICS_GFX_OK);
    optics_gfx_frame_prepare_target(f, local);
    OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_ERROR_INVALID_STATE);
    OT_EXPECT(optics_gfx_canvas_begin(canvas, &pass) == OPTICS_GFX_ERROR_INVALID_STATE);
    OT_REQUIRE(optics_gfx_frame_submit(f) == OPTICS_GFX_ERROR_INVALID_STATE);

    OT_REQUIRE(optics_gfx_surface_begin_frame(s, nullptr, &f) == OPTICS_GFX_OK);
    optics_gfx_frame_prepare_target(f, local);
    pass.frame = f;
    OT_REQUIRE(optics_gfx_canvas_begin(canvas, &pass) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_frame_submit(f) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_frame_present(f) == OPTICS_GFX_OK);
    optics_gfx_target_release(local);
    optics_gfx_canvas_release(canvas);
    optics_gfx_surface_release(s);

    /* Retire-node allocation failure falls back to synchronous destruction.
     * The other live wrapper must still be counted. */
    optics_gfx_image_desc id = OPTICS_GFX_IMAGE_DESC_INIT;
    id.width = id.height = 8;
    id.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
    optics_gfx_sampler_desc sampler_desc = OPTICS_GFX_SAMPLER_DESC_INIT;
    optics_gfx_image *images[2] = {};
    optics_gfx_sampler *samplers[2] = {};
    const uint64_t ni = live_objects(d, "vk_image"), ns = live_objects(d, "vk_sampler");
    for (unsigned i = 0; i < 2; ++i) {
        OT_REQUIRE(optics_gfx_image_create(d, &id, &images[i]) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_sampler_create(d, &sampler_desc, &samplers[i]) == OPTICS_GFX_OK);
    }
    for (unsigned i = 0; i < 2; ++i) {
        fail_host = i == 0;
        optics_gfx_image_release(images[i]);
        OT_EXPECT(!fail_host && live_objects(d, "vk_image") == ni + 1 - i);
        fail_host = i == 0;
        optics_gfx_sampler_release(samplers[i]);
        OT_EXPECT(!fail_host && live_objects(d, "vk_sampler") == ns + 1 - i);
    }
    optics_gfx_device_release(d);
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

    host_failures(d);
    image_failures(d);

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
