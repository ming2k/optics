/* Copy an effect lease into an independently owned image. */
#include "../vulkan/image_internal.h"
#include <optics/gfx/effect.h>

static optics_gfx_result promote_copy_submit(optics_gfx_device *d, VkImage src_image,
                                             VkImage dst_image, uint32_t width, uint32_t height) {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkResult vr = optics_gfx_vk_new_transient_cmd(d, d->graphics_family, &pool, &cmd);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                           "promote command buffer allocation failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }

    VkImageSubresourceRange subres = {
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        .levelCount = 1,
        .layerCount = 1,
    };

    VkImageMemoryBarrier2 pre[2] = {
        /* src: GENERAL → TRANSFER_SRC */
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .image = src_image,
            .subresourceRange = subres,
        },
        /* dst: SHADER_READ_ONLY (optics_gfx_image_create's terminal layout) → TRANSFER_DST */
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
            .srcAccessMask = 0,
            .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .image = dst_image,
            .subresourceRange = subres,
        },
    };
    VkDependencyInfo pre_di = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 2,
        .pImageMemoryBarriers = pre,
    };
    vkCmdPipelineBarrier2(cmd, &pre_di);

    VkImageCopy region = {
        .srcSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
        .dstSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
        .extent = {width, height, 1},
    };
    vkCmdCopyImage(cmd, src_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst_image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    VkImageMemoryBarrier2 post[2] = {
        /* src: TRANSFER_SRC → GENERAL (restore for future effect re-use) */
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
            .dstAccessMask = 0,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_GENERAL,
            .image = src_image,
            .subresourceRange = subres,
        },
        /* dst: TRANSFER_DST → SHADER_READ_ONLY (caller will sample it) */
        {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .dstStageMask =
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            .dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .image = dst_image,
            .subresourceRange = subres,
        },
    };
    VkDependencyInfo post_di = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 2,
        .pImageMemoryBarriers = post,
    };
    vkCmdPipelineBarrier2(cmd, &post_di);

    vr = vkEndCommandBuffer(cmd);
    if (vr == VK_SUCCESS)
        vr = optics_gfx_vk_submit_one_shot_and_wait(d, cmd);
    optics_gfx_vk_cmd_object_destroyed(d, pool);

    if (vr != VK_SUCCESS) {
        optics_gfx_result r = vr == VK_TIMEOUT             ? OPTICS_GFX_ERROR_TIMEOUT
                              : vr == VK_ERROR_DEVICE_LOST ? OPTICS_GFX_ERROR_DEVICE_LOST
                                                           : OPTICS_GFX_ERROR_BACKEND_FAILURE;
        OPTICS_GFX_FAIL_VK(r, "promote copy submit failed", vr);
        return r;
    }
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_effect_promote(optics_gfx_image *transient, optics_gfx_image **out) {
    if (!transient || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (transient->bindless_storage == OPTICS_GFX_BINDLESS_INVALID) {
        OPTICS_GFX_FAIL(
            OPTICS_GFX_ERROR_INVALID_ARGUMENT,
            "optics_gfx_effect_promote source is not an effect output (no storage handle)");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    *out = nullptr;

    optics_gfx_device *d = transient->device;
    optics_gfx_image_desc ddesc = OPTICS_GFX_IMAGE_DESC_INIT;
    ddesc.width = transient->width;
    ddesc.height = transient->height;
    ddesc.format = transient->format;
    optics_gfx_image *dst = nullptr;
    optics_gfx_result r = optics_gfx_image_create(d, &ddesc, &dst);
    if (r != OPTICS_GFX_OK)
        return r;

    r = promote_copy_submit(d, transient->image, dst->image, transient->width, transient->height);
    if (r != OPTICS_GFX_OK) {
        optics_gfx_image_release(dst);
        return r;
    }
    *out = dst;
    return OPTICS_GFX_OK;
}
