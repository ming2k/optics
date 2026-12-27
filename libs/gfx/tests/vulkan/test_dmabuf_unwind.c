/*
 * Deterministic fault-injection and unwind verification for
 * optics_gfx_image_import_dmabuf (compiled directly against libs/gfx/src/vulkan/dmabuf.c).
 *
 * Covers the boundaries that a live GPU driver cannot trigger reliably:
 *   - Lavapipe disjoint rejection before any Vulkan image/memory/submit call,
 *     contrasted with same-FD and dup()-FD single-allocation imports.
 *   - Second-plane allocation/property failure after plane 0 succeeded.
 *   - Bind, chroma view, bindless, and colour-init failures before acquire submit.
 *   - Acquire transition submission failures (DEVICE_LOST, TIMEOUT, BACKEND_FAILURE).
 *   - Host OOM and error-code distinguishability.
 *   - Exact-once resource teardown, zero acquire submit on pre-submit failure,
 *     caller FD ownership preservation on error, and zero leaked dup'd FDs.
 */
#include "image_internal.h"
#include "optics_test.h"
#include <optics/gfx/dmabuf.h>

#include <dirent.h>
#include <drm/drm_fourcc.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

typedef struct mock_state {
    VkDriverId driver_id;
    bool disjoint_supported;
    bool importable;

    uint32_t fail_fd_props_on_call;
    uint32_t fail_alloc_on_call;
    VkResult fail_alloc_result;
    bool fail_bind;
    uint32_t fail_view_on_call;
    uint32_t fail_bindless_on_call;
    optics_gfx_result fail_init_color_result;
    bool fail_transient_cmd;
    bool fail_end_cmd;
    VkResult fail_submit_result;
    uint32_t fail_internal_alloc_on_call;

    uint32_t fd_props_calls;
    uint32_t create_image_calls;
    uint32_t destroy_image_calls;
    uint32_t live_images;

    uint32_t alloc_mem_calls;
    uint32_t free_mem_calls;
    uint32_t live_mems;

    uint32_t bind_calls;
    uint32_t last_bind_count;
    VkImageAspectFlags last_bind_aspects[OPTICS_GFX_DMABUF_MAX_PLANES];

    uint32_t create_view_calls;
    uint32_t destroy_view_calls;
    uint32_t live_views;

    uint32_t bindless_reg_calls;
    uint32_t bindless_rel_calls;
    uint32_t live_bindless;

    uint32_t color_init_calls;
    uint32_t color_rel_calls;
    uint32_t live_colors;

    uint32_t sem_create_calls;
    uint32_t sem_destroy_calls;
    uint32_t live_sems;

    uint32_t cmd_pool_create_calls;
    uint32_t cmd_pool_destroy_calls;
    uint32_t live_cmd_pools;

    uint32_t submit_calls;
    uint32_t park_calls;
    VkSemaphore imported_sem;
    VkSemaphore parked_sem;
    VkCommandPool parked_pool;

    uint32_t device_retains;
    uint32_t device_releases;
    uint32_t internal_alloc_calls;
    uint32_t internal_allocs;
    uint32_t internal_frees;
    VkDeviceSize external_bytes_noted;
} mock_state;

static mock_state g_mock = {};
static uint64_t g_handle_seq = 0x1000u;

static void mock_reset(VkDriverId driver_id) {
    g_mock = (mock_state){
        .driver_id = driver_id,
        .disjoint_supported = true,
        .importable = true,
        .fail_alloc_result = VK_ERROR_OUT_OF_DEVICE_MEMORY,
        .fail_init_color_result = OPTICS_GFX_OK,
        .fail_submit_result = VK_SUCCESS,
    };
}

static uint64_t next_handle(void) {
    return ++g_handle_seq;
}

static bool fd_is_open(int fd) {
    return fd >= 0 && fcntl(fd, F_GETFD) != -1;
}

static int count_open_fds(void) {
    DIR *dir = opendir("/proc/self/fd");
    if (!dir)
        return -1;
    int count = 0;
    while (readdir(dir) != nullptr)
        ++count;
    closedir(dir);
    return count;
}

static int make_memfd(void) {
    int fd = memfd_create("optics-dmabuf-unwind", MFD_CLOEXEC);
    OT_REQUIRE(fd >= 0);
    return fd;
}

/* ------------------------------------------------------------------ */
/*  Mock internal gfx & Vulkan entry points referenced by dmabuf.c    */
/* ------------------------------------------------------------------ */

VkFormat optics_gfx_format_to_vk(optics_gfx_format f) {
    switch (f) {
    case OPTICS_GFX_FORMAT_RGBA8_UNORM:
        return VK_FORMAT_R8G8B8A8_UNORM;
    case OPTICS_GFX_FORMAT_BGRA8_UNORM:
        return VK_FORMAT_B8G8R8A8_UNORM;
    default:
        return VK_FORMAT_UNDEFINED;
    }
}

void *optics_gfx_internal_alloc(optics_gfx_device *d, size_t size) {
    (void)d;
    ++g_mock.internal_alloc_calls;
    if (g_mock.fail_internal_alloc_on_call != 0 &&
        g_mock.internal_alloc_calls == g_mock.fail_internal_alloc_on_call) {
        return nullptr;
    }
    void *p = calloc(1u, size);
    if (p)
        ++g_mock.internal_allocs;
    return p;
}

void optics_gfx_internal_free(optics_gfx_device *d, void *p) {
    (void)d;
    if (!p)
        return;
    ++g_mock.internal_frees;
    free(p);
}

optics_gfx_device *optics_gfx_device_retain(optics_gfx_device *d) {
    ++g_mock.device_retains;
    return d;
}

void optics_gfx_device_release(optics_gfx_device *d) {
    (void)d;
    ++g_mock.device_releases;
}

void optics_gfx_vk_allocator_note_external(optics_gfx_device *d, VkDeviceSize bytes) {
    (void)d;
    g_mock.external_bytes_noted += bytes;
}

uint32_t optics_gfx_vk_find_memory_type(optics_gfx_device *d, uint32_t type_filter,
                                        VkMemoryPropertyFlags properties) {
    (void)d;
    (void)properties;
    return type_filter ? 0u : UINT32_MAX;
}

optics_gfx_result optics_gfx_bindless_register_image(optics_gfx_device *d, VkImageView view,
                                                     VkImageLayout layout,
                                                     optics_gfx_bindless_handle *out) {
    (void)d;
    (void)view;
    (void)layout;
    ++g_mock.bindless_reg_calls;
    if (g_mock.fail_bindless_on_call != 0 &&
        g_mock.bindless_reg_calls == g_mock.fail_bindless_on_call) {
        *out = OPTICS_GFX_BINDLESS_INVALID;
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    ++g_mock.live_bindless;
    *out = (optics_gfx_bindless_handle)(100u + g_mock.bindless_reg_calls);
    return OPTICS_GFX_OK;
}

void optics_gfx_bindless_release(optics_gfx_device *d, optics_gfx_bindless_handle handle) {
    (void)d;
    if (handle == OPTICS_GFX_BINDLESS_INVALID)
        return;
    ++g_mock.bindless_rel_calls;
    OT_EXPECT(g_mock.live_bindless > 0);
    if (g_mock.live_bindless > 0)
        --g_mock.live_bindless;
}

optics_gfx_result optics_gfx_image_init_color(optics_gfx_device *d, optics_gfx_image *im,
                                              const void *next_chain) {
    (void)d;
    (void)next_chain;
    ++g_mock.color_init_calls;
    if (g_mock.fail_init_color_result != OPTICS_GFX_OK)
        return g_mock.fail_init_color_result;
    im->color = calloc(1u, sizeof(*im->color));
    OT_REQUIRE(im->color != nullptr);
    ++g_mock.live_colors;
    return OPTICS_GFX_OK;
}

void optics_gfx_image_release_color(optics_gfx_device *d, optics_gfx_image_color *color) {
    (void)d;
    if (!color)
        return;
    ++g_mock.color_rel_calls;
    OT_EXPECT(g_mock.live_colors > 0);
    if (g_mock.live_colors > 0)
        --g_mock.live_colors;
    free(color);
}

VkResult optics_gfx_vk_create_semaphore(optics_gfx_device *d, const VkSemaphoreCreateInfo *info,
                                        VkSemaphore *out) {
    (void)d;
    (void)info;
    ++g_mock.sem_create_calls;
    ++g_mock.live_sems;
    *out = (VkSemaphore)(uintptr_t)next_handle();
    return VK_SUCCESS;
}

void optics_gfx_vk_semaphore_object_destroyed(optics_gfx_device *d, VkSemaphore semaphore) {
    (void)d;
    if (!semaphore)
        return;
    ++g_mock.sem_destroy_calls;
    OT_EXPECT(g_mock.live_sems > 0);
    if (g_mock.live_sems > 0)
        --g_mock.live_sems;
}

VkResult optics_gfx_vk_new_transient_cmd(optics_gfx_device *d, uint32_t family,
                                         VkCommandPool *out_pool, VkCommandBuffer *out_cmd) {
    (void)d;
    (void)family;
    ++g_mock.cmd_pool_create_calls;
    if (g_mock.fail_transient_cmd) {
        *out_pool = VK_NULL_HANDLE;
        *out_cmd = VK_NULL_HANDLE;
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    ++g_mock.live_cmd_pools;
    *out_pool = (VkCommandPool)(uintptr_t)next_handle();
    *out_cmd = (VkCommandBuffer)(uintptr_t)next_handle();
    return VK_SUCCESS;
}

void optics_gfx_vk_cmd_object_destroyed(optics_gfx_device *d, VkCommandPool pool) {
    (void)d;
    if (!pool)
        return;
    ++g_mock.cmd_pool_destroy_calls;
    OT_EXPECT(g_mock.live_cmd_pools > 0);
    if (g_mock.live_cmd_pools > 0)
        --g_mock.live_cmd_pools;
}

VkResult optics_gfx_vk_submit_upload(optics_gfx_device *d, VkQueue queue, VkCommandBuffer cmd,
                                     VkSemaphore wait_sem, VkPipelineStageFlags2 wait_stage,
                                     VkSemaphore signal_sem, VkPipelineStageFlags2 signal_stage,
                                     VkFence *out_fence, uint64_t *out_serial) {
    (void)d;
    (void)queue;
    (void)cmd;
    OT_EXPECT(wait_sem == g_mock.imported_sem);
    OT_EXPECT(wait_stage == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
    (void)signal_sem;
    (void)signal_stage;
    ++g_mock.submit_calls;
    if (g_mock.fail_submit_result != VK_SUCCESS)
        return g_mock.fail_submit_result;
    if (out_fence)
        *out_fence = (VkFence)(uintptr_t)next_handle();
    if (out_serial)
        *out_serial = 1u;
    return VK_SUCCESS;
}

void optics_gfx_vk_upload_pending_park_families(optics_gfx_device *d, VkFence fence,
                                                VkCommandPool pool, uint32_t pool_family,
                                                VkCommandBuffer pool_cmd, VkCommandPool pool2,
                                                uint32_t pool2_family, VkCommandBuffer pool2_cmd,
                                                VkSemaphore sem, optics_gfx_staging_buf *stagings,
                                                uint64_t serial) {
    (void)d;
    (void)fence;
    g_mock.parked_pool = pool;
    (void)pool_family;
    (void)pool_cmd;
    (void)pool2;
    (void)pool2_family;
    (void)pool2_cmd;
    (void)stagings;
    (void)serial;
    ++g_mock.park_calls;
    g_mock.parked_sem = sem;
}

/* Mock Vulkan C entry points */

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice physicalDevice,
                                                          VkPhysicalDeviceProperties2 *pProps) {
    (void)physicalDevice;
    for (VkBaseOutStructure *s = (VkBaseOutStructure *)pProps->pNext; s; s = s->pNext) {
        if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES) {
            VkPhysicalDeviceDriverProperties *dp = (VkPhysicalDeviceDriverProperties *)s;
            dp->driverID = g_mock.driver_id;
        }
    }
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties2(VkPhysicalDevice physicalDevice,
                                                                VkFormat format,
                                                                VkFormatProperties2 *pProps) {
    (void)physicalDevice;
    (void)format;
    for (VkBaseOutStructure *s = (VkBaseOutStructure *)pProps->pNext; s; s = s->pNext) {
        if (s->sType == VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT) {
            VkDrmFormatModifierPropertiesListEXT *list = (VkDrmFormatModifierPropertiesListEXT *)s;
            if (!list->pDrmFormatModifierProperties) {
                list->drmFormatModifierCount = 1u;
            } else if (list->drmFormatModifierCount >= 1u) {
                list->drmFormatModifierCount = 1u;
                list->pDrmFormatModifierProperties[0] = (VkDrmFormatModifierPropertiesEXT){
                    .drmFormatModifier = DRM_FORMAT_MOD_LINEAR,
                    .drmFormatModifierPlaneCount = 2u,
                    .drmFormatModifierTilingFeatures =
                        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                        (g_mock.disjoint_supported ? VK_FORMAT_FEATURE_DISJOINT_BIT : 0u),
                };
            }
        }
    }
}

static void expect_nv12_views(const void *next) {
    for (const VkBaseInStructure *s = next; s; s = s->pNext) {
        if (s->sType != VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO)
            continue;
        const VkImageFormatListCreateInfo *views = (const VkImageFormatListCreateInfo *)s;
        OT_EXPECT(views->viewFormatCount == 2 && views->pViewFormats &&
                  views->pViewFormats[0] == VK_FORMAT_R8_UNORM &&
                  views->pViewFormats[1] == VK_FORMAT_R8G8_UNORM);
        return;
    }
    OT_EXPECT(false);
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceImageFormatProperties2(
    VkPhysicalDevice physicalDevice, const VkPhysicalDeviceImageFormatInfo2 *pInfo,
    VkImageFormatProperties2 *pProps) {
    (void)physicalDevice;
    expect_nv12_views(pInfo->pNext);
    if (!g_mock.importable)
        return VK_ERROR_FORMAT_NOT_SUPPORTED;
    pProps->imageFormatProperties.maxExtent = (VkExtent3D){4096u, 4096u, 1u};
    for (VkBaseOutStructure *s = (VkBaseOutStructure *)pProps->pNext; s; s = s->pNext) {
        if (s->sType == VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES) {
            VkExternalImageFormatProperties *ep = (VkExternalImageFormatProperties *)s;
            ep->externalMemoryProperties.externalMemoryFeatures =
                VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;
        }
    }
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL
mock_get_memory_fd_properties(VkDevice device, VkExternalMemoryHandleTypeFlagBits handleType,
                              int fd, VkMemoryFdPropertiesKHR *pMemoryFdProperties) {
    (void)device;
    (void)handleType;
    (void)fd;
    ++g_mock.fd_props_calls;
    if (g_mock.fail_fd_props_on_call != 0 &&
        g_mock.fd_props_calls == g_mock.fail_fd_props_on_call) {
        return VK_ERROR_INVALID_EXTERNAL_HANDLE;
    }
    pMemoryFdProperties->memoryTypeBits = 0x1u;
    return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL
mock_import_semaphore_fd(VkDevice device, const VkImportSemaphoreFdInfoKHR *pImportInfo) {
    (void)device;
    g_mock.imported_sem = pImportInfo->semaphore;
    /* Per VK_KHR_external_semaphore_fd, SYNC_FD import consumes fd on success. */
    if (pImportInfo->fd >= 0)
        close(pImportInfo->fd);
    return VK_SUCCESS;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char *pName) {
    (void)device;
    if (strcmp(pName, "vkGetMemoryFdPropertiesKHR") == 0)
        return (PFN_vkVoidFunction)mock_get_memory_fd_properties;
    if (strcmp(pName, "vkImportSemaphoreFdKHR") == 0)
        return (PFN_vkVoidFunction)mock_import_semaphore_fd;
    return nullptr;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(VkDevice device, const VkImageCreateInfo *pCreateInfo,
                                             const VkAllocationCallbacks *pAllocator,
                                             VkImage *pImage) {
    (void)device;
    expect_nv12_views(pCreateInfo->pNext);
    (void)pAllocator;
    ++g_mock.create_image_calls;
    ++g_mock.live_images;
    *pImage = (VkImage)(uintptr_t)next_handle();
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyImage(VkDevice device, VkImage image,
                                          const VkAllocationCallbacks *pAllocator) {
    (void)device;
    (void)pAllocator;
    if (!image)
        return;
    ++g_mock.destroy_image_calls;
    OT_EXPECT(g_mock.live_images > 0);
    if (g_mock.live_images > 0)
        --g_mock.live_images;
}

VKAPI_ATTR void VKAPI_CALL vkGetImageMemoryRequirements2(VkDevice device,
                                                         const VkImageMemoryRequirementsInfo2 *pInf,
                                                         VkMemoryRequirements2 *pReq) {
    (void)device;
    (void)pInf;
    pReq->memoryRequirements = (VkMemoryRequirements){
        .size = 4096u,
        .alignment = 4096u,
        .memoryTypeBits = 0x1u,
    };
}

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice device,
                                                const VkMemoryAllocateInfo *pAllocateInfo,
                                                const VkAllocationCallbacks *pAllocator,
                                                VkDeviceMemory *pMemory) {
    (void)device;
    (void)pAllocator;
    ++g_mock.alloc_mem_calls;
    if (g_mock.fail_alloc_on_call != 0 && g_mock.alloc_mem_calls == g_mock.fail_alloc_on_call)
        return g_mock.fail_alloc_result;
    /* Per VK_KHR_external_memory_fd, successful import takes ownership of fd. */
    for (const VkBaseInStructure *s = (const VkBaseInStructure *)pAllocateInfo->pNext; s;
         s = s->pNext) {
        if (s->sType == VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR) {
            const VkImportMemoryFdInfoKHR *imp = (const VkImportMemoryFdInfoKHR *)s;
            if (imp->fd >= 0)
                close(imp->fd);
        }
    }
    ++g_mock.live_mems;
    *pMemory = (VkDeviceMemory)(uintptr_t)next_handle();
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkFreeMemory(VkDevice device, VkDeviceMemory memory,
                                        const VkAllocationCallbacks *pAllocator) {
    (void)device;
    (void)pAllocator;
    if (!memory)
        return;
    ++g_mock.free_mem_calls;
    OT_EXPECT(g_mock.live_mems > 0);
    if (g_mock.live_mems > 0)
        --g_mock.live_mems;
}

VKAPI_ATTR VkResult VKAPI_CALL vkBindImageMemory2(VkDevice device, uint32_t bindInfoCount,
                                                  const VkBindImageMemoryInfo *pBindInfos) {
    (void)device;
    ++g_mock.bind_calls;
    g_mock.last_bind_count = bindInfoCount;
    for (uint32_t i = 0; i < bindInfoCount && i < OPTICS_GFX_DMABUF_MAX_PLANES; ++i) {
        g_mock.last_bind_aspects[i] = 0u;
        for (const VkBaseInStructure *s = (const VkBaseInStructure *)pBindInfos[i].pNext; s;
             s = s->pNext) {
            if (s->sType == VK_STRUCTURE_TYPE_BIND_IMAGE_PLANE_MEMORY_INFO) {
                const VkBindImagePlaneMemoryInfo *p = (const VkBindImagePlaneMemoryInfo *)s;
                g_mock.last_bind_aspects[i] = p->planeAspect;
            }
        }
    }
    return g_mock.fail_bind ? VK_ERROR_OUT_OF_DEVICE_MEMORY : VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(VkDevice device,
                                                 const VkImageViewCreateInfo *pCreateInfo,
                                                 const VkAllocationCallbacks *pAllocator,
                                                 VkImageView *pView) {
    (void)device;
    (void)pCreateInfo;
    (void)pAllocator;
    ++g_mock.create_view_calls;
    if (g_mock.fail_view_on_call != 0 && g_mock.create_view_calls == g_mock.fail_view_on_call)
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    ++g_mock.live_views;
    *pView = (VkImageView)(uintptr_t)next_handle();
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyImageView(VkDevice device, VkImageView imageView,
                                              const VkAllocationCallbacks *pAllocator) {
    (void)device;
    (void)pAllocator;
    if (!imageView)
        return;
    ++g_mock.destroy_view_calls;
    OT_EXPECT(g_mock.live_views > 0);
    if (g_mock.live_views > 0)
        --g_mock.live_views;
}

VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer commandBuffer,
                                                 const VkDependencyInfo *pDependencyInfo) {
    (void)commandBuffer;
    (void)pDependencyInfo;
}

VKAPI_ATTR VkResult VKAPI_CALL vkEndCommandBuffer(VkCommandBuffer commandBuffer) {
    (void)commandBuffer;
    return g_mock.fail_end_cmd ? VK_ERROR_OUT_OF_DEVICE_MEMORY : VK_SUCCESS;
}

/* ------------------------------------------------------------------ */
/*  Helpers & test cases                                              */
/* ------------------------------------------------------------------ */

static optics_gfx_device make_fake_device(void) {
    return (optics_gfx_device){
        .physical_device = (VkPhysicalDevice)(uintptr_t)0x1111u,
        .device = (VkDevice)(uintptr_t)0x2222u,
        .graphics_queue = (VkQueue)(uintptr_t)0x3333u,
        .graphics_family = 0u,
        .enabled_features =
            OPTICS_GFX_DEVICE_FEATURE_DMABUF | OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE,
    };
}

static optics_gfx_dmabuf_image_desc make_nv12_desc(int y_fd, int uv_fd, int sync_fd) {
    optics_gfx_dmabuf_image_desc desc = OPTICS_GFX_DMABUF_IMAGE_DESC_INIT;
    desc.width = 64u;
    desc.height = 64u;
    desc.format = OPTICS_GFX_FORMAT_NV12;
    desc.modifier = DRM_FORMAT_MOD_LINEAR;
    desc.plane_count = 2u;
    desc.planes[0] = (optics_gfx_dmabuf_plane){.fd = y_fd, .offset = 0u, .stride = 64u};
    desc.planes[1] = (optics_gfx_dmabuf_plane){.fd = uv_fd, .offset = 4096u, .stride = 64u};
    if (sync_fd >= 0) {
        desc.has_acquire_sync_fd = true;
        desc.acquire_sync_fd = sync_fd;
    }
    return desc;
}

static void release_mock_import(optics_gfx_device *d, optics_gfx_image *im) {
    if (!im)
        return;
    optics_gfx_vk_cmd_object_destroyed(d, g_mock.parked_pool);
    optics_gfx_vk_semaphore_object_destroyed(d, g_mock.parked_sem);
    g_mock.external_bytes_noted -= im->imported_size;
    optics_gfx_bindless_release(d, im->bindless);
    optics_gfx_bindless_release(d, im->bindless_chroma);
    optics_gfx_image_release_color(d, im->color);
    vkDestroyImageView(d->device, im->view, nullptr);
    vkDestroyImageView(d->device, im->view_chroma, nullptr);
    vkDestroyImage(d->device, im->image, nullptr);
    for (uint32_t i = 0; i < OPTICS_GFX_VK_MAX_MEMORY_PLANES; ++i)
        vkFreeMemory(d->device, im->imported_memory[i], nullptr);
    optics_gfx_device_release(d);
    optics_gfx_internal_free(d, im);
}

static void expect_all_resources_freed(void) {
    OT_EXPECT(g_mock.live_images == 0);
    OT_EXPECT(g_mock.live_mems == 0);
    OT_EXPECT(g_mock.live_views == 0);
    OT_EXPECT(g_mock.live_bindless == 0);
    OT_EXPECT(g_mock.live_colors == 0);
    OT_EXPECT(g_mock.live_sems == 0);
    OT_EXPECT(g_mock.live_cmd_pools == 0);
    OT_EXPECT(g_mock.device_retains == g_mock.device_releases);
    OT_EXPECT(g_mock.internal_allocs == g_mock.internal_frees);
    OT_EXPECT(g_mock.external_bytes_noted == 0);
}

static void test_feature_opt_in(void) {
    optics_gfx_device d = make_fake_device();
    mock_reset(VK_DRIVER_ID_MESA_LLVMPIPE);
    int fd = make_memfd();
    int sync_fd = make_memfd();
    optics_gfx_dmabuf_image_desc desc = make_nv12_desc(fd, fd, sync_fd);
    optics_gfx_image *img = nullptr;

    d.enabled_features = 0;
    OT_EXPECT(!optics_gfx_dmabuf_supported(&d) && !optics_gfx_dmabuf_sync_supported(&d));
    OT_EXPECT(optics_gfx_image_import_dmabuf(&d, &desc, &img) == OPTICS_GFX_ERROR_UNSUPPORTED);
    OT_EXPECT(!img && fd_is_open(fd) && fd_is_open(sync_fd));

    d.enabled_features = OPTICS_GFX_DEVICE_FEATURE_DMABUF;
    OT_EXPECT(optics_gfx_dmabuf_supported(&d) && !optics_gfx_dmabuf_sync_supported(&d));
    OT_EXPECT(optics_gfx_image_import_dmabuf(&d, &desc, &img) == OPTICS_GFX_ERROR_UNSUPPORTED);
    OT_EXPECT(!img && fd_is_open(fd) && fd_is_open(sync_fd));
    OT_EXPECT(!g_mock.create_image_calls && !g_mock.sem_create_calls && !g_mock.submit_calls);
    close(sync_fd);

    desc = make_nv12_desc(fd, fd, -1);
    OT_EXPECT(optics_gfx_image_import_dmabuf(&d, &desc, &img) == OPTICS_GFX_OK);
    OT_EXPECT(img && !fd_is_open(fd) && !g_mock.sem_create_calls);
    release_mock_import(&d, img);
    expect_all_resources_freed();
}

static void test_lavapipe_same_and_dup_fd_allowed(void) {
    optics_gfx_device d = make_fake_device();
    const int fds_before = count_open_fds();

    /* 1. Same FD repeated across both planes on Lavapipe: single allocation. */
    mock_reset(VK_DRIVER_ID_MESA_LLVMPIPE);
    int fd = make_memfd();
    int sync_fd = make_memfd();
    optics_gfx_dmabuf_image_desc desc = make_nv12_desc(fd, fd, sync_fd);
    optics_gfx_image *img = nullptr;
    OT_EXPECT(optics_gfx_image_import_dmabuf(&d, &desc, &img) == OPTICS_GFX_OK);
    OT_EXPECT(img != nullptr);
    OT_EXPECT(!fd_is_open(fd) && !fd_is_open(sync_fd));
    OT_EXPECT(g_mock.last_bind_count == 1u);
    OT_EXPECT(g_mock.submit_calls == 1u && g_mock.park_calls == 1u);
    OT_EXPECT(g_mock.parked_sem != VK_NULL_HANDLE && g_mock.sem_destroy_calls == 0u);
    release_mock_import(&d, img);
    expect_all_resources_freed();
    OT_EXPECT(count_open_fds() == fds_before);

    /* 2. Distinct FD numbers via dup() naming the same allocation on Lavapipe. */
    mock_reset(VK_DRIVER_ID_MESA_LLVMPIPE);
    int fd0 = make_memfd();
    int fd1 = dup(fd0);
    OT_REQUIRE(fd1 >= 0 && fd1 != fd0);
    sync_fd = make_memfd();
    desc = make_nv12_desc(fd0, fd1, sync_fd);
    img = nullptr;
    OT_EXPECT(optics_gfx_image_import_dmabuf(&d, &desc, &img) == OPTICS_GFX_OK);
    OT_EXPECT(img != nullptr);
    OT_EXPECT(!fd_is_open(fd0) && !fd_is_open(fd1) && !fd_is_open(sync_fd));
    OT_EXPECT(g_mock.last_bind_count == 1u);
    OT_EXPECT(g_mock.submit_calls == 1u && g_mock.park_calls == 1u);
    release_mock_import(&d, img);
    expect_all_resources_freed();
    OT_EXPECT(count_open_fds() == fds_before);
}

static void test_lavapipe_disjoint_rejected_before_vulkan(void) {
    optics_gfx_device d = make_fake_device();
    const int fds_before = count_open_fds();

    mock_reset(VK_DRIVER_ID_MESA_LLVMPIPE);
    int y_fd = make_memfd();
    int uv_fd = make_memfd();
    int sync_fd = make_memfd();
    optics_gfx_dmabuf_image_desc desc = make_nv12_desc(y_fd, uv_fd, sync_fd);
    optics_gfx_image *img = (optics_gfx_image *)0x1;

    OT_EXPECT(optics_gfx_image_import_dmabuf(&d, &desc, &img) == OPTICS_GFX_ERROR_UNSUPPORTED);
    OT_EXPECT(img == nullptr);
    OT_EXPECT(g_mock.create_image_calls == 0u);
    OT_EXPECT(g_mock.alloc_mem_calls == 0u);
    OT_EXPECT(g_mock.bind_calls == 0u);
    OT_EXPECT(g_mock.submit_calls == 0u);
    OT_EXPECT(g_mock.park_calls == 0u);
    OT_EXPECT(fd_is_open(y_fd) && fd_is_open(uv_fd) && fd_is_open(sync_fd));
    expect_all_resources_freed();

    close(y_fd);
    close(uv_fd);
    close(sync_fd);
    OT_EXPECT(count_open_fds() == fds_before);
}

static void test_non_lavapipe_disjoint_succeeds(void) {
    optics_gfx_device d = make_fake_device();
    const int fds_before = count_open_fds();

    mock_reset(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA);
    int y_fd = make_memfd();
    int uv_fd = make_memfd();
    int sync_fd = make_memfd();
    optics_gfx_dmabuf_image_desc desc = make_nv12_desc(y_fd, uv_fd, sync_fd);
    optics_gfx_image *img = nullptr;

    OT_EXPECT(optics_gfx_image_import_dmabuf(&d, &desc, &img) == OPTICS_GFX_OK);
    OT_EXPECT(img != nullptr);
    OT_EXPECT(!fd_is_open(y_fd) && !fd_is_open(uv_fd) && !fd_is_open(sync_fd));
    OT_EXPECT(g_mock.last_bind_count == 2u);
    OT_EXPECT(g_mock.last_bind_aspects[0] == VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT);
    OT_EXPECT(g_mock.last_bind_aspects[1] == VK_IMAGE_ASPECT_MEMORY_PLANE_1_BIT_EXT);
    OT_EXPECT(g_mock.submit_calls == 1u && g_mock.park_calls == 1u);
    OT_EXPECT(g_mock.parked_sem != VK_NULL_HANDLE && g_mock.sem_destroy_calls == 0u);
    OT_EXPECT(g_mock.external_bytes_noted == 8192u);

    release_mock_import(&d, img);
    expect_all_resources_freed();
    OT_EXPECT(count_open_fds() == fds_before);
}

static void test_second_plane_failures(void) {
    optics_gfx_device d = make_fake_device();
    const int fds_before = count_open_fds();

    /* Plane 0 imported, plane 1 vkAllocateMemory -> VK_ERROR_INVALID_EXTERNAL_HANDLE */
    {
        mock_reset(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA);
        g_mock.fail_alloc_on_call = 2u;
        g_mock.fail_alloc_result = VK_ERROR_INVALID_EXTERNAL_HANDLE;
        int y_fd = make_memfd();
        int uv_fd = make_memfd();
        int sync_fd = make_memfd();
        optics_gfx_dmabuf_image_desc desc = make_nv12_desc(y_fd, uv_fd, sync_fd);
        optics_gfx_image *img = (optics_gfx_image *)0x1;

        OT_EXPECT(optics_gfx_image_import_dmabuf(&d, &desc, &img) == OPTICS_GFX_ERROR_UNSUPPORTED);
        OT_EXPECT(img == nullptr);
        OT_EXPECT(g_mock.alloc_mem_calls == 2u && g_mock.free_mem_calls == 1u);
        OT_EXPECT(g_mock.destroy_image_calls == 1u && g_mock.sem_destroy_calls == 1u);
        OT_EXPECT(g_mock.submit_calls == 0u && g_mock.park_calls == 0u);
        OT_EXPECT(fd_is_open(y_fd) && fd_is_open(uv_fd) && fd_is_open(sync_fd));
        expect_all_resources_freed();
        close(y_fd);
        close(uv_fd);
        close(sync_fd);
        OT_EXPECT(count_open_fds() == fds_before);
    }

    /* Plane 0 imported, plane 1 vkAllocateMemory -> VK_ERROR_OUT_OF_DEVICE_MEMORY */
    {
        mock_reset(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA);
        g_mock.fail_alloc_on_call = 2u;
        g_mock.fail_alloc_result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
        int y_fd = make_memfd();
        int uv_fd = make_memfd();
        int sync_fd = make_memfd();
        optics_gfx_dmabuf_image_desc desc = make_nv12_desc(y_fd, uv_fd, sync_fd);
        optics_gfx_image *img = (optics_gfx_image *)0x1;

        OT_EXPECT(optics_gfx_image_import_dmabuf(&d, &desc, &img) ==
                  OPTICS_GFX_ERROR_BACKEND_FAILURE);
        OT_EXPECT(img == nullptr);
        OT_EXPECT(g_mock.alloc_mem_calls == 2u && g_mock.free_mem_calls == 1u);
        OT_EXPECT(g_mock.destroy_image_calls == 1u && g_mock.sem_destroy_calls == 1u);
        OT_EXPECT(g_mock.submit_calls == 0u && g_mock.park_calls == 0u);
        OT_EXPECT(fd_is_open(y_fd) && fd_is_open(uv_fd) && fd_is_open(sync_fd));
        expect_all_resources_freed();
        close(y_fd);
        close(uv_fd);
        close(sync_fd);
        OT_EXPECT(count_open_fds() == fds_before);
    }

    /* Plane 0 imported, plane 1 vkGetMemoryFdPropertiesKHR fails */
    {
        mock_reset(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA);
        g_mock.fail_fd_props_on_call = 2u;
        int y_fd = make_memfd();
        int uv_fd = make_memfd();
        int sync_fd = make_memfd();
        optics_gfx_dmabuf_image_desc desc = make_nv12_desc(y_fd, uv_fd, sync_fd);
        optics_gfx_image *img = (optics_gfx_image *)0x1;

        OT_EXPECT(optics_gfx_image_import_dmabuf(&d, &desc, &img) ==
                  OPTICS_GFX_ERROR_BACKEND_FAILURE);
        OT_EXPECT(img == nullptr);
        OT_EXPECT(g_mock.alloc_mem_calls == 1u && g_mock.free_mem_calls == 1u);
        OT_EXPECT(g_mock.destroy_image_calls == 1u && g_mock.sem_destroy_calls == 1u);
        OT_EXPECT(g_mock.submit_calls == 0u && g_mock.park_calls == 0u);
        OT_EXPECT(fd_is_open(y_fd) && fd_is_open(uv_fd) && fd_is_open(sync_fd));
        expect_all_resources_freed();
        close(y_fd);
        close(uv_fd);
        close(sync_fd);
        OT_EXPECT(count_open_fds() == fds_before);
    }
}

static void test_post_alloc_pre_submit_failures(void) {
    optics_gfx_device d = make_fake_device();
    const int fds_before = count_open_fds();

    /* vkBindImageMemory2 failure */
    {
        mock_reset(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA);
        g_mock.fail_bind = true;
        int y_fd = make_memfd();
        int uv_fd = make_memfd();
        int sync_fd = make_memfd();
        optics_gfx_dmabuf_image_desc desc = make_nv12_desc(y_fd, uv_fd, sync_fd);
        optics_gfx_image *img = (optics_gfx_image *)0x1;

        OT_EXPECT(optics_gfx_image_import_dmabuf(&d, &desc, &img) ==
                  OPTICS_GFX_ERROR_BACKEND_FAILURE);
        OT_EXPECT(img == nullptr);
        OT_EXPECT(g_mock.free_mem_calls == 2u && g_mock.destroy_image_calls == 1u);
        OT_EXPECT(g_mock.submit_calls == 0u && g_mock.park_calls == 0u);
        OT_EXPECT(fd_is_open(y_fd) && fd_is_open(uv_fd) && fd_is_open(sync_fd));
        expect_all_resources_freed();
        close(y_fd);
        close(uv_fd);
        close(sync_fd);
        OT_EXPECT(count_open_fds() == fds_before);
    }

    /* Chroma view creation failure (after plane 0 view + bindless succeeded) */
    {
        mock_reset(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA);
        g_mock.fail_view_on_call = 2u;
        int y_fd = make_memfd();
        int uv_fd = make_memfd();
        int sync_fd = make_memfd();
        optics_gfx_dmabuf_image_desc desc = make_nv12_desc(y_fd, uv_fd, sync_fd);
        optics_gfx_image *img = (optics_gfx_image *)0x1;

        OT_EXPECT(optics_gfx_image_import_dmabuf(&d, &desc, &img) ==
                  OPTICS_GFX_ERROR_BACKEND_FAILURE);
        OT_EXPECT(img == nullptr);
        OT_EXPECT(g_mock.bindless_rel_calls == 1u && g_mock.destroy_view_calls == 1u);
        OT_EXPECT(g_mock.free_mem_calls == 2u && g_mock.submit_calls == 0u);
        OT_EXPECT(fd_is_open(y_fd) && fd_is_open(uv_fd) && fd_is_open(sync_fd));
        expect_all_resources_freed();
        close(y_fd);
        close(uv_fd);
        close(sync_fd);
        OT_EXPECT(count_open_fds() == fds_before);
    }

    /* Chroma bindless registration failure */
    {
        mock_reset(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA);
        g_mock.fail_bindless_on_call = 2u;
        int y_fd = make_memfd();
        int uv_fd = make_memfd();
        int sync_fd = make_memfd();
        optics_gfx_dmabuf_image_desc desc = make_nv12_desc(y_fd, uv_fd, sync_fd);
        optics_gfx_image *img = (optics_gfx_image *)0x1;

        OT_EXPECT(optics_gfx_image_import_dmabuf(&d, &desc, &img) ==
                  OPTICS_GFX_ERROR_BACKEND_FAILURE);
        OT_EXPECT(img == nullptr);
        OT_EXPECT(g_mock.bindless_rel_calls == 1u && g_mock.destroy_view_calls == 2u);
        OT_EXPECT(g_mock.free_mem_calls == 2u && g_mock.submit_calls == 0u);
        OT_EXPECT(fd_is_open(y_fd) && fd_is_open(uv_fd) && fd_is_open(sync_fd));
        expect_all_resources_freed();
        close(y_fd);
        close(uv_fd);
        close(sync_fd);
        OT_EXPECT(count_open_fds() == fds_before);
    }

    /* Colour-space init failure (must unwind before any acquire submit) */
    {
        mock_reset(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA);
        g_mock.fail_init_color_result = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        int y_fd = make_memfd();
        int uv_fd = make_memfd();
        int sync_fd = make_memfd();
        optics_gfx_dmabuf_image_desc desc = make_nv12_desc(y_fd, uv_fd, sync_fd);
        optics_gfx_image *img = (optics_gfx_image *)0x1;

        OT_EXPECT(optics_gfx_image_import_dmabuf(&d, &desc, &img) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(img == nullptr);
        OT_EXPECT(g_mock.bindless_rel_calls == 2u && g_mock.destroy_view_calls == 2u);
        OT_EXPECT(g_mock.free_mem_calls == 2u && g_mock.submit_calls == 0u &&
                  g_mock.park_calls == 0u);
        OT_EXPECT(fd_is_open(y_fd) && fd_is_open(uv_fd) && fd_is_open(sync_fd));
        expect_all_resources_freed();
        close(y_fd);
        close(uv_fd);
        close(sync_fd);
        OT_EXPECT(count_open_fds() == fds_before);
    }
}

static void test_acquire_submit_failures(void) {
    optics_gfx_device d = make_fake_device();
    const int fds_before = count_open_fds();

    const struct {
        VkResult vk_err;
        optics_gfx_result want;
    } cases[] = {
        {VK_ERROR_DEVICE_LOST, OPTICS_GFX_ERROR_DEVICE_LOST},
        {VK_TIMEOUT, OPTICS_GFX_ERROR_TIMEOUT},
        {VK_ERROR_OUT_OF_DEVICE_MEMORY, OPTICS_GFX_ERROR_BACKEND_FAILURE},
    };

    /* Transient command allocation failure inside dmabuf_transition_image_layout */
    {
        mock_reset(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA);
        g_mock.fail_transient_cmd = true;
        int y_fd = make_memfd();
        int uv_fd = make_memfd();
        int sync_fd = make_memfd();
        optics_gfx_dmabuf_image_desc desc = make_nv12_desc(y_fd, uv_fd, sync_fd);
        optics_gfx_image *img = (optics_gfx_image *)0x1;

        OT_EXPECT(optics_gfx_image_import_dmabuf(&d, &desc, &img) ==
                  OPTICS_GFX_ERROR_BACKEND_FAILURE);
        OT_EXPECT(img == nullptr);
        OT_EXPECT(g_mock.submit_calls == 0u && g_mock.park_calls == 0u);
        OT_EXPECT(g_mock.cmd_pool_destroy_calls == 0u && g_mock.sem_destroy_calls == 1u);
        OT_EXPECT(fd_is_open(y_fd) && fd_is_open(uv_fd) && fd_is_open(sync_fd));
        expect_all_resources_freed();
        close(y_fd);
        close(uv_fd);
        close(sync_fd);
        OT_EXPECT(count_open_fds() == fds_before);
    }

    /* vkEndCommandBuffer failure inside dmabuf_transition_image_layout */
    {
        mock_reset(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA);
        g_mock.fail_end_cmd = true;
        int y_fd = make_memfd();
        int uv_fd = make_memfd();
        int sync_fd = make_memfd();
        optics_gfx_dmabuf_image_desc desc = make_nv12_desc(y_fd, uv_fd, sync_fd);
        optics_gfx_image *img = (optics_gfx_image *)0x1;

        OT_EXPECT(optics_gfx_image_import_dmabuf(&d, &desc, &img) ==
                  OPTICS_GFX_ERROR_BACKEND_FAILURE);
        OT_EXPECT(img == nullptr);
        OT_EXPECT(g_mock.submit_calls == 0u && g_mock.park_calls == 0u);
        OT_EXPECT(g_mock.cmd_pool_destroy_calls == 1u && g_mock.sem_destroy_calls == 1u);
        OT_EXPECT(fd_is_open(y_fd) && fd_is_open(uv_fd) && fd_is_open(sync_fd));
        expect_all_resources_freed();
        close(y_fd);
        close(uv_fd);
        close(sync_fd);
        OT_EXPECT(count_open_fds() == fds_before);
    }

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        mock_reset(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA);
        g_mock.fail_submit_result = cases[i].vk_err;
        int y_fd = make_memfd();
        int uv_fd = make_memfd();
        int sync_fd = make_memfd();
        optics_gfx_dmabuf_image_desc desc = make_nv12_desc(y_fd, uv_fd, sync_fd);
        optics_gfx_image *img = (optics_gfx_image *)0x1;

        OT_EXPECT(optics_gfx_image_import_dmabuf(&d, &desc, &img) == cases[i].want);
        OT_EXPECT(img == nullptr);
        OT_EXPECT(g_mock.submit_calls == 1u && g_mock.park_calls == 0u);
        OT_EXPECT(g_mock.cmd_pool_destroy_calls == 1u);
        OT_EXPECT(g_mock.sem_destroy_calls == 1u);
        OT_EXPECT(g_mock.color_rel_calls == 1u);
        OT_EXPECT(g_mock.bindless_rel_calls == 2u);
        OT_EXPECT(g_mock.destroy_view_calls == 2u);
        OT_EXPECT(g_mock.destroy_image_calls == 1u);
        OT_EXPECT(g_mock.free_mem_calls == 2u);
        OT_EXPECT(fd_is_open(y_fd) && fd_is_open(uv_fd) && fd_is_open(sync_fd));
        expect_all_resources_freed();
        close(y_fd);
        close(uv_fd);
        close(sync_fd);
        OT_EXPECT(count_open_fds() == fds_before);
    }
}

static void test_host_oom_preserves_fds(void) {
    optics_gfx_device d = make_fake_device();
    const int fds_before = count_open_fds();

    mock_reset(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA);
    g_mock.fail_internal_alloc_on_call = 1u;
    int y_fd = make_memfd();
    int uv_fd = make_memfd();
    int sync_fd = make_memfd();
    optics_gfx_dmabuf_image_desc desc = make_nv12_desc(y_fd, uv_fd, sync_fd);
    optics_gfx_image *img = (optics_gfx_image *)0x1;

    OT_EXPECT(optics_gfx_image_import_dmabuf(&d, &desc, &img) == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
    OT_EXPECT(img == nullptr);
    OT_EXPECT(g_mock.submit_calls == 0u && g_mock.sem_destroy_calls == 1u);
    OT_EXPECT(fd_is_open(y_fd) && fd_is_open(uv_fd) && fd_is_open(sync_fd));
    expect_all_resources_freed();
    close(y_fd);
    close(uv_fd);
    close(sync_fd);
    OT_EXPECT(count_open_fds() == fds_before);
}

int main(void) {
    test_feature_opt_in();
    test_lavapipe_same_and_dup_fd_allowed();
    test_lavapipe_disjoint_rejected_before_vulkan();
    test_non_lavapipe_disjoint_succeeds();
    test_second_plane_failures();
    test_post_alloc_pre_submit_failures();
    test_acquire_submit_failures();
    test_host_oom_preserves_fds();
    return OT_REPORT();
}
