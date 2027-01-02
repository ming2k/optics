/*
 * Refcounted GPU buffer with explicit location choice.
 *
 * GPU_LOCAL: backed by DEVICE_LOCAL memory; not host-mappable. If
 * initial_data is set, the data is uploaded via a one-shot staging
 * buffer + transient command buffer (reuses optics_gfx_vk_upload_to_buffer).
 *
 * HOST_VISIBLE: backed by HOST_VISIBLE|HOST_COHERENT memory and
 * persistently mapped. The mapped pointer is returned by
 * optics_gfx_buffer_mapped(); writes are immediately visible to the GPU
 * on a coherent buffer.
 */
#include "device.h"
#include <optics/gfx/vulkan.h>

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

struct optics_gfx_buffer {
    atomic_uint ref_count;
    optics_gfx_device *device; /* retained */
    VkBuffer buffer;
    optics_gfx_vk_alloc alloc;
    size_t size;
    uint32_t usage;
    void *mapped;            /* NULL for GPU_LOCAL */
    uint64_t device_address; /* 0 if not requested */
    bool non_coherent;       /* true for HOST_VISIBLE | HOST_CACHED without HOST_COHERENT */
};

static VkBufferUsageFlags to_vk_usage(uint32_t mask, bool with_dst, bool with_address) {
    VkBufferUsageFlags u = 0;
    if (mask & OPTICS_GFX_BUFFER_USAGE_VERTEX)
        u |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if (mask & OPTICS_GFX_BUFFER_USAGE_INDEX)
        u |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    if (mask & OPTICS_GFX_BUFFER_USAGE_UNIFORM)
        u |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    if (mask & OPTICS_GFX_BUFFER_USAGE_STORAGE)
        u |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (mask & OPTICS_GFX_BUFFER_USAGE_TRANSFER_SRC)
        u |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (mask & OPTICS_GFX_BUFFER_USAGE_TRANSFER_DST)
        u |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (with_dst)
        u |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (with_address)
        u |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    return u;
}

static VkMappedMemoryRange aligned_non_coherent_range(const optics_gfx_device *d,
                                                      const optics_gfx_vk_alloc *alloc,
                                                      size_t bytes) {
    VkDeviceSize atom = d->props.limits.nonCoherentAtomSize;
    if (atom == 0)
        atom = 1;
    VkDeviceSize aligned_off = (alloc->offset / atom) * atom;
    VkDeviceSize end = alloc->offset + (VkDeviceSize)bytes;
    VkDeviceSize aligned_end = ((end + atom - 1) / atom) * atom;
    VkDeviceSize mem_limit = alloc->block ? alloc->block->size : alloc->size;
    VkDeviceSize range_size =
        (mem_limit > 0 && aligned_end >= mem_limit) ? VK_WHOLE_SIZE : (aligned_end - aligned_off);
    return (VkMappedMemoryRange){
        .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
        .memory = alloc->memory,
        .offset = aligned_off,
        .size = range_size,
    };
}

optics_gfx_result optics_gfx_buffer_create(optics_gfx_device *d, const optics_gfx_buffer_desc *desc,
                                           optics_gfx_buffer **out) {
    if (!d || !desc || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (desc->type != OPTICS_GFX_TYPE_BUFFER_DESC) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "desc->type != OPTICS_GFX_TYPE_BUFFER_DESC");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->size == 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "buffer size is 0");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    *out = nullptr;

    optics_gfx_buffer *b = optics_gfx_internal_alloc(d, sizeof(*b));
    if (!b)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    atomic_init(&b->ref_count, 1u);
    b->device = optics_gfx_device_retain(d);
    b->size = desc->size;
    b->usage = desc->usage;

    bool need_staging =
        desc->location == OPTICS_GFX_BUFFER_GPU_LOCAL && desc->initial_data != nullptr;
    VkBufferUsageFlags vk_usage = to_vk_usage(desc->usage, need_staging, desc->device_address);
    VkMemoryPropertyFlags vk_props =
        desc->location == OPTICS_GFX_BUFFER_GPU_LOCAL
            ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
            : (desc->location == OPTICS_GFX_BUFFER_HOST_CACHED
                   ? (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                      VK_MEMORY_PROPERTY_HOST_CACHED_BIT)
                   : (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT));

    b->non_coherent = false;
    optics_gfx_result r = optics_gfx_vk_alloc_buffer(d, desc->size, vk_usage, vk_props,
                                                     desc->device_address, &b->buffer, &b->alloc);
    if (r != OPTICS_GFX_OK && desc->location == OPTICS_GFX_BUFFER_HOST_CACHED) {
        vk_props = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
        r = optics_gfx_vk_alloc_buffer(d, desc->size, vk_usage, vk_props, desc->device_address,
                                       &b->buffer, &b->alloc);
        if (r == OPTICS_GFX_OK) {
            b->non_coherent = true;
        } else {
            vk_props = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            r = optics_gfx_vk_alloc_buffer(d, desc->size, vk_usage, vk_props, desc->device_address,
                                           &b->buffer, &b->alloc);
        }
    }
    if (r != OPTICS_GFX_OK)
        goto fail;

    optics_gfx_vk_set_name_from_ledger(d, VK_OBJECT_TYPE_BUFFER, (uint64_t)b->buffer,
                                       OPTICS_GFX_SCOPE_DEVICE, "vk_buffer", "gfx/core");

    if (desc->location != OPTICS_GFX_BUFFER_GPU_LOCAL) {
        b->mapped = b->alloc.mapped;
        if (!b->mapped) {
            OPTICS_GFX_FAIL(
                OPTICS_GFX_ERROR_BACKEND_FAILURE,
                "HOST_VISIBLE buffer came back un-mapped (allocator invariant violated)");
            r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
            goto fail;
        }
        if (desc->initial_data) {
            memcpy(b->mapped, desc->initial_data, desc->size);
            if ((b->non_coherent || !b->alloc.host_coherent) && b->alloc.memory != VK_NULL_HANDLE) {
                VkMappedMemoryRange range = aligned_non_coherent_range(d, &b->alloc, desc->size);
                vkFlushMappedMemoryRanges(d->device, 1, &range);
            }
        }
    } else if (desc->initial_data) {
        r = optics_gfx_vk_upload_to_buffer(d, b->buffer, 0, desc->initial_data, desc->size);
        if (r != OPTICS_GFX_OK)
            goto fail;
    }

    if (desc->device_address) {
        VkBufferDeviceAddressInfo bdai = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
            .buffer = b->buffer,
        };
        b->device_address = vkGetBufferDeviceAddress(d->device, &bdai);
    }

    *out = b;
    OPTICS_GFX_OBSERVE_ACQUIRE(d, OPTICS_GFX_SCOPE_DEVICE, OPTICS_GFX_LIFETIME_CONTEXT, "vk_buffer",
                               "gfx/core", 0, OPTICS_GFX_SITE_VK_BUFFER);
    return OPTICS_GFX_OK;

fail:
    if (b->buffer)
        vkDestroyBuffer(d->device, b->buffer, nullptr);
    if (b->alloc.memory)
        optics_gfx_vk_deallocate(d, &b->alloc);
    optics_gfx_device_release(d);
    optics_gfx_internal_free(d, b);
    return r;
}

optics_gfx_buffer *optics_gfx_buffer_retain(optics_gfx_buffer *b) {
    if (b)
        atomic_fetch_add_explicit(&b->ref_count, 1u, memory_order_relaxed);
    return b;
}

void optics_gfx_buffer_release(optics_gfx_buffer *b) {
    if (!b)
        return;
    if (atomic_fetch_sub_explicit(&b->ref_count, 1u, memory_order_acq_rel) != 1u)
        return;
    optics_gfx_device *d = b->device;
    /* The buffer may still be bound to batches in flight on the graphics
     * queue (vertex/index/uniform binds recorded before this release).
     * Destroying the VkBuffer or freeing its memory inline can fault the
     * engine mid-batch — the same i915 hazard that motivated the image
     * retire queue. Park the pieces on the device retire queue; they are
     * destroyed once the queue provably passed every batch that could
     * reference them. */
    optics_gfx_device_retire_buffer(d, b->buffer, &b->alloc);
    OPTICS_GFX_OBSERVE_RELEASE(d, OPTICS_GFX_SCOPE_DEVICE, "vk_buffer", "gfx/core", 0);
    optics_gfx_internal_free(d, b);
    optics_gfx_device_release(d);
}

void *optics_gfx_buffer_mapped(const optics_gfx_buffer *b) {
    return b ? b->mapped : nullptr;
}
size_t optics_gfx_buffer_size(const optics_gfx_buffer *b) {
    return b ? b->size : 0;
}

optics_gfx_result optics_gfx_buffer_copy_sync(optics_gfx_buffer *dst, const optics_gfx_buffer *src,
                                              size_t bytes) {
    if (!dst || !src || dst->device != src->device)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (bytes == 0)
        return OPTICS_GFX_OK;
    if (bytes > dst->size || bytes > src->size)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;

    optics_gfx_device *d = dst->device;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkResult vr = optics_gfx_vk_new_transient_cmd(d, d->graphics_family, &pool, &cmd);
    if (vr != VK_SUCCESS)
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;

    VkMemoryBarrier2 pre = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
        .srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
        .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT,
    };
    VkDependencyInfo pre_dep = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1,
        .pMemoryBarriers = &pre,
    };
    vkCmdPipelineBarrier2(cmd, &pre_dep);

    VkBufferCopy region = {.srcOffset = 0, .dstOffset = 0, .size = bytes};
    vkCmdCopyBuffer(cmd, src->buffer, dst->buffer, 1, &region);

    VkMemoryBarrier2 post = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
        .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
        .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT,
    };
    VkDependencyInfo post_dep = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1,
        .pMemoryBarriers = &post,
    };
    vkCmdPipelineBarrier2(cmd, &post_dep);

    vr = vkEndCommandBuffer(cmd);
    if (vr == VK_SUCCESS)
        vr = optics_gfx_vk_submit_one_shot_and_wait(d, cmd);
    optics_gfx_vk_cmd_object_destroyed(d, pool);
    if (vr != VK_SUCCESS)
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    if ((dst->non_coherent || !dst->alloc.host_coherent) && dst->alloc.memory != VK_NULL_HANDLE) {
        VkMappedMemoryRange range = aligned_non_coherent_range(d, &dst->alloc, bytes);
        vkInvalidateMappedMemoryRanges(d->device, 1, &range);
    }
    return OPTICS_GFX_OK;
}

VkBuffer optics_gfx_buffer_vk_buffer(const optics_gfx_buffer *b) {
    return b ? b->buffer : VK_NULL_HANDLE;
}

uint64_t optics_gfx_buffer_device_address(const optics_gfx_buffer *b) {
    return b ? b->device_address : 0u;
}

optics_gfx_result
optics_gfx_bindless_register_storage_buffer(optics_gfx_device *d,
                                            const optics_gfx_bindless_storage_buffer_desc *desc,
                                            optics_gfx_bindless_handle *out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = OPTICS_GFX_BINDLESS_INVALID;
    if (!d || !desc || desc->type != OPTICS_GFX_TYPE_BINDLESS_STORAGE_BUFFER_DESC || desc->next) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "invalid storage buffer descriptor");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    const optics_gfx_buffer *b = desc->buffer;
    if (!b || b->device != d || !(b->usage & OPTICS_GFX_BUFFER_USAGE_STORAGE)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "expected a storage buffer owned by this device");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->offset >= b->size ||
        (desc->range != VK_WHOLE_SIZE && desc->range > b->size - desc->offset)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_RANGE, "storage window outside the buffer");
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    }
    VkDeviceSize range = desc->range == VK_WHOLE_SIZE ? b->size - desc->offset : desc->range;
    return optics_gfx_vk_bindless_register_raw_buffer(d, b->buffer, desc->offset, range, out);
}
