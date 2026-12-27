/*
 * canvas_tile_scan.comp.slang — GPU prefix scan for tile offsets and
 * right-to-left per-pixel-row backdrop scan (ADR-0120).
 *
 * Compiled twice via -DFOR_BACKDROP=1:
 *   offsets  : exclusive prefix sum over tile_headers[].count -> .offset
 *   backdrop : inclusive right-to-left suffix scan across each pixel row
 */

#define OPTICS_GFX_BUFFER_WRITES 1
#include "canvas_tile_common.slang"

struct TilePush {
    OpticsBufRef d;
};

[[vk::push_constant]]
TilePush pc;

#ifndef FOR_BACKDROP

groupshared uint32_t s_vals[OPTICS_GFX_TILE_SCAN_WIDTH];
groupshared uint32_t s_carry;

[shader("compute")]
[numthreads(OPTICS_GFX_TILE_SCAN_WIDTH, 1, 1)]
void main(uint32_t tid : SV_GroupThreadID) {
    GpuTileDispatch d = optics_gfx_buf_load<GpuTileDispatch>(pc.d, 0u);
    uint32_t num_tiles = d.tiles_x * d.tiles_y;
    if (tid == 0u)
        s_carry = 0u;
    GroupMemoryBarrierWithGroupSync();

    for (uint32_t base = 0u; base < num_tiles; base += OPTICS_GFX_TILE_SCAN_WIDTH) {
        uint32_t idx = base + tid;
        s_vals[tid] =
            idx < num_tiles ? optics_gfx_buf_load_u32(d.tile_headers, idx * 16u + 4u) : 0u;
        GroupMemoryBarrierWithGroupSync();

        for (uint32_t stride = 1u; stride < OPTICS_GFX_TILE_SCAN_WIDTH; stride <<= 1u) {
            uint32_t add = tid >= stride ? s_vals[tid - stride] : 0u;
            GroupMemoryBarrierWithGroupSync();
            s_vals[tid] += add;
            GroupMemoryBarrierWithGroupSync();
        }

        uint32_t excl = tid > 0u ? s_vals[tid - 1u] : 0u;
        if (idx < num_tiles) {
            optics_gfx_buf_store_u32(d.tile_headers, idx * 16u, s_carry + excl);
            optics_gfx_buf_store_u32(d.tile_headers, idx * 16u + 8u, 0u);
        }
        GroupMemoryBarrierWithGroupSync();
        if (tid == 0u)
            s_carry += s_vals[OPTICS_GFX_TILE_SCAN_WIDTH - 1u];
        GroupMemoryBarrierWithGroupSync();
    }
}

#else

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint32_t row_idx : SV_DispatchThreadID) {
    GpuTileDispatch d = optics_gfx_buf_load<GpuTileDispatch>(pc.d, 0u);
    uint32_t total_rows = d.tiles_y * OPTICS_GFX_TILE_SIZE;
    if (row_idx >= total_rows)
        return;

    uint32_t ty = row_idx >> 4u;
    uint32_t ly = row_idx & 15u;
    int32_t acc = 0;
    for (int tx = int(d.tiles_x) - 1; tx >= 0; --tx) {
        uint32_t slot = (ty * d.tiles_x + uint32_t(tx)) * OPTICS_GFX_TILE_SIZE + ly;
        acc += optics_gfx_buf_load_i32(d.row_backdrops, slot * 4u);
        optics_gfx_buf_store_i32(d.row_backdrops, slot * 4u, acc);
    }
}

#endif
