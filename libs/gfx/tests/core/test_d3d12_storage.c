#include "warp_removal.h"
#include <optics/gfx.h>
#include <stdlib.h>

static const uint8_t code[] = {
#embed "storage_test.dxil"
};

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
    optics_gfx_device_desc d = OPTICS_GFX_DEVICE_DESC_INIT;
    d.headless = true;
    d.allocator = (optics_gfx_allocator){count_alloc, count_free, &live};
    optics_gfx_device *device = nullptr;
    OT_REQUIRE(optics_gfx_device_create(&d, &device) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_storage_kernel_supported(device, OPTICS_GFX_KERNEL_DXIL));
    optics_gfx_storage_kernel_desc desc = OPTICS_GFX_STORAGE_KERNEL_DESC_INIT;
    desc.code = code;
    desc.code_bytes = sizeof code;
    desc.format = OPTICS_GFX_KERNEL_DXIL;
    desc.word_count = 12;
    optics_gfx_storage_kernel *kernel = nullptr;
    OT_REQUIRE(optics_gfx_storage_kernel_create(device, &desc, &kernel) == OPTICS_GFX_OK);
    OT_EXPECT(live > 0);

    uint32_t words[12] = {11};
    optics_gfx_storage_dispatch_opts opts = OPTICS_GFX_STORAGE_DISPATCH_OPTS_INIT;
    opts.words = words;
    opts.word_count = 11;
    opts.groups[0] = 2;
    opts.groups[1] = opts.groups[2] = 1;
    OT_EXPECT(optics_gfx_storage_kernel_dispatch(kernel, &opts) ==
              OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    opts.word_count = 12;
    opts.groups[0] = 65536;
    OT_EXPECT(optics_gfx_storage_kernel_dispatch(kernel, &opts) == OPTICS_GFX_ERROR_OUT_OF_RANGE);
    opts.groups[0] = 0;
    OT_EXPECT(optics_gfx_storage_kernel_dispatch(kernel, &opts) == OPTICS_GFX_ERROR_OUT_OF_RANGE);
    OT_EXPECT(words[0] == 11);

    opts.groups[0] = 2;
    for (uint32_t round = 1; round <= 3; ++round) {
        for (uint32_t i = 1; i <= 11; ++i)
            words[i] = round + i;
        OT_REQUIRE(optics_gfx_storage_kernel_dispatch(kernel, &opts) == OPTICS_GFX_OK);
        OT_EXPECT(words[0] == 11);
        for (uint32_t i = 1; i <= 11; ++i)
            OT_EXPECT(words[i] == 3 * (round + i) + i - 1);
    }
    /* A lost device must reject new work without changing caller storage. */
    remove_test_warp_device();
    uint32_t previous[12];
    memcpy(previous, words, sizeof words);
    OT_EXPECT(!optics_gfx_storage_kernel_supported(device, OPTICS_GFX_KERNEL_DXIL));
    optics_gfx_storage_kernel *another = nullptr;
    OT_EXPECT(optics_gfx_storage_kernel_create(device, &desc, &another) ==
              OPTICS_GFX_ERROR_DEVICE_LOST);
    OT_EXPECT(!another);
    optics_gfx_device_release(device);
    /* The kernel must retain the device even on the error path. */
    OT_EXPECT(optics_gfx_storage_kernel_dispatch(kernel, &opts) == OPTICS_GFX_ERROR_DEVICE_LOST);
    OT_EXPECT_MEM_EQ(words, previous, sizeof words);
    optics_gfx_storage_kernel_release(kernel);
    OT_EXPECT(live == 0);
    return OT_REPORT();
}
