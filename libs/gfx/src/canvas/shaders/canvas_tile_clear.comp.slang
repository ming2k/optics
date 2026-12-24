/* One group per 256-byte block of tile headers and row backdrops. */
#define OPTICS_GFX_BUFFER_WRITES 1
#include "optics_gfx_bindless.slang"

struct TileClearPush {
    OpticsBufRef words;
};

[[vk::push_constant]]
TileClearPush pc;

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint32_t index : SV_DispatchThreadID) {
    optics_gfx_buf_store_u32(pc.words, index * 4u, 0u);
}
