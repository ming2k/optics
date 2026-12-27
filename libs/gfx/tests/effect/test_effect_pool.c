/* ADR-0205. Check the transient budgets through the public effect API. */
#include "effect_readback.h"
#include <optics/gfx/effect.h>
#include <stdlib.h>

#define DISTINCT_SIZES 40u

typedef struct blur_request {
    optics_gfx_image *src;
    optics_gfx_image *out;
} blur_request;

static void record_blur(VkCommandBuffer cmd, void *user) {
    blur_request *req = user;
    optics_gfx_effect_blur_desc desc = OPTICS_GFX_EFFECT_BLUR_DESC_INIT;
    desc.input = req->src;
    desc.sigma = 1.0f;
    OT_EXPECT(optics_gfx_effect_blur(&(optics_gfx_effect_blur_opts){
                  .cmd = cmd, .desc = &desc, .out = &req->out}) == OPTICS_GFX_OK);
    OT_EXPECT(req->out != nullptr);
}

/* Each RGBA8 image is 12 MiB. After one blur, the shadow can lease its
 * first scratch image but the second would put the pool at 36 MiB.
 * Rolling back only the failed request leaves room for exactly one blur. */
static void record_budget_boundary(VkCommandBuffer cmd, void *user) {
    blur_request first = {.src = user}, second = {.src = user};
    record_blur(cmd, &first);
    optics_gfx_image *out = nullptr;
    optics_gfx_effect_shadow_desc shadow = OPTICS_GFX_EFFECT_SHADOW_DESC_INIT;
    shadow.input = user;
    shadow.blur = 1.0f;
    shadow.alpha = 1.0f;
    OT_EXPECT(optics_gfx_effect_shadow(&(optics_gfx_effect_shadow_opts){
                  .cmd = cmd, .desc = &shadow, .out = &out}) == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
    OT_EXPECT(out == nullptr);
    record_blur(cmd, &second);
    OT_EXPECT(second.out != first.out);

    optics_gfx_effect_blur_desc blur = OPTICS_GFX_EFFECT_BLUR_DESC_INIT;
    blur.input = user;
    blur.sigma = 1.0f;
    OT_EXPECT(optics_gfx_effect_blur(&(optics_gfx_effect_blur_opts){
                  .cmd = cmd, .desc = &blur, .out = &out}) == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
    OT_EXPECT(out == nullptr);
}

/* Build a source image of an arbitrary extent with a soft gradient. */
static optics_gfx_image *make_source(optics_gfx_device *d, uint32_t w, uint32_t h) {
    uint8_t *px = malloc((size_t)w * h * 4u);
    if (!px)
        return nullptr;
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            size_t i = ((size_t)y * w + x) * 4u;
            px[i + 0] = (uint8_t)((x * 255u) / (w ? w : 1u));
            px[i + 1] = (uint8_t)((y * 255u) / (h ? h : 1u));
            px[i + 2] = 128u;
            px[i + 3] = 255u;
        }
    optics_gfx_image *img = nullptr;
    optics_gfx_image_desc desc = OPTICS_GFX_IMAGE_DESC_INIT;
    desc.width = w;
    desc.height = h;
    desc.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
    desc.initial_data = px;
    optics_gfx_result r = optics_gfx_image_create(d, &desc, &img);
    free(px);
    return r == OPTICS_GFX_OK ? img : nullptr;
}

int main(void) {
    optics_gfx_device *d = optics_gfx_test_make_headless_device();
    if (!d) {
        OT_SKIP("no Vulkan device");
    }

    /* Each distinct key occupies at least 1 MiB per pool. Once we pass
     * 32 MiB, each new key requires eviction of an unleased slot. */
    for (uint32_t i = 0; i < DISTINCT_SIZES; ++i) {
        blur_request req = {.src = make_source(d, 512u + i, 512u + i)};
        OT_REQUIRE(req.src != nullptr);
        run_one_shot(d, record_blur, &req);
        optics_gfx_image_release(req.src);
        optics_gfx_effect_reset(d);
    }

    /* Two command buffers must keep distinct outputs until reset,
     * even when the queue is idle between calls. */
    optics_gfx_image *src = make_source(d, 256u, 256u);
    OT_REQUIRE(src != nullptr);
    for (int i = 0; i < 8; ++i) {
        blur_request first = {.src = src}, second = {.src = src};
        run_one_shot(d, record_blur, &first);
        run_one_shot(d, record_blur, &second);
        OT_EXPECT(first.out != second.out);
        optics_gfx_effect_reset(d);
    }
    optics_gfx_image_release(src);

    src = make_source(d, 2048u, 1536u);
    OT_REQUIRE(src != nullptr);
    run_one_shot(d, record_budget_boundary, src);
    optics_gfx_effect_reset(d);
    optics_gfx_effect_reset(d);
    run_one_shot(d, record_budget_boundary, src);
    optics_gfx_effect_reset(d);
    optics_gfx_image_release(src);
    optics_gfx_device_release(d);
    return OT_REPORT();
}
