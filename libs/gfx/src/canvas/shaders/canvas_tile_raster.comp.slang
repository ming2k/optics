/*
 * canvas_tile_raster.comp.slang — Tiled 16x16 analytic coverage compute shader
 * reading pre-binned segment lists and per-pixel-row backdrops (ADR-0116 / ADR-0120).
 */

#define OPTICS_GFX_BUFFER_WRITES 1
#include "canvas_tile_common.slang"

struct PushConstants {
    OpticsBufRef segs;
    OpticsBufRef tiles;
    OpticsBufRef row_backdrops;
    OpticsBufRef indices;
    OpticsBufRef cov_data;
    uint32_t     tiles_x;
    uint32_t     tiles_y;
    uint32_t     width;
    uint32_t     height;
    uint32_t     fill_rule; /* 0 = NonZero, 1 = EvenOdd */
    float        ox;
    float        oy;
};

[[vk::push_constant]]
PushConstants pc;

[shader("compute")]
[numthreads(OPTICS_GFX_TILE_SIZE, OPTICS_GFX_TILE_SIZE, 1)]
void main(uint3 groupID : SV_GroupID, uint3 localID : SV_GroupThreadID) {
    uint32_t tx = groupID.x;
    uint32_t ty = groupID.y;
    if (tx >= pc.tiles_x || ty >= pc.tiles_y)
        return;

    uint32_t gx = tx * OPTICS_GFX_TILE_SIZE + localID.x;
    uint32_t gy = ty * OPTICS_GFX_TILE_SIZE + localID.y;
    if (gx >= pc.width || gy >= pc.height)
        return;

    uint32_t tidx = ty * pc.tiles_x + tx;
    int32_t bd = optics_gfx_buf_load_i32(pc.row_backdrops,
                                         (tidx * OPTICS_GFX_TILE_SIZE + localID.y) * 4u);
    float area = float(bd) / OPTICS_GFX_TILE_BD_SCALE;

    GpuTileHeader td = optics_gfx_buf_load<GpuTileHeader>(pc.tiles, tidx * 16u);
    float2 pixel = float2(pc.ox + float(gx), pc.oy + float(gy));
    for (uint32_t k = 0u; k < td.count; ++k) {
        uint32_t s_idx = optics_gfx_buf_load_u32(pc.indices, (td.offset + k) * 4u);
        GpuSegment s = optics_gfx_buf_load<GpuSegment>(pc.segs, s_idx * 16u);
        optics_gfx_vector_area_segment(pixel, float2(s.x0, s.y0), float2(s.x1, s.y1), area);
    }

    optics_gfx_buf_store<float>(pc.cov_data, (gy * pc.width + gx) * 4u,
                                optics_gfx_vector_area_coverage(area, pc.fill_rule));
}
