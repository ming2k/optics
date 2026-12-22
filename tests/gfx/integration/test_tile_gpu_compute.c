/*
 * Real-driver GPU tile-compute rasterizer execution (ADR-0120 Phase B hardware gate).
 *
 * Dispatches canvas_tile_raster.comp directly onto the physical Vulkan device,
 * evaluates exact analytic area coverage at 1x on a high-contrast oblique edge,
 * and asserts that the resulting coverage levels exceed the 16-level ceiling.
 */
#include "gfx_test.h"
#include "optics_test.h"

#include "../../../libs/gfx/src/canvas/canvas_tile.h"
#include <math.h>
#include <optics/gfx.h>
#include <optics/gfx/compute.h>
#include <optics/gfx/core.h>
#include <optics/gfx/vulkan.h>
#include <stdalign.h>
#include <stdlib.h>
#include <string.h>

alignas(uint32_t) static const unsigned char canvas_tile_raster_comp_spv[] = {
#embed "canvas_tile_raster.comp.spv"
};

typedef struct canvas_tile_raster_push {
    uint64_t segs;
    uint64_t tiles;
    uint64_t row_backdrops;
    uint64_t indices;
    uint64_t cov_data;
    uint32_t tiles_x;
    uint32_t tiles_y;
    uint32_t width;
    uint32_t height;
    uint32_t fill_rule;
    float ox;
    float oy;
} canvas_tile_raster_push;
static_assert(sizeof(canvas_tile_raster_push) == 72, "canvas_tile_raster_push layout");

#define W 128u
#define H 128u

static int count_distinct_levels(const float *cov, uint32_t w, uint32_t h) {
    bool seen[256];
    memset(seen, 0, sizeof(seen));
    for (uint32_t y = 8; y < 30 && y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            float c = cov[(size_t)y * w + x];
            int b = (int)floorf(c * 255.0f + 0.5f);
            if (b >= 0 && b <= 255)
                seen[b] = true;
        }
    }
    int n = 0;
    for (int i = 0; i < 256; ++i)
        n += seen[i];
    return n;
}

int main(void) {
    optics_gfx_device *d = optics_gfx_test_make_headless_device();
    if (!d) {
        fprintf(stderr, "test_tile_gpu_compute: no Vulkan device available; skipping\n");
        OT_SKIP("no Vulkan device");
    }

    VkDevice vk = optics_gfx_device_vk_device(d);
    VkQueue queue = optics_gfx_device_vk_graphics_queue(d);
    uint32_t qfam = optics_gfx_device_vk_graphics_family(d);

    /* 1. Oblique edge geometry (matching test_canvas_coverage_ceiling probe) */
    optics_gfx_point pts[4] = {
        {0.0f, 6.0f},
        {127.0f, 21.0f},
        {127.0f, 127.0f},
        {0.0f, 127.0f},
    };
    optics_gfx_canvas_contour con = {.start = 0, .count = 4, .closed = true};

    optics_gfx_tile_segment segs[4];
    optics_gfx_rect bounds;
    uint32_t n_segs = canvas_tile_extract_segments(pts, &con, 1, segs, 4, &bounds);
    OT_EXPECT(n_segs == 4);

    uint32_t tx = 0, ty = 0;
    canvas_tile_grid_dims(W, H, &tx, &ty);
    uint32_t total_tiles = tx * ty;

    optics_gfx_tile_desc *tiles = calloc(total_tiles, sizeof(optics_gfx_tile_desc));
    int32_t *row_bd = calloc((size_t)total_tiles * OPTICS_GFX_TILE_SIZE, sizeof(int32_t));
    uint32_t total_indices = 0;
    canvas_tile_bin_segments(segs, n_segs, W, H, tiles, nullptr, 0, &total_indices);

    uint32_t *indices = calloc((size_t)total_indices + 1u, sizeof(uint32_t));
    OT_EXPECT(tiles && row_bd && indices);
    if (!tiles || !row_bd || !indices) {
        free(tiles);
        free(row_bd);
        free(indices);
        optics_gfx_device_release(d);
        return OT_REPORT();
    }

    canvas_tile_bin_segments(segs, n_segs, W, H, tiles, indices, total_indices, &total_indices);
    canvas_tile_compute_backdrop(segs, n_segs, W, H, row_bd);

    /* 2. Upload Segments SSBO */
    optics_gfx_buffer *seg_buf = nullptr;
    OT_EXPECT(canvas_tile_upload_segments(d, segs, n_segs, OPTICS_GFX_FILL_NON_ZERO, bounds,
                                          &seg_buf) == OPTICS_GFX_OK);
    optics_gfx_bindless_handle seg_h = OPTICS_GFX_BINDLESS_INVALID;
    optics_gfx_bindless_storage_buffer_desc sbd = OPTICS_GFX_BINDLESS_STORAGE_BUFFER_DESC_INIT;
    sbd.buffer = seg_buf;
    OT_EXPECT(optics_gfx_bindless_register_storage_buffer(d, &sbd, &seg_h) == OPTICS_GFX_OK);
    uint64_t seg_addr =
        optics_gfx_buf_ref_pack(seg_h, (uint32_t)sizeof(optics_gfx_tile_segment_header));

    /* 3. Upload Tiles & Row-Backdrops SSBOs */
    optics_gfx_buffer_desc tile_bdesc = {
        .type = OPTICS_GFX_TYPE_BUFFER_DESC,
        .size = total_tiles * sizeof(optics_gfx_tile_desc),
        .usage = OPTICS_GFX_BUFFER_USAGE_STORAGE,
        .location = OPTICS_GFX_BUFFER_HOST_VISIBLE,
        .initial_data = tiles,
    };
    optics_gfx_buffer *tile_buf = nullptr;
    OT_EXPECT(optics_gfx_buffer_create(d, &tile_bdesc, &tile_buf) == OPTICS_GFX_OK);
    optics_gfx_bindless_handle tile_h = OPTICS_GFX_BINDLESS_INVALID;
    sbd.buffer = tile_buf;
    OT_EXPECT(optics_gfx_bindless_register_storage_buffer(d, &sbd, &tile_h) == OPTICS_GFX_OK);
    uint64_t tile_addr = optics_gfx_buf_ref_pack(tile_h, 0u);

    optics_gfx_buffer_desc bd_bdesc = {
        .type = OPTICS_GFX_TYPE_BUFFER_DESC,
        .size = (size_t)total_tiles * OPTICS_GFX_TILE_SIZE * sizeof(int32_t),
        .usage = OPTICS_GFX_BUFFER_USAGE_STORAGE,
        .location = OPTICS_GFX_BUFFER_HOST_VISIBLE,
        .initial_data = row_bd,
    };
    optics_gfx_buffer *bd_buf = nullptr;
    OT_EXPECT(optics_gfx_buffer_create(d, &bd_bdesc, &bd_buf) == OPTICS_GFX_OK);
    optics_gfx_bindless_handle bd_h = OPTICS_GFX_BINDLESS_INVALID;
    sbd.buffer = bd_buf;
    OT_EXPECT(optics_gfx_bindless_register_storage_buffer(d, &sbd, &bd_h) == OPTICS_GFX_OK);
    uint64_t bd_addr = optics_gfx_buf_ref_pack(bd_h, 0u);

    /* 4. Upload Indices SSBO */
    optics_gfx_buffer_desc idx_bdesc = {
        .type = OPTICS_GFX_TYPE_BUFFER_DESC,
        .size = (total_indices + 1) * sizeof(uint32_t),
        .usage = OPTICS_GFX_BUFFER_USAGE_STORAGE,
        .location = OPTICS_GFX_BUFFER_HOST_VISIBLE,
        .initial_data = indices,
    };
    optics_gfx_buffer *idx_buf = nullptr;
    OT_EXPECT(optics_gfx_buffer_create(d, &idx_bdesc, &idx_buf) == OPTICS_GFX_OK);
    optics_gfx_bindless_handle idx_h = OPTICS_GFX_BINDLESS_INVALID;
    sbd.buffer = idx_buf;
    OT_EXPECT(optics_gfx_bindless_register_storage_buffer(d, &sbd, &idx_h) == OPTICS_GFX_OK);
    uint64_t idx_addr = optics_gfx_buf_ref_pack(idx_h, 0u);

    /* 5. Destination Coverage SSBO */
    optics_gfx_buffer_desc cov_bdesc = {
        .type = OPTICS_GFX_TYPE_BUFFER_DESC,
        .size = (size_t)W * H * sizeof(float),
        .usage = OPTICS_GFX_BUFFER_USAGE_STORAGE | OPTICS_GFX_BUFFER_USAGE_TRANSFER_SRC,
        .location = OPTICS_GFX_BUFFER_HOST_VISIBLE,
    };
    optics_gfx_buffer *cov_buf = nullptr;
    OT_EXPECT(optics_gfx_buffer_create(d, &cov_bdesc, &cov_buf) == OPTICS_GFX_OK);
    optics_gfx_bindless_handle cov_h = OPTICS_GFX_BINDLESS_INVALID;
    sbd.buffer = cov_buf;
    OT_EXPECT(optics_gfx_bindless_register_storage_buffer(d, &sbd, &cov_h) == OPTICS_GFX_OK);
    uint64_t cov_addr = optics_gfx_buf_ref_pack(cov_h, 0u);

    /* 6. Create Compute Pipeline from the embedded SPIR-V. */
    optics_gfx_compute_pipeline_desc pdesc = {
        .type = OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC,
        .spirv = (const uint32_t *)canvas_tile_raster_comp_spv,
        .spirv_word_count = sizeof(canvas_tile_raster_comp_spv) / sizeof(uint32_t),
        .push_constant_bytes = sizeof(canvas_tile_raster_push),
    };
    optics_gfx_compute_pipeline *pipe = nullptr;
    OT_EXPECT(optics_gfx_compute_pipeline_create(d, &pdesc, &pipe) == OPTICS_GFX_OK);
    OT_EXPECT(pipe != nullptr);
    if (!pipe)
        goto cleanup;

    /* 7. Dispatch on the hardware GPU */
    VkCommandPool pool = VK_NULL_HANDLE;
    {
        VkCommandPoolCreateInfo pci = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .queueFamilyIndex = qfam,
            .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
        };
        vkCreateCommandPool(vk, &pci, nullptr, &pool);
    }
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    {
        VkCommandBufferAllocateInfo cbai = {
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = pool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1,
        };
        vkAllocateCommandBuffers(vk, &cbai, &cmd);
    }
    VkCommandBufferBeginInfo cbbi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    vkBeginCommandBuffer(cmd, &cbbi);

    canvas_tile_raster_push pc = {
        .segs = seg_addr,
        .tiles = tile_addr,
        .row_backdrops = bd_addr,
        .indices = idx_addr,
        .cov_data = cov_addr,
        .tiles_x = tx,
        .tiles_y = ty,
        .width = W,
        .height = H,
        .fill_rule = 0u,
        .ox = 0.0f,
        .oy = 0.0f,
    };

    optics_gfx_compute_dispatch(&(optics_gfx_compute_dispatch_opts){.cmd = cmd,
                                                                    .pipeline = pipe,
                                                                    .push_constants = &pc,
                                                                    .push_bytes = sizeof(pc),
                                                                    .group_x = tx,
                                                                    .group_y = ty,
                                                                    .group_z = 1});

    /* Barrier: compute write -> host read */
    VkMemoryBarrier2 mb = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
        .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT,
    };
    VkDependencyInfo di = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1,
        .pMemoryBarriers = &mb,
    };
    vkCmdPipelineBarrier2(cmd, &di);
    vkEndCommandBuffer(cmd);

    VkCommandBufferSubmitInfo cbsi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
        .commandBuffer = cmd,
    };
    VkSubmitInfo2 si = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .commandBufferInfoCount = 1,
        .pCommandBufferInfos = &cbsi,
    };
    VkFence fence = VK_NULL_HANDLE;
    VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    vkCreateFence(vk, &fci, nullptr, &fence);
    vkQueueSubmit2(queue, 1, &si, fence);
    vkWaitForFences(vk, 1, &fence, VK_TRUE, UINT64_MAX);
    vkDestroyFence(vk, fence, nullptr);
    vkDestroyCommandPool(vk, pool, nullptr);

    /* 8. Read back GPU compute coverage */
    const float *gpu_cov = (const float *)optics_gfx_buffer_mapped(cov_buf);
    OT_EXPECT(gpu_cov != nullptr);

    int gpu_levels = count_distinct_levels(gpu_cov, W, H);
    fprintf(stderr,
            "  Real-driver GPU Tile-Compute coverage: %d distinct levels along oblique edge\n",
            gpu_levels);

    /* CONTRACT ASSERTION: Must exceed the 16-level ceiling on actual hardware */
    OT_EXPECT(gpu_levels > 16);
    OT_EXPECT(gpu_levels >= 50);

cleanup:
    if (pipe)
        optics_gfx_compute_pipeline_release(pipe);
    optics_gfx_bindless_release(d, seg_h);
    optics_gfx_bindless_release(d, tile_h);
    optics_gfx_bindless_release(d, bd_h);
    optics_gfx_bindless_release(d, idx_h);
    optics_gfx_bindless_release(d, cov_h);
    if (seg_buf)
        optics_gfx_buffer_release(seg_buf);
    if (tile_buf)
        optics_gfx_buffer_release(tile_buf);
    if (bd_buf)
        optics_gfx_buffer_release(bd_buf);
    if (idx_buf)
        optics_gfx_buffer_release(idx_buf);
    if (cov_buf)
        optics_gfx_buffer_release(cov_buf);
    free(tiles);
    free(row_bd);
    free(indices);
    optics_gfx_device_release(d);
    return OT_REPORT();
}
