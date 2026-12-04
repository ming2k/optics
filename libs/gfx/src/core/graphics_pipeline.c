/*
 * Graphics pipeline. Wraps vkCreateGraphicsPipelines + the boilerplate
 * the user otherwise has to write by hand: shader modules, vertex
 * input layout, blend preset selection, depth/stencil preset
 * selection, dynamic viewport+scissor (set per-draw), dynamic-
 * rendering format info via pNext.
 *
 * Pipeline layout includes the device bindless set at slot 0
 * (matching every other gfx pipeline) plus the caller's push range.
 */
#include "internal.h"
#include "shader_internal.h"
#include <optics/gfx/vulkan.h>

#include <stdatomic.h>
#include <string.h>

struct optics_gfx_graphics_pipeline {
    atomic_uint ref_count;
    optics_gfx_device *device;
    VkPipelineLayout layout;
    VkPipeline pipeline;
    uint32_t push_bytes;
    /* Kept so both modules outlive the pipeline even if the caller drops its own
     * references at once (ADR-0197). */
    optics_gfx_shader_module *vertex_module;
    optics_gfx_shader_module *fragment_module;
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

/* The pipeline's vertex binding and the vertex shader's reflected inputs are one
 * contract seen from two sides. Compare both directions: a missing attribute,
 * an extra one, a different format and a duplicate location each get a message
 * that names the location, because "black triangle" is not a diagnosis. */
static bool vertex_binding_matches(const optics_gfx_vertex_binding *binding,
                                   const optics_gfx_shader_info *info) {
    if (info->vertex_input_count == 0) {
        if (binding) {
            OPTICS_GFX_FAIL(
                OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                "vertex_binding is set but the vertex shader declares no vertex inputs");
            return false;
        }
        return true;
    }
    if (!binding || !binding->attributes) {
        OPTICS_GFX_FAILF(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                         "the vertex shader declares %u inputs but no vertex_binding was supplied",
                         info->vertex_input_count);
        return false;
    }
    if (binding->attribute_count != info->vertex_input_count) {
        OPTICS_GFX_FAILF(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                         "vertex_binding has %u attributes but the vertex shader declares %u",
                         binding->attribute_count, info->vertex_input_count);
        return false;
    }
    if (binding->stride == 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "vertex_binding.stride is zero");
        return false;
    }

    for (uint32_t i = 0; i < info->vertex_input_count; ++i) {
        const optics_gfx_shader_vertex_attribute *input = &info->vertex_attributes[i];
        const optics_gfx_vertex_attribute *found = nullptr;
        for (uint32_t k = 0; k < binding->attribute_count; ++k) {
            if (binding->attributes[k].location != input->location)
                continue;
            if (found) {
                OPTICS_GFX_FAILF(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                 "vertex_binding declares location %u more than once",
                                 input->location);
                return false;
            }
            found = &binding->attributes[k];
        }
        if (!found) {
            OPTICS_GFX_FAILF(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                             "the vertex shader reads location %u but vertex_binding does not "
                             "provide it",
                             input->location);
            return false;
        }
        uint32_t expected = optics_gfx_shader_vertex_format_components(input->format);
        uint32_t actual = optics_gfx_shader_vertex_format_components(found->format);
        if (expected == 0 || actual != expected) {
            OPTICS_GFX_FAILF(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                             "vertex location %u: the shader declares %u float32 component(s) "
                             "but vertex_binding format %u supplies %u",
                             input->location, expected, (uint32_t)found->format, actual);
            return false;
        }
    }
    return true;
}

/* Every fragment input must have a vertex output at the same location with the
 * same scalar class and component count. Extra vertex outputs are legal (a
 * shader may compute something the fragment does not read). */
static bool varyings_match(const optics_gfx_shader_info *vertex,
                           const optics_gfx_shader_info *fragment) {
    for (uint32_t i = 0; i < fragment->fragment_input_count; ++i) {
        const optics_gfx_shader_varying *input = &fragment->fragment_inputs[i];
        const optics_gfx_shader_varying *found = nullptr;
        for (uint32_t k = 0; k < vertex->vertex_output_count; ++k) {
            if (vertex->vertex_outputs[k].location == input->location) {
                found = &vertex->vertex_outputs[k];
                break;
            }
        }
        if (!found) {
            OPTICS_GFX_FAILF(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                             "fragment input location %u has no vertex output", input->location);
            return false;
        }
        if (found->components != input->components || found->scalar != input->scalar) {
            OPTICS_GFX_FAILF(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                             "varying location %u: vertex output is %u component(s) of scalar %u "
                             "but the fragment input is %u component(s) of scalar %u",
                             input->location, found->components, (uint32_t)found->scalar,
                             input->components, (uint32_t)input->scalar);
            return false;
        }
    }
    return true;
}

optics_gfx_result optics_gfx_graphics_pipeline_create(optics_gfx_device *d,
                                                      const optics_gfx_graphics_pipeline_desc *desc,
                                                      optics_gfx_graphics_pipeline **out) {
    if (!d || !desc || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (desc->type != OPTICS_GFX_TYPE_GRAPHICS_PIPELINE_DESC) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "desc->type != OPTICS_GFX_TYPE_GRAPHICS_PIPELINE_DESC");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (!desc->vertex_module || !desc->fragment_module) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "graphics pipeline needs a vertex and a fragment shader module");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (optics_gfx_shader_module_stage(desc->vertex_module) != OPTICS_GFX_SHADER_STAGE_VERTEX ||
        optics_gfx_shader_module_stage(desc->fragment_module) != OPTICS_GFX_SHADER_STAGE_FRAGMENT) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "graphics pipeline modules are not (vertex, fragment) in that order");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    optics_gfx_shader_info vertex_info = optics_gfx_shader_module_info(desc->vertex_module);
    optics_gfx_shader_info fragment_info = optics_gfx_shader_module_info(desc->fragment_module);
    /* One pipeline layout serves both stages, so the two blocks must agree on
     * where they end. A disagreement means the two shaders were written against
     * different push layouts. */
    if (vertex_info.push_constant_bytes != fragment_info.push_constant_bytes) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "vertex and fragment modules declare different push-constant extents");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->color_format == OPTICS_GFX_FORMAT_UNDEFINED) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "color_format is required");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (fragment_info.color_output_count != 1u) {
        OPTICS_GFX_FAILF(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                         "the fragment shader writes %u colour outputs; a gfx graphics pipeline "
                         "has exactly one colour attachment",
                         fragment_info.color_output_count);
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (!vertex_binding_matches(desc->vertex_binding, &vertex_info))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (!varyings_match(&vertex_info, &fragment_info))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (vertex_info.push_constant_bytes > d->props.limits.maxPushConstantsSize) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "shader push-constant extent exceeds device maxPushConstantsSize");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    *out = nullptr;

    optics_gfx_graphics_pipeline *p = optics_gfx_internal_alloc(d, sizeof(*p));
    if (!p)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    atomic_init(&p->ref_count, 1u);
    p->device = optics_gfx_device_retain(d);

    /* Declared here, not at first use, so the single `fail:` epilogue can clean
     * them whatever step failed. */
    VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
    p->push_bytes = vertex_info.push_constant_bytes;
    p->vertex_module =
        optics_gfx_shader_module_retain((optics_gfx_shader_module *)desc->vertex_module);
    p->fragment_module =
        optics_gfx_shader_module_retain((optics_gfx_shader_module *)desc->fragment_module);

    /* Pipeline layout: bindless set + caller's push range.
     *
     * Everything acquired from here on is cleaned by the single `fail:` epilogue
     * at the bottom. Before this, each error path repeated the shader-module
     * destroys by hand (two of them already did, one after another) — a shape
     * that guarantees the next error path added will forget one. */
    VkDescriptorSetLayout bindless_layout = d->bindless.layout;
    VkPushConstantRange push_range = {
        .stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
        .offset = 0,
        .size = p->push_bytes,
    };
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = bindless_layout != VK_NULL_HANDLE ? 1u : 0u,
        .pSetLayouts = bindless_layout != VK_NULL_HANDLE ? &bindless_layout : nullptr,
        .pushConstantRangeCount = p->push_bytes > 0 ? 1u : 0u,
        .pPushConstantRanges = p->push_bytes > 0 ? &push_range : nullptr,
    };
    /* Create into a local and assign only on success. Vulkan leaves the output
     * handle undefined when creation fails, so a handle written into the struct by
     * a driver that did not finish must never reach the epilogue's destroy. */
    VkPipelineLayout created_layout = VK_NULL_HANDLE;
    VkResult vr = vkCreatePipelineLayout(d->device, &plci, nullptr, &created_layout);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreatePipelineLayout failed", vr);
        goto fail;
    }
    p->layout = created_layout;
    optics_gfx_vk_layout_object_created(d, p->layout);

    /* Shader modules — temporaries, destroyed after pipeline creation. */
    size_t vertex_words = 0, fragment_words = 0;
    const uint32_t *vertex_spirv =
        optics_gfx_shader_module_words(desc->vertex_module, &vertex_words);
    const uint32_t *fragment_spirv =
        optics_gfx_shader_module_words(desc->fragment_module, &fragment_words);
    {
        VkShaderModuleCreateInfo smv = {
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = vertex_words * sizeof(uint32_t),
            .pCode = vertex_spirv,
        };
        vr = vkCreateShaderModule(d->device, &smv, nullptr, &vs);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                               "vertex vkCreateShaderModule failed", vr);
            goto fail;
        }
        VkShaderModuleCreateInfo smf = {
            .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
            .codeSize = fragment_words * sizeof(uint32_t),
            .pCode = fragment_spirv,
        };
        vr = vkCreateShaderModule(d->device, &smf, nullptr, &fs);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                               "fragment vkCreateShaderModule failed", vr);
            goto fail;
        }
    }

    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_VERTEX_BIT,
         .module = vs,
         .pName = optics_gfx_shader_module_entry(desc->vertex_module)},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
         .module = fs,
         .pName = optics_gfx_shader_module_entry(desc->fragment_module)},
    };

    /* Vertex input — caller-supplied or empty (BDA-style pulling). */
    VkVertexInputBindingDescription vk_binding = {};
    VkVertexInputAttributeDescription vk_attrs[16] = {};
    VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
    };
    if (desc->vertex_binding) {
        const optics_gfx_vertex_binding *vb = desc->vertex_binding;
        if (vb->attribute_count > 16) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                            "vertex_binding.attribute_count exceeds internal cap of 16");
            goto fail;
        }
        vk_binding.binding = 0;
        vk_binding.stride = vb->stride;
        vk_binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
        for (uint32_t i = 0; i < vb->attribute_count; ++i) {
            vk_attrs[i].location = vb->attributes[i].location;
            vk_attrs[i].binding = 0;
            vk_attrs[i].format = optics_gfx_format_to_vk(vb->attributes[i].format);
            vk_attrs[i].offset = vb->attributes[i].offset;
        }
        vi.vertexBindingDescriptionCount = 1;
        vi.pVertexBindingDescriptions = &vk_binding;
        vi.vertexAttributeDescriptionCount = vb->attribute_count;
        vi.pVertexAttributeDescriptions = vk_attrs;
    }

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
        .attachmentCount = 1,
        .pAttachments = &ba,
    };
    VkDynamicState dyn_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = sizeof(dyn_states) / sizeof(dyn_states[0]),
        .pDynamicStates = dyn_states,
    };
    VkFormat color_fmt = optics_gfx_format_to_vk(desc->color_format);
    VkFormat depth_fmt = optics_gfx_format_to_vk(desc->depth_format);
    VkPipelineRenderingCreateInfo prci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .colorAttachmentCount = 1,
        .pColorAttachmentFormats = &color_fmt,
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
    VkPipeline created_pipeline = VK_NULL_HANDLE;
    optics_gfx_device_vk_pipeline_cache_lock(d);
    vr = vkCreateGraphicsPipelines(d->device, d->pipeline_cache, 1, &gpci, nullptr,
                                   &created_pipeline);
    optics_gfx_device_vk_pipeline_cache_unlock(d);
    vkDestroyShaderModule(d->device, vs, nullptr);
    vkDestroyShaderModule(d->device, fs, nullptr);
    vs = VK_NULL_HANDLE;
    fs = VK_NULL_HANDLE;
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreateGraphicsPipelines failed",
                           vr);
        goto fail;
    }

    p->pipeline = created_pipeline;
    *out = p;
    /* The row tracks the VkPipeline object, which is created here and destroyed
     * whenever the retire queue reaches it — not the wrapper, which "host"
     * already counts (ADR-0129, ADR-0197). */
    optics_gfx_vk_pipeline_object_created(d, p->pipeline);
    return OPTICS_GFX_OK;

fail:
    /* One epilogue, so an error path added later cannot forget a resource. Every
     * call tolerates the null handle of a step that never ran, and because both
     * handles are assigned only after their create succeeded, a failed create
     * cannot leave an undefined handle here to be destroyed. */
    optics_gfx_vk_pipeline_object_destroyed(d, p->pipeline);
    p->pipeline = VK_NULL_HANDLE;
    optics_gfx_vk_layout_object_destroyed(d, p->layout);
    p->layout = VK_NULL_HANDLE;
    if (vs != VK_NULL_HANDLE)
        vkDestroyShaderModule(d->device, vs, nullptr);
    if (fs != VK_NULL_HANDLE)
        vkDestroyShaderModule(d->device, fs, nullptr);
    optics_gfx_shader_module_release(p->vertex_module);
    optics_gfx_shader_module_release(p->fragment_module);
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
    optics_gfx_device *pd = p->device;
    optics_gfx_vk_layout_object_destroyed(pd, p->layout);
    optics_gfx_shader_module_release(p->vertex_module);
    optics_gfx_shader_module_release(p->fragment_module);
    /* No "vk_pipeline" release here: the row follows the VkPipeline object, which
     * the retire queue owns from this point. The wrapper's host bytes are the
     * "host" row, cleared by optics_gfx_internal_free below. */
    optics_gfx_internal_free(pd, p);
    optics_gfx_device_release(pd);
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
    const void *push_constants = opts->push_constants;
    uint32_t push_bytes = opts->push_bytes;
    VkCommandBuffer cmd = optics_gfx_frame_vk_command_buffer(f);
    if (!cmd)
        return;

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p->pipeline);

    VkDescriptorSet bindless = p->device->bindless.set;
    if (bindless != VK_NULL_HANDLE) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p->layout, 0, 1, &bindless, 0,
                                nullptr);
    }

    if (push_constants && push_bytes > 0) {
        if (push_bytes > p->push_bytes) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                            "optics_gfx_graphics_pipeline_bind push_bytes exceeds pipeline range");
            return;
        }
        vkCmdPushConstants(cmd, p->layout,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, push_bytes,
                           push_constants);
    }
}
