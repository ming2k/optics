/* Export an offscreen slot and hold it until the consumer releases its lease. */
#include "../frame.h"

#include <fcntl.h>
#include <optics/gfx/dmabuf.h>
#include <unistd.h>

struct optics_gfx_surface_dmabuf_lease {
    optics_gfx_surface *surface; /* retained */
    uint32_t slot;
};

bool optics_gfx_surface_exportable(const optics_gfx_surface *s) {
    return s && s->offscreen && s->offscreen_exportable;
}

uint64_t optics_gfx_surface_dmabuf_modifier(const optics_gfx_surface *s) {
    return s ? s->offscreen_modifier : 0;
}

uint32_t optics_gfx_surface_dmabuf_stride(const optics_gfx_surface *s) {
    return s ? s->offscreen_stride : 0;
}

static optics_gfx_result export_surface_memory_fd(optics_gfx_surface *s, uint32_t slot,
                                                  int *out_fd) {
    /* The allocation is stable until the ring is destroyed. Only the sync
     * payload changes per submission. Give each caller its own close-on-exec
     * descriptor without re-entering the Vulkan memory export path. */
    if (s->image_memory_fd[slot] >= 0) {
        *out_fd = fcntl(s->image_memory_fd[slot], F_DUPFD_CLOEXEC, 0);
        if (*out_fd < 0) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BACKEND_FAILURE, "dma-buf duplication failed");
            return OPTICS_GFX_ERROR_BACKEND_FAILURE;
        }
        return OPTICS_GFX_OK;
    }
    optics_gfx_device *d = s->device;
    PFN_vkGetMemoryFdKHR pGetMemoryFd =
        (PFN_vkGetMemoryFdKHR)vkGetDeviceProcAddr(d->device, "vkGetMemoryFdKHR");
    if (!pGetMemoryFd) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "vkGetMemoryFdKHR entry point missing");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    VkMemoryGetFdInfoKHR fd_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,
        .memory = s->image_allocs[slot].memory,
        .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
    };
    VkResult vr = pGetMemoryFd(d->device, &fd_info, out_fd);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkGetMemoryFdKHR failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    /* Caching is optional under descriptor pressure. The original export
     * remains valid and caller-owned even when duplication fails. */
    s->image_memory_fd[slot] = fcntl(*out_fd, F_DUPFD_CLOEXEC, 0);
    return OPTICS_GFX_OK;
}

static optics_gfx_result export_surface_sync_fd(optics_gfx_surface *s, uint32_t slot, int *out_fd) {
    optics_gfx_device *d = s->device;
    *out_fd = -1;
    if (!d->has_external_semaphore_fd || s->render_finished[slot] == VK_NULL_HANDLE) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "explicit dma-buf sync is unavailable");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    if (s->image_sync_exported[slot]) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "frame sync fd was already exported");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    PFN_vkGetSemaphoreFdKHR pGetSemaphoreFd =
        (PFN_vkGetSemaphoreFdKHR)vkGetDeviceProcAddr(d->device, "vkGetSemaphoreFdKHR");
    if (!pGetSemaphoreFd) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "vkGetSemaphoreFdKHR entry point missing");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    VkSemaphoreGetFdInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
        .semaphore = s->render_finished[slot],
        .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    VkResult vr = pGetSemaphoreFd(d->device, &info, out_fd);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkGetSemaphoreFdKHR failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    s->image_sync_exported[slot] = true;
    return OPTICS_GFX_OK;
}

static optics_gfx_result export_lease_acquire(optics_gfx_surface *s, uint32_t slot,
                                              optics_gfx_surface_dmabuf_lease **out_lease) {
    *out_lease = nullptr;
    optics_gfx_surface_dmabuf_lease *lease = optics_gfx_internal_alloc(s->device, sizeof(*lease));
    if (!lease) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY, "dma-buf image lease allocation failed");
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    lease->surface = optics_gfx_surface_retain(s);
    lease->slot = slot;
    s->image_export_leases[slot] = 1;
    *out_lease = lease;
    return OPTICS_GFX_OK;
}

/* Export the most recently submitted frame's image memory as a dma-buf fd.
 * The caller owns the returned fd and must close() it. Waits for the frame's
 * GPU work to complete first (same fence as optics_gfx_surface_read_pixels), so the
 * written pixels are visible. No GPU->CPU pixel copy occurs — this is a zero-
 * copy handle export. Returns OPTICS_GFX_ERROR_UNSUPPORTED if the surface was not
 * created exportable. */
void optics_gfx_surface_dmabuf_lease_release(optics_gfx_surface_dmabuf_lease *lease) {
    if (!lease)
        return;
    optics_gfx_surface *s = lease->surface;
    optics_gfx_device *d = s->device;
    if (s->image_export_leases && lease->slot < s->image_count &&
        s->image_export_leases[lease->slot] > 0) {
        s->image_export_leases[lease->slot]--;
    }
    optics_gfx_internal_free(d, lease);
    optics_gfx_surface_release(s);
}

optics_gfx_result optics_gfx_surface_export_dmabuf(optics_gfx_surface *s, int *out_fd,
                                                   optics_gfx_surface_dmabuf_lease **out_lease) {
    if (!s || !out_fd || !out_lease)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_fd = -1;
    *out_lease = nullptr;
    if (!s->offscreen || !s->offscreen_exportable) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "optics_gfx_surface_export_dmabuf needs an exportable offscreen surface");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    if (s->last_submitted_slot == UINT32_MAX) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "no frame has been submitted to export");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }

    optics_gfx_device *d = s->device;
    uint32_t slot = s->last_submitted_slot;
    if (s->image_export_leases[slot] > 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BUSY, "frame image already has an export lease");
        return OPTICS_GFX_ERROR_BUSY;
    }
    optics_gfx_per_frame *pf = &s->frames[slot];

    /* Wait for the frame's GPU work to finish before handing the memory to a
     * foreign consumer. Same fence wait as optics_gfx_surface_read_pixels. */
    VkResult vr =
        vkWaitForFences(d->device, 1, &pf->in_flight, VK_TRUE, OPTICS_GFX_DEFAULT_FRAME_TIMEOUT_NS);
    if (vr == VK_TIMEOUT)
        return OPTICS_GFX_ERROR_TIMEOUT;
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "export_dmabuf fence wait failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }

    if (!s->image_foreign_owned[slot]) {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        vr = optics_gfx_vk_new_transient_cmd(d, d->graphics_family, &pool, &cmd);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                               "export_dmabuf command buffer failed", vr);
            return OPTICS_GFX_ERROR_BACKEND_FAILURE;
        }
        VkImageMemoryBarrier2 release = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_NONE,
            .dstAccessMask = 0,
            .oldLayout = s->image_layouts[slot],
            .newLayout = VK_IMAGE_LAYOUT_GENERAL,
            .srcQueueFamilyIndex = d->graphics_family,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT,
            .image = s->images[slot],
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
            .pImageMemoryBarriers = &release,
        };
        vkCmdPipelineBarrier2(cmd, &di);
        vr = vkEndCommandBuffer(cmd);
        if (vr == VK_SUCCESS)
            vr = optics_gfx_vk_submit_one_shot_and_wait(d, cmd);
        optics_gfx_vk_cmd_object_destroyed(d, pool);
        if (vr != VK_SUCCESS) {
            optics_gfx_result r = vr == VK_TIMEOUT             ? OPTICS_GFX_ERROR_TIMEOUT
                                  : vr == VK_ERROR_DEVICE_LOST ? OPTICS_GFX_ERROR_DEVICE_LOST
                                                               : OPTICS_GFX_ERROR_BACKEND_FAILURE;
            OPTICS_GFX_FAIL_VK(r, "export_dmabuf ownership release failed", vr);
            return r;
        }
        s->image_layouts[slot] = VK_IMAGE_LAYOUT_GENERAL;
        s->image_foreign_owned[slot] = true;
    }

    optics_gfx_result result = export_surface_memory_fd(s, slot, out_fd);
    if (result != OPTICS_GFX_OK)
        return result;

    /* A SYNC_FD export transfers the temporary semaphore payload. Legacy
     * callers already waited the fence, so consume and close that payload to
     * leave the binary semaphore reusable on this frame slot. */
    if (d->has_external_semaphore_fd && s->render_finished[slot] != VK_NULL_HANDLE &&
        !s->image_sync_exported[slot]) {
        int sync_fd = -1;
        result = export_surface_sync_fd(s, slot, &sync_fd);
        if (result != OPTICS_GFX_OK) {
            close(*out_fd);
            *out_fd = -1;
            return result;
        }
        close(sync_fd);
    }
    optics_gfx_result lease_result = export_lease_acquire(s, slot, out_lease);
    if (lease_result != OPTICS_GFX_OK) {
        close(*out_fd);
        *out_fd = -1;
        return lease_result;
    }
    return OPTICS_GFX_OK;
}

optics_gfx_result
optics_gfx_surface_export_dmabuf_explicit(optics_gfx_surface *s, int *out_fd, int *out_sync_fd,
                                          optics_gfx_surface_dmabuf_lease **out_lease) {
    if (!s || !out_fd || !out_sync_fd || !out_lease)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_fd = -1;
    *out_sync_fd = -1;
    *out_lease = nullptr;
    if (!s->offscreen || !s->offscreen_exportable) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "explicit dma-buf export needs an exportable offscreen surface");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    if (s->last_submitted_slot == UINT32_MAX) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "no frame has been submitted to export");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    uint32_t slot = s->last_submitted_slot;
    if (s->image_export_leases[slot] > 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BUSY, "frame image already has an export lease");
        return OPTICS_GFX_ERROR_BUSY;
    }
    if (!s->image_foreign_owned[slot]) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE,
                        "submitted image was not released to FOREIGN");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }

    optics_gfx_result result = export_surface_sync_fd(s, slot, out_sync_fd);
    if (result != OPTICS_GFX_OK)
        return result;
    result = export_surface_memory_fd(s, slot, out_fd);
    if (result != OPTICS_GFX_OK) {
        close(*out_sync_fd);
        *out_sync_fd = -1;
        return result;
    }
    optics_gfx_result lease_result = export_lease_acquire(s, slot, out_lease);
    if (lease_result != OPTICS_GFX_OK) {
        close(*out_fd);
        close(*out_sync_fd);
        *out_fd = -1;
        *out_sync_fd = -1;
        return lease_result;
    }
    return OPTICS_GFX_OK;
}
optics_gfx_result optics_gfx_surface_export_dmabuf_pooled(optics_gfx_surface *s, int *out_fd) {
    if (!s || !out_fd)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_surface_dmabuf_lease *lease = nullptr;
    optics_gfx_result result = optics_gfx_surface_export_dmabuf(s, out_fd, &lease);
    if (result == OPTICS_GFX_OK)
        optics_gfx_surface_dmabuf_lease_release(lease);
    return result;
}

optics_gfx_result optics_gfx_surface_export_dmabuf_pooled_explicit(optics_gfx_surface *s,
                                                                   int *out_fd, int *out_sync_fd) {
    if (!s || !out_fd || !out_sync_fd)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_surface_dmabuf_lease *lease = nullptr;
    optics_gfx_result result =
        optics_gfx_surface_export_dmabuf_explicit(s, out_fd, out_sync_fd, &lease);
    if (result == OPTICS_GFX_OK)
        optics_gfx_surface_dmabuf_lease_release(lease);
    return result;
}
