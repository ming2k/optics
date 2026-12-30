/*
 * Refcounted render-target image + view.
 *
 * The depth/colour attachment a caller owns and feeds to a pass via
 * optics_gfx_pass_desc (peer-defined attachments, ADR-0001). gfx owns the
 * VkImage, the backing GPU-allocator memory (optics_gfx_vk_alloc_image), and
 * VkImageView; the refcount lifecycle mirrors optics_gfx_buffer. This is
 * the replacement for the raw Vulkan image/memory/view plumbing every
 * depth-using example used to carry.
 */
#include "format.h"
#include "frame.h"
#include "image_internal.h"
#include <optics/gfx/vulkan.h>

#include <stdatomic.h>
#include <stdlib.h>

optics_gfx_result optics_gfx_target_create(optics_gfx_device *d, const optics_gfx_target_desc *desc,
                                           optics_gfx_target **out) {
    return optics_gfx_vk_target_create(d, desc, false, out);
}

optics_gfx_result optics_gfx_vk_target_create(optics_gfx_device *d,
                                              const optics_gfx_target_desc *desc, bool sampled,
                                              optics_gfx_target **out) {
    if (!d || !desc || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (desc->type != OPTICS_GFX_TYPE_TARGET_DESC) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "desc->type != OPTICS_GFX_TYPE_TARGET_DESC");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->width == 0 || desc->height == 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "target width/height is 0");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    bool is_depth = desc->usage & OPTICS_GFX_TARGET_DEPTH;
    bool is_color = desc->usage & OPTICS_GFX_TARGET_COLOR;
    if (!is_depth && !is_color) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "target usage must set OPTICS_GFX_TARGET_DEPTH or OPTICS_GFX_TARGET_COLOR");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->format == OPTICS_GFX_FORMAT_UNDEFINED) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "target format is OPTICS_GFX_FORMAT_UNDEFINED");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    *out = nullptr;
    const VkFormat vfmt = optics_gfx_format_to_vk(desc->format);
    const VkFormatFeatureFlags required =
        (is_depth ? VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT : 0u) |
        (is_color ? VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT : 0u) |
        (sampled ? VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT : 0u);
    const VkFormatProperties props = optics_gfx_vk_format_properties(d->physical_device, vfmt);
    if ((props.optimalTilingFeatures & required) != required) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "unsupported target attachment format");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }

    optics_gfx_target *t = optics_gfx_internal_alloc(d, sizeof(*t));
    if (!t)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    atomic_init(&t->ref_count, 1u);
    t->device = optics_gfx_device_retain(d);
    t->image = VK_NULL_HANDLE;
    t->view = VK_NULL_HANDLE;
    t->format = vfmt;
    t->usage = desc->usage;
    t->width = desc->width;
    t->height = desc->height;

    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = vfmt,
        .extent = {desc->width, desc->height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = (is_depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                           : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) |
                 (sampled ? VK_IMAGE_USAGE_SAMPLED_BIT : 0u),
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    optics_gfx_result r = optics_gfx_vk_alloc_image(d, &ici, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                                    &t->image, &t->alloc);
    if (r != OPTICS_GFX_OK)
        goto fail;

    VkImageAspectFlags aspect;
    if (is_depth) {
        /* Combined depth/stencil formats carry both aspects; pure depth
         * formats carry only DEPTH. */
        aspect = optics_gfx_vk_combined_depth_stencil(vfmt)
                     ? (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)
                     : (VkImageAspectFlags)VK_IMAGE_ASPECT_DEPTH_BIT;
    } else {
        aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    }

    VkImageViewCreateInfo ivci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = t->image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = vfmt,
        .subresourceRange =
            {
                .aspectMask = aspect,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
    };
    const VkResult vr = optics_gfx_vk_create_image_view(d->device, &ivci, &t->view);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "target vkCreateImageView failed", vr);
        r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
        goto fail;
    }

    *out = t;
    OPTICS_GFX_OBSERVE_ACQUIRE(d, OPTICS_GFX_SCOPE_DEVICE, OPTICS_GFX_LIFETIME_CONTEXT, "vk_target",
                               "gfx/core", 0, OPTICS_GFX_SITE_VK_TARGET);
    return OPTICS_GFX_OK;

fail:
    if (t->view)
        vkDestroyImageView(d->device, t->view, nullptr);
    if (t->image)
        vkDestroyImage(d->device, t->image, nullptr);
    if (t->alloc.memory)
        optics_gfx_vk_deallocate(d, &t->alloc);
    optics_gfx_internal_free(d, t);
    optics_gfx_device_release(d);
    return r;
}

void optics_gfx_target_release(optics_gfx_target *t) {
    if (!t)
        return;
    if (atomic_fetch_sub_explicit(&t->ref_count, 1u, memory_order_acq_rel) != 1u)
        return;

    if (t->is_cpu) {
        if (t->owns_cpu_buffer && t->cpu_buffer)
            free(t->cpu_buffer);
        free(t);
        return;
    }

    optics_gfx_device *d = t->device;
    /* Same in-flight hazard as optics_gfx_image_release: the target may still
     * be an attachment of batches executing on the graphics queue. Park
     * the pieces on the device retire queue — a target owns no bindless
     * slots and no imported memory. */
    optics_gfx_vk_image_parts parts = OPTICS_GFX_VK_IMAGE_PARTS_INIT;
    parts.image = t->image;
    parts.view = t->view;
    parts.alloc = t->alloc;
    optics_gfx_device_retire_image(d, &parts);
    OPTICS_GFX_OBSERVE_RELEASE(d, OPTICS_GFX_SCOPE_DEVICE, "vk_target", "gfx/core", 0);
    optics_gfx_internal_free(d, t);
    optics_gfx_device_release(d);
}

static void *retain_attachment(void *object) {
    return optics_gfx_target_retain(object);
}

static void release_attachment(void *object) {
    optics_gfx_target_release(object);
}

void optics_gfx_frame_prepare_target(optics_gfx_frame *f, const optics_gfx_target *t) {
    if (!f || f->state != OPTICS_GFX_FRAME_STATE_RECORDING || f->target_error != OPTICS_GFX_OK)
        return;
    if (!t || !t->image || t->device != optics_gfx_frame_device(f)) {
        f->target_error = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        OPTICS_GFX_FAIL(f->target_error, "attachment must belong to the recording device");
        return;
    }
    if (optics_gfx_frame_has_active_pass(f)) {
        f->target_error = OPTICS_GFX_ERROR_INVALID_STATE;
        OPTICS_GFX_FAIL(f->target_error, "prepare attachment outside the pass");
        return;
    }

    /* The next submission on this device may belong to another surface.
     * Pin the attachment to the actual slot that records the barrier. */
    if (!optics_gfx_frame_track_resource(f, (void *)t, retain_attachment, release_attachment)) {
        f->target_error = OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        OPTICS_GFX_FAIL(f->target_error, "failed to retain the frame attachment");
        return;
    }
    VkCommandBuffer cmd = optics_gfx_frame_vk_command_buffer(f);

    bool depth = (t->usage & OPTICS_GFX_TARGET_DEPTH) != 0;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    VkImageLayout layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    VkPipelineStageFlags2 stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkAccessFlags2 access = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    if (depth) {
        aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
        if (optics_gfx_vk_combined_depth_stencil(t->format))
            aspect |= VK_IMAGE_ASPECT_STENCIL_BIT;
        layout = optics_gfx_vk_depth_layout(t->format);
        stage = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        access = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                 VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    }

    /* Reusing an attachment can overlap a previous frame on the graphics
     * queue. UNDEFINED discards the old pixels, but the layout transition
     * must still wait for earlier attachment accesses to complete. */
    VkImageMemoryBarrier2 barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = stage,
        .srcAccessMask = access,
        .dstStageMask = stage,
        .dstAccessMask = access,
        .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = layout,
        .image = t->image,
        .subresourceRange = {.aspectMask = aspect, .levelCount = 1, .layerCount = 1},
    };
    VkDependencyInfo dep = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &barrier,
    };
    vkCmdPipelineBarrier2(cmd, &dep);
}

VkImage optics_gfx_target_vk_image(const optics_gfx_target *t) {
    return t ? t->image : VK_NULL_HANDLE;
}
VkImageView optics_gfx_target_vk_view(const optics_gfx_target *t) {
    return t ? t->view : VK_NULL_HANDLE;
}
