/*
 * Compute pipelines + dispatch.
 *
 * Pipeline layout includes the device bindless set at descriptor
 * slot 0; pipelines that don't reach for any descriptors still
 * bind it (cheap). Push constants are declared exactly as the
 * caller asked, so the SPIR-V matches.
 */
#include "../core/internal.h"
#include "../core/shader_internal.h"
#include "internal.h"
#include <optics/gfx/compute.h>

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

struct optics_gfx_compute_pipeline {
    atomic_uint ref_count;
    optics_gfx_device *device; /* retained unless device_weak */
    bool device_weak;          /* see optics_gfx_compute_pipeline_make_device_weak */

    VkPipelineLayout layout;
    VkPipeline pipeline;
    uint32_t push_bytes;
    /* Kept so the module outlives the pipeline even if the caller drops its own
     * reference at once (ADR-0197). Modules are device-independent and immutable,
     * so this is a refcount, not a GPU resource. */
    optics_gfx_shader_module *module;
};

optics_gfx_result optics_gfx_compute_pipeline_create(optics_gfx_device *d,
                                                     const optics_gfx_compute_pipeline_desc *desc,
                                                     optics_gfx_compute_pipeline **out) {
    if (!d || !desc || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (desc->type != OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "desc->type != OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (!desc->module) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "compute pipeline needs a shader module");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (optics_gfx_shader_module_stage(desc->module) != OPTICS_GFX_SHADER_STAGE_COMPUTE) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "compute pipeline needs a compute shader module");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    optics_gfx_shader_info info = optics_gfx_shader_module_info(desc->module);
    /* The module bounded this at creation against the published budget; this
     * catches the remaining case, a device whose limit is below it (gfx refuses
     * such a device at creation, so this is unreachable in practice and cheap
     * insurance). */
    if (info.push_constant_bytes > d->props.limits.maxPushConstantsSize) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "shader push-constant extent exceeds device maxPushConstantsSize");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    *out = nullptr;

    optics_gfx_compute_pipeline *p = optics_gfx_internal_alloc(d, sizeof(*p));
    if (!p)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    atomic_init(&p->ref_count, 1u);
    /* Declared here, not at first use, so the single `fail:` epilogue can clean
     * it whatever step failed (ADR-0197 §6c). */
    VkShaderModule module = VK_NULL_HANDLE;
    p->device = optics_gfx_device_retain(d);
    p->push_bytes = info.push_constant_bytes;
    p->module = optics_gfx_shader_module_retain((optics_gfx_shader_module *)desc->module);

    /* Pipeline layout: bindless set + caller's push constants. */
    VkDescriptorSetLayout bindless_layout = d->bindless.layout;
    VkPushConstantRange push_range = {
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        .offset = 0,
        .size = p->push_bytes,
    };
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &bindless_layout,
        .pushConstantRangeCount = p->push_bytes > 0 ? 1u : 0u,
        .pPushConstantRanges = p->push_bytes > 0 ? &push_range : nullptr,
    };
    /* Create into a local and assign only on success: Vulkan leaves the output
     * handle undefined on failure, so an unfinished create must never park a
     * handle in the struct for the epilogue to destroy. */
    VkPipelineLayout created_layout = VK_NULL_HANDLE;
    VkResult vr = vkCreatePipelineLayout(d->device, &plci, nullptr, &created_layout);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreatePipelineLayout failed", vr);
        goto fail;
    }
    p->layout = created_layout;
    optics_gfx_vk_layout_object_created(d, p->layout);

    /* Vulkan shader module, from the validated bytes. */
    size_t spirv_words = 0;
    const uint32_t *spirv = optics_gfx_shader_module_words(desc->module, &spirv_words);
    VkShaderModuleCreateInfo smci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = spirv_words * sizeof(uint32_t),
        .pCode = spirv,
    };
    vr = vkCreateShaderModule(d->device, &smci, nullptr, &module);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreateShaderModule failed", vr);
        goto fail;
    }

    /* Pipeline. The shader module is owned only for the lifetime of
     * the create call — after vkCreateComputePipelines, the pipeline
     * is the only consumer and the module can be destroyed. */
    VkPipelineShaderStageCreateInfo stage = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
        .stage = VK_SHADER_STAGE_COMPUTE_BIT,
        .module = module,
        .pName = optics_gfx_shader_module_entry(desc->module),
    };
    VkComputePipelineCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = stage,
        .layout = p->layout,
    };
    VkPipeline created_pipeline = VK_NULL_HANDLE;
    optics_gfx_device_vk_pipeline_cache_lock(d);
    vr = vkCreateComputePipelines(d->device, d->pipeline_cache, 1, &cpci, nullptr,
                                  &created_pipeline);
    optics_gfx_device_vk_pipeline_cache_unlock(d);
    vkDestroyShaderModule(d->device, module, nullptr);
    module = VK_NULL_HANDLE;
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreateComputePipelines failed", vr);
        goto fail;
    }

    p->pipeline = created_pipeline;
    *out = p;
    /* The row tracks the VkPipeline object (ADR-0129 vocabulary: "vk_pipeline" is
     * a VkPipeline), created here and destroyed by the retire queue. Compute
     * pipelines were previously unaccounted for entirely. */
    optics_gfx_vk_pipeline_object_created(d, p->pipeline);
    return OPTICS_GFX_OK;

fail:
    /* One epilogue: an error path added later cannot forget a resource. Both
     * handles are assigned only after their create succeeded, so a failed create
     * cannot leave an undefined handle here. */
    optics_gfx_vk_pipeline_object_destroyed(d, p->pipeline);
    p->pipeline = VK_NULL_HANDLE;
    optics_gfx_vk_layout_object_destroyed(d, p->layout);
    p->layout = VK_NULL_HANDLE;
    if (module != VK_NULL_HANDLE)
        vkDestroyShaderModule(d->device, module, nullptr);
    optics_gfx_shader_module_release(p->module);
    optics_gfx_device_release(p->device);
    optics_gfx_internal_free(d, p);
    return OPTICS_GFX_ERROR_BACKEND_FAILURE;
}

optics_gfx_compute_pipeline *optics_gfx_compute_pipeline_retain(optics_gfx_compute_pipeline *p) {
    if (p)
        atomic_fetch_add_explicit(&p->ref_count, 1u, memory_order_relaxed);
    return p;
}

void optics_gfx_compute_pipeline_release(optics_gfx_compute_pipeline *p) {
    if (!p)
        return;
    if (atomic_fetch_sub_explicit(&p->ref_count, 1u, memory_order_acq_rel) != 1u)
        return; /* other owners keep it alive; nothing to retire */

    optics_gfx_device *d = p->device;
    if (p->pipeline) {
        /* Ownership of the VkPipeline moves to the retire queue; the
         * wrapper is freed below, so nothing else will destroy it. */
        optics_gfx_vk_retire_pipeline(d, p->pipeline);
        p->pipeline = VK_NULL_HANDLE;
    }
    optics_gfx_device *pd = p->device;
    bool weak = p->device_weak;
    optics_gfx_vk_layout_object_destroyed(pd, p->layout);
    optics_gfx_shader_module_release(p->module);
    optics_gfx_internal_free(pd, p);
    if (!weak)
        optics_gfx_device_release(pd);
}

void optics_gfx_compute_pipeline_make_device_weak(optics_gfx_compute_pipeline *p) {
    if (!p || p->device_weak)
        return;
    p->device_weak = true;
    optics_gfx_device_release(p->device);
}

VkPipeline optics_gfx_compute_pipeline_vk_pipeline(optics_gfx_compute_pipeline *p) {
    return p ? p->pipeline : VK_NULL_HANDLE;
}
VkPipelineLayout optics_gfx_compute_pipeline_vk_layout(optics_gfx_compute_pipeline *p) {
    return p ? p->layout : VK_NULL_HANDLE;
}

void optics_gfx_compute_dispatch(const optics_gfx_compute_dispatch_opts *opts) {
    if (!opts || !opts->cmd || !opts->pipeline || !opts->pipeline->pipeline)
        return;
    VkCommandBuffer cmd = opts->cmd;
    optics_gfx_compute_pipeline *pipeline = opts->pipeline;
    const void *push_constants = opts->push_constants;
    uint32_t push_bytes = opts->push_bytes;
    uint32_t group_x = opts->group_x;
    uint32_t group_y = opts->group_y;
    uint32_t group_z = opts->group_z;

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline->pipeline);

    /* Bind the device bindless set. Even pipelines that don't reach
     * for any descriptors still bind it — pipelines that DO reach for
     * it must use set=0, the convention of the heap layout. */
    VkDescriptorSet bindless = pipeline->device->bindless.set;
    if (bindless != VK_NULL_HANDLE) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline->layout, 0, 1,
                                &bindless, 0, nullptr);
    }

    if (push_constants && push_bytes > 0) {
        if (push_bytes > pipeline->push_bytes) {
            /* Refuse to write past the pipeline's declared range — the
             * shader would read garbage beyond what its push block
             * declared, masking a mismatched build silently. Skip the
             * dispatch entirely and surface the error. */
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                            "optics_gfx_compute_dispatch push_bytes exceeds pipeline range");
            return;
        }
        vkCmdPushConstants(cmd, pipeline->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, push_bytes,
                           push_constants);
    }

    vkCmdDispatch(cmd, group_x, group_y, group_z);
}
