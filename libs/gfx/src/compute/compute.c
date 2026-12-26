/*
 * Compute pipelines + dispatch.
 *
 * Pipeline layout includes the device bindless set at descriptor
 * slot 0; pipelines that don't reach for any descriptors still
 * bind it (cheap). Push constants are declared exactly as the
 * caller asked, so the SPIR-V matches.
 */
#include "../vulkan/device.h"
#include "../vulkan/spirv.h"
#include "internal.h"
#include <optics/gfx/compute.h>

#include <stdalign.h>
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
};

optics_gfx_result optics_gfx_compute_pipeline_create(optics_gfx_device *d,
                                                     const optics_gfx_compute_pipeline_desc *desc,
                                                     optics_gfx_compute_pipeline **out) {
    if (!d || !desc || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (desc->type != OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC || desc->next) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "desc->type != OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC or non-null next");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (!optics_gfx_validate_spirv(desc->spirv, desc->spirv_word_count, "compute"))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (desc->push_constant_bytes > OPTICS_GFX_PUSH_CONSTANT_BYTES ||
        desc->push_constant_bytes > d->props.limits.maxPushConstantsSize) {
        OPTICS_GFX_FAIL(
            OPTICS_GFX_ERROR_INVALID_ARGUMENT,
            "push_constant_bytes exceeds OPTICS_GFX_PUSH_CONSTANT_BYTES or device limit");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    *out = nullptr;

    optics_gfx_compute_pipeline *p = optics_gfx_internal_alloc(d, sizeof(*p));
    if (!p)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    atomic_init(&p->ref_count, 1u);
    VkShaderModule module = VK_NULL_HANDLE;
    p->device = optics_gfx_device_retain(d);
    p->push_bytes = desc->push_constant_bytes;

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
    VkShaderModuleCreateInfo smci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = desc->spirv_word_count * sizeof(uint32_t),
        .pCode = desc->spirv,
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
        .pName = desc->entry_point ? desc->entry_point : "main",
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

/* Bindless indices and device addresses live inside arbitrary push data.
 * A global dependency also covers resources invisible to the recorder. */
static void compute_barrier(VkCommandBuffer cmd, VkPipelineStageFlags2 src,
                            VkPipelineStageFlags2 dst) {
    VkMemoryBarrier2 barrier = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = src,
        .srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT,
        .dstStageMask = dst,
        .dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
    };
    VkDependencyInfo dependency = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1,
        .pMemoryBarriers = &barrier,
    };
    vkCmdPipelineBarrier2(cmd, &dependency);
}

optics_gfx_result optics_gfx_compute_submit(const optics_gfx_compute_dispatch_opts *dispatches,
                                            size_t count) {
    if (!count || !dispatches || !dispatches[0].pipeline)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_device *d = dispatches[0].pipeline->device;
    const uint32_t *limit = d->props.limits.maxComputeWorkGroupCount;
    for (size_t i = 0; i < count; i++) {
        const optics_gfx_compute_dispatch_opts *o = &dispatches[i];
        if (o->cmd || !o->pipeline || o->pipeline->device != d ||
            (o->push_bytes && !o->push_constants) || o->push_bytes % 4 ||
            o->push_bytes > o->pipeline->push_bytes || !o->group_x || !o->group_y || !o->group_z ||
            o->group_x > limit[0] || o->group_y > limit[1] || o->group_z > limit[2]) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "invalid compute batch entry");
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        }
    }
    if (atomic_load_explicit(&d->upload_batch_open, memory_order_acquire)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BUSY, "flush uploads before compute submission");
        return OPTICS_GFX_ERROR_BUSY;
    }

    optics_gfx_vk_upload_pending_sweep(d);
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkResult vr = optics_gfx_vk_new_transient_cmd(d, d->graphics_family, &pool, &cmd);
    if (vr == VK_SUCCESS) {
        for (size_t i = 0; i < count; i++) {
            compute_barrier(cmd,
                            i ? VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT
                              : VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
            optics_gfx_compute_dispatch_opts dispatch = dispatches[i];
            dispatch.cmd = cmd;
            optics_gfx_compute_dispatch(&dispatch);
        }
        compute_barrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_2_HOST_BIT);
        vr = vkEndCommandBuffer(cmd);
        if (vr == VK_SUCCESS)
            vr = optics_gfx_vk_submit_compute(d, pool, cmd);
        if (vr == VK_SUCCESS)
            return OPTICS_GFX_OK;
        optics_gfx_vk_recycle_transient_cmd(d, pool, d->graphics_family, cmd);
    }
    optics_gfx_result r = optics_gfx_vk_submit_result(vr);
    OPTICS_GFX_FAIL_VK(r, "compute batch submission failed", vr);
    return r;
}
