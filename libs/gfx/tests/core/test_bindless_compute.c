#include <math.h>
#include <optics/gfx.h>
#include <optics_test.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
static const uint8_t shader_code[] = {
#embed "bindless_compute_test.dxil"
};
static const optics_gfx_compute_bytecode_format shader_format = OPTICS_GFX_COMPUTE_BYTECODE_DXIL;
#else
alignas(4) static const uint8_t shader_code[] = {
#embed "bindless_compute_test.spv"
};
static const optics_gfx_compute_bytecode_format shader_format = OPTICS_GFX_COMPUTE_BYTECODE_SPIRV;
#endif

typedef struct probe_push {
    uint32_t pass;
    uint32_t input_h;
    uint32_t lut_h;
    uint32_t sampler_h;
    uint32_t params_h;
    uint32_t mid_h;
    uint32_t out_h;
    uint32_t width;
    uint32_t height;
} probe_push;

static void *count_alloc(size_t bytes, void *user) {
    void *p = malloc(bytes);
    if (p)
        ++*(size_t *)user;
    return p;
}

static void count_free(void *p, void *user) {
    if (p)
        --*(size_t *)user;
    free(p);
}

int main(void) {
    size_t live = 0;
    optics_gfx_device_desc dd = OPTICS_GFX_DEVICE_DESC_INIT;
    dd.headless = true;
    dd.allocator = (optics_gfx_allocator){count_alloc, count_free, &live};
    optics_gfx_device *device = nullptr;
    optics_gfx_result r = optics_gfx_device_create(&dd, &device);
    if (r != OPTICS_GFX_OK) {
        if (getenv("OPTICS_TEST_REQUIRE_GPU"))
            OT_REQUIRE(r == OPTICS_GFX_OK);
        return 77;
    }

    OT_REQUIRE(optics_gfx_compute_pipeline_supported(device, shader_format));

    optics_gfx_bindless_compute_desc pdesc = OPTICS_GFX_BINDLESS_COMPUTE_DESC_INIT;
    pdesc.format = shader_format;
    pdesc.code = shader_code;
    pdesc.code_bytes = sizeof shader_code;
    pdesc.push_constant_bytes = sizeof(probe_push);
    optics_gfx_compute_pipeline *pipe = nullptr;
    OT_REQUIRE(optics_gfx_bindless_compute_create(device, &pdesc, &pipe) == OPTICS_GFX_OK);

    constexpr uint32_t W = 8;
    constexpr uint32_t H = 8;
    uint8_t src_rgba[W * H * 4];
    for (uint32_t i = 0; i < W * H; ++i) {
        src_rgba[i * 4 + 0] = 80;
        src_rgba[i * 4 + 1] = 100;
        src_rgba[i * 4 + 2] = 40;
        src_rgba[i * 4 + 3] = 255;
    }
    optics_gfx_image_desc idesc = OPTICS_GFX_IMAGE_DESC_INIT;
    idesc.width = W;
    idesc.height = H;
    idesc.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
    idesc.usage = OPTICS_GFX_IMAGE_USAGE_SAMPLED;
    idesc.initial_data = src_rgba;
    optics_gfx_image *input_img = nullptr;
    OT_REQUIRE(optics_gfx_image_create(device, &idesc, &input_img) == OPTICS_GFX_OK);

    float lut_rgba[4] = {0.1f, 0.2f, 0.3f, 1.0f};
    optics_gfx_image_desc ldesc = OPTICS_GFX_IMAGE_DESC_INIT;
    ldesc.width = 1;
    ldesc.height = 1;
    ldesc.format = OPTICS_GFX_FORMAT_RGBA32_SFLOAT;
    ldesc.usage = OPTICS_GFX_IMAGE_USAGE_SAMPLED;
    ldesc.initial_data = lut_rgba;
    optics_gfx_image *lut_img = nullptr;
    OT_REQUIRE(optics_gfx_image_create(device, &ldesc, &lut_img) == OPTICS_GFX_OK);

    optics_gfx_image_desc mdesc = OPTICS_GFX_IMAGE_DESC_INIT;
    mdesc.width = W;
    mdesc.height = H;
    mdesc.format = OPTICS_GFX_FORMAT_RGBA16_SFLOAT;
    mdesc.usage = OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE;
    optics_gfx_image *mid_img = nullptr;
    OT_REQUIRE(optics_gfx_image_create(device, &mdesc, &mid_img) == OPTICS_GFX_OK);

    optics_gfx_buffer_desc pbd = OPTICS_GFX_BUFFER_DESC_INIT;
    pbd.size = 16;
    pbd.usage = OPTICS_GFX_BUFFER_USAGE_STORAGE | OPTICS_GFX_BUFFER_USAGE_TRANSFER_SRC |
                OPTICS_GFX_BUFFER_USAGE_TRANSFER_DST;
    pbd.location = OPTICS_GFX_BUFFER_HOST_VISIBLE;
    optics_gfx_buffer *params_buf = nullptr;
    OT_REQUIRE(optics_gfx_buffer_create(device, &pbd, &params_buf) == OPTICS_GFX_OK);
    float gain = 1.5f;
    memcpy(optics_gfx_buffer_mapped(params_buf), &gain, sizeof gain);

    optics_gfx_bindless_storage_buffer_desc sb_params =
        OPTICS_GFX_BINDLESS_STORAGE_BUFFER_DESC_INIT;
    sb_params.buffer = params_buf;
    optics_gfx_bindless_handle params_h = OPTICS_GFX_BINDLESS_INVALID;
    OT_REQUIRE(optics_gfx_bindless_register_storage_buffer(device, &sb_params, &params_h) ==
               OPTICS_GFX_OK);

    optics_gfx_buffer_desc gbd = OPTICS_GFX_BUFFER_DESC_INIT;
    gbd.size = W * H * 4;
    gbd.usage = OPTICS_GFX_BUFFER_USAGE_STORAGE | OPTICS_GFX_BUFFER_USAGE_TRANSFER_SRC |
                OPTICS_GFX_BUFFER_USAGE_TRANSFER_DST;
    gbd.location = OPTICS_GFX_BUFFER_GPU_LOCAL;
    optics_gfx_buffer *gpu_out = nullptr;
    OT_REQUIRE(optics_gfx_buffer_create(device, &gbd, &gpu_out) == OPTICS_GFX_OK);

    optics_gfx_bindless_storage_buffer_desc sb_out = OPTICS_GFX_BINDLESS_STORAGE_BUFFER_DESC_INIT;
    sb_out.buffer = gpu_out;
    optics_gfx_bindless_handle out_h = OPTICS_GFX_BINDLESS_INVALID;
    OT_REQUIRE(optics_gfx_bindless_register_storage_buffer(device, &sb_out, &out_h) ==
               OPTICS_GFX_OK);

    optics_gfx_buffer_desc rbd = OPTICS_GFX_BUFFER_DESC_INIT;
    rbd.size = W * H * 4;
    rbd.usage = OPTICS_GFX_BUFFER_USAGE_TRANSFER_DST;
    rbd.location = OPTICS_GFX_BUFFER_HOST_CACHED;
    optics_gfx_buffer *rb_out = nullptr;
    OT_REQUIRE(optics_gfx_buffer_create(device, &rbd, &rb_out) == OPTICS_GFX_OK);

    const optics_gfx_bindless_handle sampler_h = optics_gfx_device_default_sampler_handle(device);
    OT_REQUIRE(sampler_h != OPTICS_GFX_BINDLESS_INVALID);
    OT_REQUIRE(optics_gfx_image_bindless_handle(input_img) != OPTICS_GFX_BINDLESS_INVALID);
    OT_REQUIRE(optics_gfx_image_bindless_handle(lut_img) != OPTICS_GFX_BINDLESS_INVALID);
    OT_REQUIRE(optics_gfx_image_bindless_handle(mid_img) != OPTICS_GFX_BINDLESS_INVALID);
    OT_REQUIRE(optics_gfx_image_bindless_storage_handle(mid_img) != OPTICS_GFX_BINDLESS_INVALID);

    const probe_push p0 = {
        .pass = 0,
        .input_h = optics_gfx_image_bindless_handle(input_img),
        .lut_h = optics_gfx_image_bindless_handle(lut_img),
        .sampler_h = sampler_h,
        .params_h = params_h,
        .mid_h = optics_gfx_image_bindless_storage_handle(mid_img),
        .out_h = out_h,
        .width = W,
        .height = H,
    };
    const probe_push p1 = {
        .pass = 1,
        .input_h = p0.input_h,
        .lut_h = p0.lut_h,
        .sampler_h = sampler_h,
        .params_h = params_h,
        .mid_h = optics_gfx_image_bindless_handle(mid_img),
        .out_h = out_h,
        .width = W,
        .height = H,
    };
    const optics_gfx_bindless_dispatch_opts batch[2] = {
        {.pipeline = pipe, .push_constants = &p0, .push_bytes = sizeof p0, 1, 1, 1},
        {.pipeline = pipe, .push_constants = &p1, .push_bytes = sizeof p1, 1, 1, 1},
    };
    OT_REQUIRE(optics_gfx_bindless_compute_submit(batch, 2) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_buffer_copy_sync(rb_out, gpu_out, W * H * 4) == OPTICS_GFX_OK);

    const uint8_t *px = optics_gfx_buffer_mapped(rb_out);
    OT_REQUIRE(px != nullptr);
    /* Expected: round((80/255 * 1.5 + 0.1) * 255) = 146,
     *           round((100/255 * 1.5 + 0.2) * 255) = 201,
     *           round((40/255 * 1.5 + 0.3) * 255) = 137 */
    for (uint32_t i = 0; i < W * H; ++i) {
        OT_EXPECT(abs((int)px[i * 4 + 0] - 146) <= 2);
        OT_EXPECT(abs((int)px[i * 4 + 1] - 201) <= 2);
        OT_EXPECT(abs((int)px[i * 4 + 2] - 137) <= 2);
        OT_EXPECT(px[i * 4 + 3] == 255);
    }

    optics_gfx_bindless_retire(device, params_h);
    optics_gfx_bindless_retire(device, out_h);
    optics_gfx_buffer_release(rb_out);
    optics_gfx_buffer_release(gpu_out);
    optics_gfx_buffer_release(params_buf);
    optics_gfx_image_release(mid_img);
    optics_gfx_image_release(lut_img);
    optics_gfx_image_release(input_img);
    optics_gfx_bindless_compute_release(pipe);
    optics_gfx_device_release(device);
    OT_EXPECT(live == 0);
    return OT_REPORT();
}
