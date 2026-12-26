/*
 * Compute pipeline descriptor validation contract.
 */
#include "gfx_test.h"
#include "optics_test.h"
#include <optics/gfx.h>
#include <optics/gfx/compute.h>

static const uint32_t fake_spirv[5] = {0x07230203u, 0x00010000u, 0u, 0u, 0u};

int main(void) {
    /* --- null device / null desc / null out --- */
    {
        optics_gfx_compute_pipeline *p = nullptr;
        OT_EXPECT(optics_gfx_compute_pipeline_create(nullptr, nullptr, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(p == nullptr);

        optics_gfx_compute_pipeline_desc desc = OPTICS_GFX_COMPUTE_PIPELINE_DESC_INIT;
        desc.spirv = fake_spirv;
        desc.spirv_word_count = 5;
        OT_EXPECT(optics_gfx_compute_pipeline_create(nullptr, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(p == nullptr);
    }

    optics_gfx_device *d = optics_gfx_test_make_headless_device();
    if (!d)
        OT_SKIP("no Vulkan device");
    {
        optics_gfx_compute_pipeline *p = nullptr;

        /* Wrong type tag / non-null next */
        optics_gfx_compute_pipeline_desc desc = OPTICS_GFX_COMPUTE_PIPELINE_DESC_INIT;
        desc.type = OPTICS_GFX_TYPE_UNKNOWN;
        desc.spirv = fake_spirv;
        desc.spirv_word_count = 5;
        OT_EXPECT(optics_gfx_compute_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);

        desc = (optics_gfx_compute_pipeline_desc)OPTICS_GFX_COMPUTE_PIPELINE_DESC_INIT;
        desc.next = &desc;
        desc.spirv = fake_spirv;
        desc.spirv_word_count = 5;
        OT_EXPECT(optics_gfx_compute_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);

        /* Null / empty / truncated / bad-magic / misaligned SPIR-V */
        desc = (optics_gfx_compute_pipeline_desc)OPTICS_GFX_COMPUTE_PIPELINE_DESC_INIT;
        OT_EXPECT(optics_gfx_compute_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);

        desc.spirv = fake_spirv;
        desc.spirv_word_count = 4;
        OT_EXPECT(optics_gfx_compute_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);

        static const uint32_t not_spirv[5] = {0u, 0u, 0u, 0u, 0u};
        desc.spirv = not_spirv;
        desc.spirv_word_count = 5;
        OT_EXPECT(optics_gfx_compute_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);

        desc.spirv = (const uint32_t *)(const void *)((const char *)fake_spirv + 1);
        desc.spirv_word_count = 5;
        OT_EXPECT(optics_gfx_compute_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);

        desc.spirv = fake_spirv;
        desc.spirv_word_count = SIZE_MAX / sizeof(uint32_t) + 1;
        OT_EXPECT(optics_gfx_compute_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);

        /* Both the size limit and word alignment apply. */
        desc.spirv_word_count = 5;
        desc.push_constant_bytes = OPTICS_GFX_PUSH_CONSTANT_BYTES + 4u;
        OT_EXPECT(optics_gfx_compute_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        desc.push_constant_bytes = 3;
        OT_EXPECT(optics_gfx_compute_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(p == nullptr);

        optics_gfx_device_release(d);
    }

    /* --- release-NULL is a no-op --- */
    optics_gfx_compute_pipeline_release(nullptr);

    /* --- vk accessors on NULL return VK_NULL_HANDLE --- */
    OT_EXPECT(optics_gfx_compute_pipeline_vk_pipeline(nullptr) == VK_NULL_HANDLE);
    OT_EXPECT(optics_gfx_compute_pipeline_vk_layout(nullptr) == VK_NULL_HANDLE);

    return OT_REPORT();
}
