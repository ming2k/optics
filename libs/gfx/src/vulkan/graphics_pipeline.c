/*
 * Graphics pipeline. Wraps vkCreateGraphicsPipelines + the boilerplate
 * the user otherwise has to write by hand: shader modules, vertex
 * input layout, blend preset selection, depth/stencil preset
 * selection, dynamic viewport+scissor (set per-draw), dynamic-
 * rendering format info via pNext.
 *
 * The public factory uses the device bindless set at slot 0 plus the
 * caller's push range. Internal passes can supply their own bindings.
 */
#include "device.h"
#include "format.h"
#include "spirv.h"
#include <optics/gfx/vulkan.h>

#include <stdalign.h>
#include <stdatomic.h>
#include <string.h>

struct optics_gfx_graphics_pipeline {
    atomic_uint ref_count;
    optics_gfx_device *device;
    VkPipelineLayout layout;
    VkPipeline pipeline;
    uint32_t push_bytes;
};

static VkPrimitiveTopology to_vk_topology(optics_gfx_primitive_topology t) {
    switch (t) {
    case OPTICS_GFX_TOPOLOGY_TRIANGLE_LIST:
        return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    case OPTICS_GFX_TOPOLOGY_TRIANGLE_STRIP:
        return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    case OPTICS_GFX_TOPOLOGY_LINE_LIST:
        return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    case OPTICS_GFX_TOPOLOGY_LINE_STRIP:
        return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
    case OPTICS_GFX_TOPOLOGY_POINT_LIST:
        return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    }
    return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
}

static VkCullModeFlags to_vk_cull(optics_gfx_cull_mode c) {
    switch (c) {
    case OPTICS_GFX_CULL_NONE:
        return VK_CULL_MODE_NONE;
    case OPTICS_GFX_CULL_BACK:
        return VK_CULL_MODE_BACK_BIT;
    case OPTICS_GFX_CULL_FRONT:
        return VK_CULL_MODE_FRONT_BIT;
    }
    return VK_CULL_MODE_NONE;
}

static VkPipelineColorBlendAttachmentState blend_for(optics_gfx_blend_preset p) {
    VkPipelineColorBlendAttachmentState b = {
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    switch (p) {
    case OPTICS_GFX_BLEND_PRESET_NONE:
        b.blendEnable = VK_FALSE;
        break;
    case OPTICS_GFX_BLEND_PRESET_PREMUL:
        /* Porter-Duff source-over, src already premultiplied. */
        b.blendEnable = VK_TRUE;
        b.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        b.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        b.colorBlendOp = VK_BLEND_OP_ADD;
        b.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        b.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        b.alphaBlendOp = VK_BLEND_OP_ADD;
        break;
    case OPTICS_GFX_BLEND_PRESET_ADDITIVE:
        b.blendEnable = VK_TRUE;
        b.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        b.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        b.colorBlendOp = VK_BLEND_OP_ADD;
        b.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        b.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        b.alphaBlendOp = VK_BLEND_OP_ADD;
        break;
    }
    return b;
}

optics_gfx_result optics_gfx_graphics_pipeline_create(optics_gfx_device *d,
                                                      const optics_gfx_graphics_pipeline_desc *desc,
                                                      optics_gfx_graphics_pipeline **out) {
    const optics_gfx_vk_pipeline_bindings bindings = {
        .layouts = {d ? d->bindless.layout : VK_NULL_HANDLE},
        .layout_count = d && d->bindless.layout ? 1u : 0u,
    };
    return optics_gfx_vk_pipeline_with_bindings(d, desc, &bindings, out);
}

optics_gfx_result optics_gfx_vk_pipeline_with_bindings(
    optics_gfx_device *d, const optics_gfx_graphics_pipeline_desc *desc,
    const optics_gfx_vk_pipeline_bindings *bindings, optics_gfx_graphics_pipeline **out) {
    if (!d || !desc || !out || !bindings || bindings->layout_count > 2)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (desc->type != OPTICS_GFX_TYPE_GRAPHICS_PIPELINE_DESC || desc->next) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "desc->type != OPTICS_GFX_TYPE_GRAPHICS_PIPELINE_DESC or non-null next");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (!optics_gfx_validate_spirv(desc->vertex_spirv, desc->vertex_spirv_word_count, "vertex") ||
        !optics_gfx_validate_spirv(desc->fragment_spirv, desc->fragment_spirv_word_count,
                                   "fragment")) {
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (!bindings->depth_only && desc->color_format == OPTICS_GFX_FORMAT_UNDEFINED) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "color_format is required");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->depth > OPTICS_GFX_DEPTH_TEST_READONLY) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "invalid depth mode");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (!optics_gfx_push_range_valid(desc->push_constant_bytes,
                                     d->props.limits.maxPushConstantsSize)) {
        OPTICS_GFX_FAIL(
            OPTICS_GFX_ERROR_INVALID_ARGUMENT,
            "push_constant_bytes must fit the device and gfx limits in whole 32-bit words");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    const optics_gfx_vertex_binding *inputs[] = {desc->vertex_binding, bindings->instances};
    uint32_t available = 16;
    for (uint32_t i = 0; i < 2; ++i) {
        const optics_gfx_vertex_binding *vb = inputs[i];
        if (!vb)
            continue;
        if (vb->attribute_count > available || (vb->attribute_count > 0 && !vb->attributes) ||
            (vb->attribute_count > 0 && vb->stride == 0)) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                            "invalid vertex_binding (stride, attributes, or count > 16)");
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        }
        available -= vb->attribute_count;
    }
    *out = nullptr;

    /* A pipeline may use externally supplied views of either tiling. */
    const VkFormat color_fmt = optics_gfx_format_to_vk(desc->color_format);
    const VkFormat depth_fmt = optics_gfx_format_to_vk(desc->depth_format);
    const VkFormatProperties color = optics_gfx_vk_format_properties(d->physical_device, color_fmt);
    const VkFormatFeatureFlags required = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
                                          (desc->blend == OPTICS_GFX_BLEND_PRESET_NONE
                                               ? 0u
                                               : VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT);
    if (!bindings->depth_only &&
        ((color.optimalTilingFeatures | color.linearTilingFeatures) & required) != required) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "unsupported pipeline color format or blend");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    if (desc->depth_format != OPTICS_GFX_FORMAT_UNDEFINED) {
        const VkFormatProperties depth =
            optics_gfx_vk_format_properties(d->physical_device, depth_fmt);
        if (!((depth.optimalTilingFeatures | depth.linearTilingFeatures) &
              VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "unsupported pipeline depth format");
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        }
    }

    optics_gfx_graphics_pipeline *p = optics_gfx_internal_alloc(d, sizeof(*p));
    if (!p)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    atomic_init(&p->ref_count, 1u);
    p->device = optics_gfx_device_retain(d);

    /* Declared here, not at first use, so the single `fail:` epilogue can clean
     * them whatever step failed. */
    VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
    p->push_bytes = desc->push_constant_bytes;

    /* Pipeline layout: descriptor set + caller's push range.
     *
     * Everything acquired from here on is cleaned by the single `fail:` epilogue
     * at the bottom. Before this, each error path repeated the shader-module
     * destroys by hand (two of them already did, one after another) — a shape
     * that guarantees the next error path added will forget one. */
    VkPushConstantRange push_range = {
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        .offset = 0,
        .size = p->push_bytes,
    };
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = bindings->layout_count,
        .pSetLayouts = bindings->layouts,
        .pushConstantRangeCount = p->push_bytes > 0 ? 1u : 0u,
        .pPushConstantRanges = p->push_bytes > 0 ? &push_range : nullptr,
    };
    VkResult vr = optics_gfx_vk_create_pipeline_layout(d, &plci, &p->layout);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreatePipelineLayout failed", vr);
        goto fail;
    }

    /* Shader modules — temporaries, destroyed after pipeline creation. */
    {
        VkShaderModuleCreateInfo smv = {
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = desc->vertex_spirv_word_count * sizeof(uint32_t),
            .pCode = desc->vertex_spirv,
        };
        vr = vkCreateShaderModule(d->device, &smv, nullptr, &vs);
        if (vr != VK_SUCCESS) {
            vs = VK_NULL_HANDLE;
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                               "vertex vkCreateShaderModule failed", vr);
            goto fail;
        }
        VkShaderModuleCreateInfo smf = {
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = desc->fragment_spirv_word_count * sizeof(uint32_t),
            .pCode = desc->fragment_spirv,
        };
        vr = vkCreateShaderModule(d->device, &smf, nullptr, &fs);
        if (vr != VK_SUCCESS) {
            fs = VK_NULL_HANDLE;
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                               "fragment vkCreateShaderModule failed", vr);
            goto fail;
        }
    }

    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_VERTEX_BIT,
         .module = vs,
         .pName = desc->vertex_entry ? desc->vertex_entry : "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
         .module = fs,
         .pName = desc->fragment_entry ? desc->fragment_entry : "main"},
    };

    /* Vertex input — caller-supplied or empty (BDA-style pulling). */
    VkVertexInputBindingDescription vk_bindings[2] = {};
    VkVertexInputAttributeDescription vk_attrs[16] = {};
    VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
    };
    for (uint32_t binding = 0; binding < 2; ++binding) {
        const optics_gfx_vertex_binding *vb = inputs[binding];
        if (!vb)
            continue;
        vk_bindings[vi.vertexBindingDescriptionCount++] = (VkVertexInputBindingDescription){
            .binding = binding,
            .stride = vb->stride,
            .inputRate = binding ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX,
        };
        for (uint32_t i = 0; i < vb->attribute_count; ++i) {
            vk_attrs[vi.vertexAttributeDescriptionCount++] = (VkVertexInputAttributeDescription){
                .location = vb->attributes[i].location,
                .binding = binding,
                .format = optics_gfx_format_to_vk(vb->attributes[i].format),
                .offset = vb->attributes[i].offset,
            };
        }
    }
    vi.pVertexBindingDescriptions = vk_bindings;
    vi.pVertexAttributeDescriptions = vk_attrs;

    VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = to_vk_topology(desc->topology),
    };
    VkPipelineViewportStateCreateInfo vp = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .scissorCount = 1,
    };
    VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = to_vk_cull(desc->cull),
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f,
    };
    VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    VkPipelineDepthStencilStateCreateInfo ds = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = desc->depth != OPTICS_GFX_DEPTH_NONE,
        .depthWriteEnable = desc->depth == OPTICS_GFX_DEPTH_TEST_AND_WRITE,
        .depthCompareOp = VK_COMPARE_OP_LESS,
    };
    VkPipelineColorBlendAttachmentState ba = blend_for(desc->blend);
    VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = bindings->depth_only ? 0u : 1u,
        .pAttachments = bindings->depth_only ? nullptr : &ba,
    };
    VkDynamicState dyn_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = sizeof(dyn_states) / sizeof(dyn_states[0]),
        .pDynamicStates = dyn_states,
    };
    VkPipelineRenderingCreateInfo prci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount = bindings->depth_only ? 0u : 1u,
        .pColorAttachmentFormats = bindings->depth_only ? nullptr : &color_fmt,
        .depthAttachmentFormat = depth_fmt,
    };
    VkGraphicsPipelineCreateInfo gpci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .pNext = &prci,
        .stageCount = 2,
        .pStages = stages,
        .pVertexInputState = &vi,
        .pInputAssemblyState = &ia,
        .pViewportState = &vp,
        .pRasterizationState = &rs,
        .pMultisampleState = &ms,
        .pDepthStencilState = &ds,
        .pColorBlendState = &cb,
        .pDynamicState = &dyn,
        .layout = p->layout,
    };
    vr = optics_gfx_vk_create_graphics_pipeline(d, &gpci, &p->pipeline);
    vkDestroyShaderModule(d->device, vs, nullptr);
    vkDestroyShaderModule(d->device, fs, nullptr);
    vs = VK_NULL_HANDLE;
    fs = VK_NULL_HANDLE;
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreateGraphicsPipelines failed",
                           vr);
        goto fail;
    }

    *out = p;
    return OPTICS_GFX_OK;

fail:
    optics_gfx_vk_layout_object_destroyed(d, p->layout);
    if (vs != VK_NULL_HANDLE)
        vkDestroyShaderModule(d->device, vs, nullptr);
    if (fs != VK_NULL_HANDLE)
        vkDestroyShaderModule(d->device, fs, nullptr);
    optics_gfx_device_release(p->device);
    optics_gfx_internal_free(d, p);
    return OPTICS_GFX_ERROR_BACKEND_FAILURE;
}

optics_gfx_graphics_pipeline *optics_gfx_graphics_pipeline_retain(optics_gfx_graphics_pipeline *p) {
    if (p)
        atomic_fetch_add_explicit(&p->ref_count, 1u, memory_order_relaxed);
    return p;
}

void optics_gfx_graphics_pipeline_release(optics_gfx_graphics_pipeline *p) {
    if (!p)
        return;
    if (atomic_fetch_sub_explicit(&p->ref_count, 1u, memory_order_acq_rel) != 1u)
        return;

    optics_gfx_device *d = p->device;
    if (p->pipeline) {
        optics_gfx_vk_retire_pipeline(d, p->pipeline);
        p->pipeline = VK_NULL_HANDLE;
    }
    optics_gfx_vk_layout_object_destroyed(d, p->layout);
    /* No "vk_pipeline" release here: the row follows the VkPipeline object, which
     * the retire queue owns from this point. The wrapper's host bytes are the
     * "host" row, cleared by optics_gfx_internal_free below. */
    optics_gfx_internal_free(d, p);
    optics_gfx_device_release(d);
}

VkPipeline optics_gfx_graphics_pipeline_vk_pipeline(const optics_gfx_graphics_pipeline *p) {
    return p ? p->pipeline : VK_NULL_HANDLE;
}

VkPipelineLayout optics_gfx_graphics_pipeline_vk_layout(const optics_gfx_graphics_pipeline *p) {
    return p ? p->layout : VK_NULL_HANDLE;
}

void optics_gfx_graphics_pipeline_bind(optics_gfx_frame *f,
                                       const optics_gfx_graphics_pipeline_bind_opts *opts) {
    if (!f || !opts || !opts->pipeline || !opts->pipeline->pipeline)
        return;
    optics_gfx_graphics_pipeline *p = opts->pipeline;
    if (p->device != optics_gfx_frame_device(f) ||
        !optics_gfx_push_data_valid(opts->push_constants, opts->push_bytes, p->push_bytes)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "invalid graphics pipeline device or push data");
        return;
    }
    VkCommandBuffer cmd = optics_gfx_frame_vk_command_buffer(f);
    if (!cmd)
        return;

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p->pipeline);

    VkDescriptorSet bindless = p->device->bindless.set;
    if (bindless != VK_NULL_HANDLE) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p->layout, 0, 1, &bindless, 0,
                                nullptr);
    }

    if (opts->push_bytes)
        vkCmdPushConstants(cmd, p->layout,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           opts->push_bytes, opts->push_constants);
}
