/* Prepare the coverage buffers for all vector draws in one pass. */
#include "../../vulkan/device.h"
#include "../canvas_tile.h"
#include "backend.h"

#include <string.h>

/* The clear and scan kernels take a single 8-byte packed OpticsBufRef
 * (storage-buffer bindless handle + byte offset, ADR-0212). */
typedef struct canvas_tile_addr_push {
    uint64_t addr;
} canvas_tile_addr_push;
static_assert(sizeof(canvas_tile_addr_push) == sizeof(uint64_t),
              "tile compute push must be one packed OpticsBufRef");

static void vk_mem_barrier2(VkCommandBuffer cmd, VkPipelineStageFlags2 src_stage,
                            VkAccessFlags2 src_access, VkPipelineStageFlags2 dst_stage,
                            VkAccessFlags2 dst_access) {
    VkMemoryBarrier2 mb = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = src_stage,
        .srcAccessMask = src_access,
        .dstStageMask = dst_stage,
        .dstAccessMask = dst_access,
    };
    VkDependencyInfo di = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1,
        .pMemoryBarriers = &mb,
    };
    vkCmdPipelineBarrier2(cmd, &di);
}

static bool ensure_tile_scratch(optics_gfx_canvas *c, optics_gfx_vk_canvas *v, uint32_t slot,
                                size_t needed) {
    if (needed <= v->tile_scratch_cap[slot] && v->tile_scratch[slot])
        return true;
    size_t new_cap = v->tile_scratch_cap[slot] ? v->tile_scratch_cap[slot] : 65536u;
    while (new_cap < needed)
        new_cap *= 2u;

    optics_gfx_buffer_desc bdesc = {
        .type = OPTICS_GFX_TYPE_BUFFER_DESC,
        .size = new_cap,
        .usage = OPTICS_GFX_BUFFER_USAGE_STORAGE,
        .location = OPTICS_GFX_BUFFER_GPU_LOCAL,
        .device_address = true,
    };
    optics_gfx_buffer *buf = nullptr;
    optics_gfx_result r = optics_gfx_buffer_create(c->device, &bdesc, &buf);
    if (r != OPTICS_GFX_OK)
        return false;
    optics_gfx_bindless_storage_buffer_desc sbd = OPTICS_GFX_BINDLESS_STORAGE_BUFFER_DESC_INIT;
    sbd.buffer = buf;
    optics_gfx_bindless_handle bh = OPTICS_GFX_BINDLESS_INVALID;
    r = optics_gfx_bindless_register_storage_buffer(c->device, &sbd, &bh);
    if (r != OPTICS_GFX_OK) {
        optics_gfx_buffer_release(buf);
        return false;
    }
    if (v->tile_scratch_handle[slot] != OPTICS_GFX_BINDLESS_INVALID)
        optics_gfx_device_retire_sampler(c->device, VK_NULL_HANDLE, v->tile_scratch_handle[slot]);
    if (v->tile_scratch[slot])
        optics_gfx_buffer_release(v->tile_scratch[slot]);
    v->tile_scratch[slot] = buf;
    v->tile_scratch_handle[slot] = bh;
    v->tile_scratch_cap[slot] = new_cap;
    return true;
}

static size_t align256(size_t x) {
    return (x + 255u) & ~(size_t)255u;
}

bool canvas_vk_run_tile_compute(optics_gfx_canvas *c, optics_gfx_vk_canvas *v,
                                VkCommandBuffer cmd) {
    if (v->tile_job_count == 0)
        return true;

    size_t clear_bytes = 0;
    size_t total_bytes = 0;
    for (uint32_t i = 0; i < v->tile_job_count; ++i) {
        const vk_tile_job *j = &v->tile_jobs[i];
        size_t num_tiles = (size_t)j->tiles_x * j->tiles_y;
        clear_bytes += align256(num_tiles * sizeof(optics_gfx_tile_desc));
        clear_bytes += align256(num_tiles * OPTICS_GFX_TILE_SIZE * sizeof(int32_t));
    }
    total_bytes = clear_bytes;
    for (uint32_t i = 0; i < v->tile_job_count; ++i) {
        const vk_tile_job *j = &v->tile_jobs[i];
        total_bytes += align256(((size_t)j->max_indices + 1u) * sizeof(uint32_t));
    }

    /* Every shader index into scratch uses a 32-bit byte offset. */
    if (total_bytes > UINT32_MAX) {
        c->pass_error = OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        return false;
    }
    uint32_t slot = v->active_slot;
    if (!ensure_tile_scratch(c, v, slot, total_bytes)) {
        if (c->pass_error == OPTICS_GFX_OK)
            c->pass_error = OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        return false;
    }

    const VkDeviceAddress scratch = optics_gfx_buffer_device_address(v->tile_scratch[slot]);
    if (!scratch) {
        c->pass_error = OPTICS_GFX_ERROR_BACKEND_FAILURE;
        return false;
    }

    optics_gfx_transient disp_slice;
    optics_gfx_result dr = optics_gfx_frame_alloc_transient(
        c->frame, &(optics_gfx_frame_alloc_transient_opts){
                      .bytes = (size_t)v->tile_job_count * sizeof(optics_gfx_gpu_tile_dispatch),
                      .alignment = 16,
                      .out = &disp_slice});
    if (dr != OPTICS_GFX_OK) {
        if (c->pass_error == OPTICS_GFX_OK)
            c->pass_error = dr;
        return false;
    }

    optics_gfx_bindless_handle scratch_h = v->tile_scratch_handle[slot];
    optics_gfx_gpu_tile_dispatch *disps = disp_slice.cpu;

    size_t hdr_cursor = 0;
    size_t idx_cursor = clear_bytes;
    for (uint32_t i = 0; i < v->tile_job_count; ++i) {
        const vk_tile_job *j = &v->tile_jobs[i];
        size_t num_tiles = (size_t)j->tiles_x * j->tiles_y;
        size_t hdr_sz = align256(num_tiles * sizeof(optics_gfx_tile_desc));
        size_t bd_sz = align256(num_tiles * OPTICS_GFX_TILE_SIZE * sizeof(int32_t));
        size_t idx_sz = align256(((size_t)j->max_indices + 1u) * sizeof(uint32_t));

        disps[i] = (optics_gfx_gpu_tile_dispatch){
            .segs = j->segs_gpu,
            .tile_headers = optics_gfx_buf_ref_pack(scratch_h, (uint32_t)hdr_cursor),
            .row_backdrops = optics_gfx_buf_ref_pack(scratch_h, (uint32_t)(hdr_cursor + hdr_sz)),
            .tile_indices = optics_gfx_buf_ref_pack(scratch_h, (uint32_t)idx_cursor),
            .seg_count = j->seg_count,
            .max_indices = j->max_indices,
            .tile_ox = j->tile_ox,
            .tile_oy = j->tile_oy,
            .tiles_x = j->tiles_x,
            .tiles_y = j->tiles_y,
            .fill_rule = j->fill_rule,
        };
        hdr_cursor += hdr_sz + bd_sz;
        idx_cursor += idx_sz;
    }

    for (uint32_t i = 0; i < v->ops_count; ++i) {
        vk_canvas_op *op = &v->ops[i];
        if (op->kind == VK_OP_DRAW && op->draw.tile_job_idx != UINT32_MAX) {
            op->draw.push.vector.tile_dispatch = optics_gfx_buf_ref_pack(
                disp_slice.bindless_handle,
                disp_slice.offset +
                    op->draw.tile_job_idx * (uint32_t)sizeof(optics_gfx_gpu_tile_dispatch));
        }
    }

    /* A pass can reuse scratch read by an earlier pass in this frame. */
    vk_mem_barrier2(
        cmd, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT);

    /* Each header and backdrop span is padded to 256 bytes, exactly one
     * workgroup. Keep variable-sized fills on a prebuilt pipeline and split
     * at Vulkan's guaranteed group-count limit. Never clear the index tail. */
    for (size_t offset = 0; offset < clear_bytes;) {
        size_t groups = (clear_bytes - offset) / 256u;
        uint32_t count = groups > 65535u ? 65535u : (uint32_t)groups;
        canvas_tile_addr_push push = {.addr = optics_gfx_buf_ref_pack(scratch_h, (uint32_t)offset)};
        optics_gfx_compute_dispatch(&(optics_gfx_compute_dispatch_opts){
            .cmd = cmd,
            .pipeline = v->tile_pipes[CANVAS_TILE_PIPE_CLEAR],
            .push_constants = &push,
            .push_bytes = sizeof push,
            .group_x = count,
            .group_y = 1u,
            .group_z = 1u,
        });
        offset += (size_t)count * 256u;
    }
    vk_mem_barrier2(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);

    for (uint32_t i = 0; i < v->tile_job_count; ++i) {
        uint64_t addr = optics_gfx_buf_ref_pack(
            disp_slice.bindless_handle,
            disp_slice.offset + i * (uint32_t)sizeof(optics_gfx_gpu_tile_dispatch));
        const canvas_tile_bin_push push = {.dispatch = addr, .scratch = scratch};
        uint32_t gx = (v->tile_jobs[i].seg_count + 63u) / 64u;
        optics_gfx_compute_dispatch(&(optics_gfx_compute_dispatch_opts){
            .cmd = cmd,
            .pipeline = v->tile_pipes[CANVAS_TILE_PIPE_BIN_COUNT],
            .push_constants = &push,
            .push_bytes = sizeof push,
            .group_x = gx > 0 ? gx : 1u,
            .group_y = 1u,
            .group_z = 1u,
        });
    }
    vk_mem_barrier2(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);

    for (uint32_t i = 0; i < v->tile_job_count; ++i) {
        uint64_t addr = optics_gfx_buf_ref_pack(
            disp_slice.bindless_handle,
            disp_slice.offset + i * (uint32_t)sizeof(optics_gfx_gpu_tile_dispatch));
        canvas_tile_addr_push push = {.addr = addr};
        optics_gfx_compute_dispatch(&(optics_gfx_compute_dispatch_opts){
            .cmd = cmd,
            .pipeline = v->tile_pipes[CANVAS_TILE_PIPE_SCAN_OFFSETS],
            .push_constants = &push,
            .push_bytes = sizeof push,
            .group_x = 1u,
            .group_y = 1u,
            .group_z = 1u,
        });
    }
    for (uint32_t i = 0; i < v->tile_job_count; ++i) {
        uint64_t addr = optics_gfx_buf_ref_pack(
            disp_slice.bindless_handle,
            disp_slice.offset + i * (uint32_t)sizeof(optics_gfx_gpu_tile_dispatch));
        canvas_tile_addr_push backdrop_push = {.addr = addr};
        uint32_t row_gx = (v->tile_jobs[i].tiles_y * OPTICS_GFX_TILE_SIZE + 63u) / 64u;
        optics_gfx_compute_dispatch(&(optics_gfx_compute_dispatch_opts){
            .cmd = cmd,
            .pipeline = v->tile_pipes[CANVAS_TILE_PIPE_SCAN_BACKDROP],
            .push_constants = &backdrop_push,
            .push_bytes = sizeof backdrop_push,
            .group_x = row_gx > 0 ? row_gx : 1u,
            .group_y = 1u,
            .group_z = 1u,
        });
    }
    vk_mem_barrier2(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);

    for (uint32_t i = 0; i < v->tile_job_count; ++i) {
        uint64_t addr = optics_gfx_buf_ref_pack(
            disp_slice.bindless_handle,
            disp_slice.offset + i * (uint32_t)sizeof(optics_gfx_gpu_tile_dispatch));
        const canvas_tile_bin_push scatter_push = {.dispatch = addr, .scratch = scratch};
        uint32_t gx = (v->tile_jobs[i].seg_count + 63u) / 64u;
        optics_gfx_compute_dispatch(&(optics_gfx_compute_dispatch_opts){
            .cmd = cmd,
            .pipeline = v->tile_pipes[CANVAS_TILE_PIPE_BIN_SCATTER],
            .push_constants = &scatter_push,
            .push_bytes = sizeof scatter_push,
            .group_x = gx > 0 ? gx : 1u,
            .group_y = 1u,
            .group_z = 1u,
        });
    }
    vk_mem_barrier2(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
    return true;
}
