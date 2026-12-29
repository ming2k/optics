/* D32 depth-only dynamic rendering followed by texel fetches in the color
 * pass. Each projection clears the image, including when no draw casts. */
#include "indexed_depth.h"

static VkResult projection_descriptor(optics_gfx_device *d, optics_gfx_vk_projection *p) {
    const VkDescriptorSetLayoutBinding binding = {
        .binding = 0,
        .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
    };
    const VkDescriptorSetLayoutCreateInfo layout_desc = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1,
        .pBindings = &binding,
    };
    VkDescriptorSetLayout layout;
    VkResult vr = vkCreateDescriptorSetLayout(d->device, &layout_desc, nullptr, &layout);
    if (vr != VK_SUCCESS)
        return vr;
    p->layout = layout;
    OPTICS_GFX_OBSERVE_ACQUIRE(d, OPTICS_GFX_SCOPE_DEVICE, OPTICS_GFX_LIFETIME_CONTEXT, "vk_layout",
                               "gfx/core", 0, OPTICS_GFX_SITE_VK_PIPELINE);
    const VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1};
    const VkDescriptorPoolCreateInfo pool_desc = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1,
        .poolSizeCount = 1,
        .pPoolSizes = &size,
    };
    VkDescriptorPool pool;
    vr = vkCreateDescriptorPool(d->device, &pool_desc, nullptr, &pool);
    if (vr != VK_SUCCESS)
        return vr;
    p->pool = pool;
    const VkDescriptorSetAllocateInfo allocation = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = pool,
        .descriptorSetCount = 1,
        .pSetLayouts = &layout,
    };
    vr = vkAllocateDescriptorSets(d->device, &allocation, &p->set);
    if (vr != VK_SUCCESS)
        return vr;
    const VkDescriptorImageInfo view = {
        .imageView = optics_gfx_target_vk_view(p->target),
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    const VkWriteDescriptorSet write = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = p->set,
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        .pImageInfo = &view,
    };
    vkUpdateDescriptorSets(d->device, 1, &write, 0, nullptr);
    return VK_SUCCESS;
}

optics_gfx_result optics_gfx_vk_projection_init(optics_gfx_device *d, uint32_t size,
                                                optics_gfx_vk_projection *p) {
    const optics_gfx_target_desc target = {
        .type = OPTICS_GFX_TYPE_TARGET_DESC,
        .usage = OPTICS_GFX_TARGET_DEPTH,
        .format = OPTICS_GFX_FORMAT_D32_SFLOAT,
        .width = size,
        .height = size,
    };
    optics_gfx_result r = optics_gfx_vk_target_create(d, &target, true, &p->target);
    if (r != OPTICS_GFX_OK)
        return r;
    VkResult vr = projection_descriptor(d, p);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                           "indexed depth descriptor creation failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    return OPTICS_GFX_OK;
}

void optics_gfx_vk_projection_destroy(optics_gfx_device *d, optics_gfx_vk_projection *p) {
    if (p->pool)
        vkDestroyDescriptorPool(d->device, p->pool, nullptr);
    if (p->layout) {
        vkDestroyDescriptorSetLayout(d->device, p->layout, nullptr);
        OPTICS_GFX_OBSERVE_RELEASE(d, OPTICS_GFX_SCOPE_DEVICE, "vk_layout", "gfx/core", 0);
    }
    optics_gfx_target_release(p->target);
}

static void projection_barrier(VkCommandBuffer cmd, const optics_gfx_vk_projection *p,
                               bool sample) {
    const VkPipelineStageFlags2 tests =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    const VkPipelineStageFlags2 shader = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    const VkAccessFlags2 write = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    const VkAccessFlags2 read = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    /* A new projection may overlap both depth writes and fragment reads
     * from a previous frame. Discard contents so cancellation needs no
     * layout rollback and the first recording takes the same path. */
    const VkImageMemoryBarrier2 barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = sample ? tests : tests | shader,
        .srcAccessMask = sample ? write : write | read,
        .dstStageMask = sample ? shader : tests,
        .dstAccessMask = sample ? read : write | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
        .oldLayout = sample ? VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
        .newLayout = sample ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                            : VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
        .image = optics_gfx_target_vk_image(p->target),
        .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT,
                             .levelCount = 1,
                             .layerCount = 1},
    };
    const VkDependencyInfo dependency = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &barrier,
    };
    vkCmdPipelineBarrier2(cmd, &dependency);
}

void optics_gfx_vk_projection_begin(VkCommandBuffer cmd, const optics_gfx_vk_projection *p,
                                    uint32_t size) {
    projection_barrier(cmd, p, false);
    const VkRenderingAttachmentInfo depth = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = optics_gfx_target_vk_view(p->target),
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = {.depthStencil = {1.0f, 0}},
    };
    const VkRenderingInfo rendering = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = {.extent = {size, size}},
        .layerCount = 1,
        .pDepthAttachment = &depth,
    };
    vkCmdBeginRendering(cmd, &rendering);
}

void optics_gfx_vk_projection_end(VkCommandBuffer cmd, const optics_gfx_vk_projection *p) {
    vkCmdEndRendering(cmd);
    projection_barrier(cmd, p, true);
}
