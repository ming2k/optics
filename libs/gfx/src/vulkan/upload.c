/* Buffer and image transfers, including queue-family handoffs and recording
 * into an open upload batch. Submission and retirement live in oneshot.c. */
#include "frame.h"

#include <string.h>

/* Pick the queue family + queue for one-shot uploads. When a
 * dedicated transfer queue exists, prefer it; the destination
 * resource needs a queue-family ownership transfer barrier to the
 * graphics family before the next graphics-side use. */
static bool optics_gfx_vk_prefer_transfer_queue(const optics_gfx_device *d) {
    return d->transfer_dedicated && d->transfer_family != d->graphics_family;
}

static void optics_gfx_vk_upload_batch_attach_staging(optics_gfx_device *d,
                                                      optics_gfx_staging_buf *sb) {
    sb->next = d->upload_batch_stagings;
    d->upload_batch_stagings = sb;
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
                         VK_ACCESS_2_UNIFORM_READ_BIT | VK_ACCESS_2_SHADER_READ_BIT |
                         VK_ACCESS_2_SHADER_WRITE_BIT,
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

    optics_gfx_vk_upload_pending_sweep(d);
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
        vr = optics_gfx_vk_ensure_batch_cmd(d);
        if (vr != VK_SUCCESS) {
            optics_gfx_platform_mutex_unlock(&d->upload_lock);
            goto fail;
        }
        optics_gfx_vk_flush_batch_images(d);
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
            .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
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
                                         VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, nullptr, nullptr);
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
    optics_gfx_vk_recycle_transient_cmd(d, gfx_pool, d->graphics_family, gfx_cmd);
    optics_gfx_vk_recycle_transient_cmd(
        d, xfer_pool, use_xfer ? d->transfer_family : d->graphics_family, xfer_cmd);
    optics_gfx_vk_staging_release(d, staging);
    return optics_gfx_vk_submit_result(vr);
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
        .srcStageMask =
            from_shader ? OPTICS_GFX_IMAGE_SHADER_STAGES : VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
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
    post.dstStageMask = OPTICS_GFX_IMAGE_SHADER_STAGES;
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
        optics_gfx_vk_upload_pending_sweep(d);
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
        vr = optics_gfx_vk_ensure_batch_cmd(d);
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
            optics_gfx_vk_flush_batch_images(d);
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
     * graphics queue. The pre-copy barrier orders the transition after
     * earlier fragment and compute reads on that queue. A dedicated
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
            .dstStageMask = OPTICS_GFX_IMAGE_SHADER_STAGES,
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
                                         VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, nullptr, nullptr);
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
    optics_gfx_vk_recycle_transient_cmd(d, gfx_pool, d->graphics_family, gfx_cmd);
    optics_gfx_vk_recycle_transient_cmd(
        d, xfer_pool, use_xfer ? d->transfer_family : d->graphics_family, xfer_cmd);
    optics_gfx_vk_staging_release(d, staging);
    return optics_gfx_vk_submit_result(vr);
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
        .dstStageMask = OPTICS_GFX_IMAGE_SHADER_STAGES,
        .dstAccessMask = new_layout == VK_IMAGE_LAYOUT_GENERAL
                             ? VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT
                             : VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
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

    optics_gfx_vk_upload_pending_sweep(d);
    /* Batch mode: record the barrier and return; flush submits it. */
    optics_gfx_platform_mutex_lock(&d->upload_lock);
    if (atomic_load_explicit(&d->upload_batch_open, memory_order_relaxed)) {
        vr = optics_gfx_vk_ensure_batch_cmd(d);
        if (vr == VK_SUCCESS) {
            optics_gfx_vk_flush_batch_images(d);
            record_layout_transition(d->upload_batch_cmd, img, old_layout, new_layout);
        }
        optics_gfx_platform_mutex_unlock(&d->upload_lock);
        return optics_gfx_vk_submit_result(vr);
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
    optics_gfx_vk_recycle_transient_cmd(d, pool, d->graphics_family, cmd);
    if (vr != VK_SUCCESS) {
        optics_gfx_result r = optics_gfx_vk_submit_result(vr);
        OPTICS_GFX_FAIL_VK(r, "image layout transition failed", vr);
        return r;
    }
    return OPTICS_GFX_OK;
}
