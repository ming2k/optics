/* One group per 256-byte block of tile headers and row backdrops. */
struct TileClearPush {
    uint32_t* words;
};

[[vk::push_constant]]
TileClearPush pc;

[shader("compute")]
[numthreads(64, 1, 1)]
void main(uint32_t index : SV_DispatchThreadID) {
    pc.words[index] = 0;
}
