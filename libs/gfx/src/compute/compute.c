/*
 * Compute pipelines + dispatch.
 *
 * Pipeline layout includes the device bindless set at descriptor
 * slot 0; pipelines that don't reach for any descriptors still
 * bind it (cheap). Push constants are declared exactly as the
 * caller asked, so the SPIR-V matches.
 */
#include "../vulkan/device.h"
#include "../vulkan/result.h"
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
    if (!optics_gfx_push_range_valid(desc->push_constant_bytes,
                                     d->props.limits.maxPushConstantsSize)) {
        OPTICS_GFX_FAIL(
            OPTICS_GFX_ERROR_INVALID_ARGUMENT,
            "push_constant_bytes must fit the device and gfx limits in whole 32-bit words");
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
    VkResult vr = optics_gfx_vk_create_pipeline_layout(d, &plci, &p->layout);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreatePipelineLayout failed", vr);
        goto fail;
    }

    /* Vulkan shader module, from the validated bytes. */
    VkShaderModuleCreateInfo smci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = desc->spirv_word_count * sizeof(uint32_t),
        .pCode = desc->spirv,
    };
    vr = vkCreateShaderModule(d->device, &smci, nullptr, &module);
    if (vr != VK_SUCCESS) {
        module = VK_NULL_HANDLE;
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
    vr = optics_gfx_vk_create_compute_pipeline(d, &cpci, &p->pipeline);
    vkDestroyShaderModule(d->device, module, nullptr);
    module = VK_NULL_HANDLE;
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreateComputePipelines failed", vr);
        goto fail;
    }

    *out = p;
    return OPTICS_GFX_OK;

fail:
    optics_gfx_vk_layout_object_destroyed(d, p->layout);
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
    bool weak = p->device_weak;
    optics_gfx_vk_layout_object_destroyed(d, p->layout);
    optics_gfx_internal_free(d, p);
    if (!weak)
        optics_gfx_device_release(d);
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

static bool dispatch_valid(const optics_gfx_compute_dispatch_opts *opts) {
    const optics_gfx_compute_pipeline *p = opts->pipeline;
    if (!p || !optics_gfx_push_data_valid(opts->push_constants, opts->push_bytes, p->push_bytes))
        return false;
    const uint32_t *limit = p->device->props.limits.maxComputeWorkGroupCount;
    return opts->group_x <= limit[0] && opts->group_y <= limit[1] && opts->group_z <= limit[2];
}

static void record_dispatch(VkCommandBuffer cmd, const optics_gfx_compute_dispatch_opts *opts) {
    const optics_gfx_compute_pipeline *pipeline = opts->pipeline;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline->pipeline);

    /* Bind the device bindless set. Even pipelines that don't reach
     * for any descriptors still bind it — pipelines that DO reach for
     * it must use set=0, the convention of the heap layout. */
    VkDescriptorSet bindless = pipeline->device->bindless.set;
    if (bindless != VK_NULL_HANDLE) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline->layout, 0, 1,
                                &bindless, 0, nullptr);
    }

    if (opts->push_bytes)
        vkCmdPushConstants(cmd, pipeline->layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, opts->push_bytes,
                           opts->push_constants);
    vkCmdDispatch(cmd, opts->group_x, opts->group_y, opts->group_z);
}

void optics_gfx_compute_dispatch(const optics_gfx_compute_dispatch_opts *opts) {
    if (!opts || !opts->cmd || !dispatch_valid(opts)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "invalid compute dispatch");
        return;
    }
    record_dispatch(opts->cmd, opts);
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
    for (size_t i = 0; i < count; i++) {
        const optics_gfx_compute_dispatch_opts *o = &dispatches[i];
        if (o->cmd || !dispatch_valid(o) || o->pipeline->device != d || !o->group_x ||
            !o->group_y || !o->group_z) {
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
            record_dispatch(cmd, &dispatches[i]);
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
    optics_gfx_result r = optics_gfx_vk_result(vr);
    OPTICS_GFX_FAIL_VK(r, "compute batch submission failed", vr);
    return r;
}

bool optics_gfx_compute_pipeline_supported(const optics_gfx_device *d,
                                           optics_gfx_compute_bytecode_format format) {
    return d != nullptr && format == OPTICS_GFX_COMPUTE_BYTECODE_SPIRV;
}

optics_gfx_result optics_gfx_bindless_compute_create(optics_gfx_device *d,
                                                     const optics_gfx_bindless_compute_desc *desc,
                                                     optics_gfx_compute_pipeline **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!d || !desc || desc->type != OPTICS_GFX_TYPE_BINDLESS_COMPUTE_DESC || !desc->code ||
        !desc->code_bytes)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (desc->next || desc->format != OPTICS_GFX_COMPUTE_BYTECODE_SPIRV)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    if ((desc->code_bytes & 3u) != 0 || ((uintptr_t)desc->code & 3u) != 0)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_compute_pipeline_desc vk_desc = {
        .type = OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC,
        .next = nullptr,
        .spirv = (const uint32_t *)desc->code,
        .spirv_word_count = desc->code_bytes / sizeof(uint32_t),
        .entry_point = desc->entry_point,
        .push_constant_bytes = desc->push_constant_bytes,
    };
    return optics_gfx_compute_pipeline_create(d, &vk_desc, out);
}

optics_gfx_compute_pipeline *optics_gfx_bindless_compute_retain(optics_gfx_compute_pipeline *p) {
    return optics_gfx_compute_pipeline_retain(p);
}

void optics_gfx_bindless_compute_release(optics_gfx_compute_pipeline *p) {
    optics_gfx_compute_pipeline_release(p);
}

optics_gfx_result
optics_gfx_bindless_compute_submit(const optics_gfx_bindless_dispatch_opts *dispatches,
                                   size_t count) {
    if (!count || !dispatches || !dispatches[0].pipeline)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_compute_dispatch_opts stack_buf[16];
    optics_gfx_compute_dispatch_opts *vk_ops = stack_buf;
    optics_gfx_device *d = dispatches[0].pipeline->device;
    if (count > 16) {
        vk_ops = optics_gfx_internal_alloc(d, count * sizeof(*vk_ops));
        if (!vk_ops)
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    for (size_t i = 0; i < count; i++) {
        vk_ops[i] = (optics_gfx_compute_dispatch_opts){
            .cmd = VK_NULL_HANDLE,
            .pipeline = dispatches[i].pipeline,
            .push_constants = dispatches[i].push_constants,
            .push_bytes = dispatches[i].push_bytes,
            .group_x = dispatches[i].group_x,
            .group_y = dispatches[i].group_y,
            .group_z = dispatches[i].group_z,
        };
    }
    optics_gfx_result r = optics_gfx_compute_submit(vk_ops, count);
    if (vk_ops != stack_buf)
        optics_gfx_internal_free(d, vk_ops);
    return r;
}
