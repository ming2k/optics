/*
 * optics_gfx_graphics_pipeline lifecycle. Builds a real pipeline against
 * the embedded test triangle shaders, exercises retain/release, and
 * covers the rejection paths. Skips if no Vulkan device.
 */
#include "depth_formats.h"
#include "gfx_test.h"
#include "optics_test.h"
#include <optics/gfx.h>
#include <optics/gfx/vulkan.h>

#include <stdalign.h>

alignas(uint32_t) static const unsigned char triangle_vert_spv[] = {
#embed "triangle.vert.spv"
};
alignas(uint32_t) static const unsigned char triangle_frag_spv[] = {
#embed "triangle.frag.spv"
};
alignas(uint32_t) static const unsigned char triangle_attr_vert_spv[] = {
#embed "triangle_attr.vert.spv"
};
alignas(uint32_t) static const unsigned char triangle_attr4_vert_spv[] = {
#embed "triangle_attr4.vert.spv"
};

static optics_gfx_graphics_pipeline_desc base_desc(void) {
    optics_gfx_graphics_pipeline_desc desc = OPTICS_GFX_GRAPHICS_PIPELINE_DESC_INIT;
    desc.vertex_spirv = (const uint32_t *)triangle_vert_spv;
    desc.vertex_spirv_word_count = sizeof(triangle_vert_spv) / sizeof(uint32_t);
    desc.fragment_spirv = (const uint32_t *)triangle_frag_spv;
    desc.fragment_spirv_word_count = sizeof(triangle_frag_spv) / sizeof(uint32_t);
    desc.topology = OPTICS_GFX_TOPOLOGY_TRIANGLE_LIST;
    desc.cull = OPTICS_GFX_CULL_NONE;
    desc.blend = OPTICS_GFX_BLEND_PRESET_NONE;
    desc.depth = OPTICS_GFX_DEPTH_NONE;
    desc.color_format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
    desc.depth_format = OPTICS_GFX_FORMAT_UNDEFINED;
    return desc;
}

int main(void) {
    /* --- NULL rejection without a device --- */
    {
        optics_gfx_graphics_pipeline *p = nullptr;
        OT_EXPECT(optics_gfx_graphics_pipeline_create(nullptr, nullptr, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    }

    optics_gfx_device *d = optics_gfx_test_make_headless_device();
    if (!d) {
        fprintf(stderr, "test_graphics_pipeline: no Vulkan device; skipping\n");
        OT_SKIP("no Vulkan device");
    }

    /* --- happy path --- */
    {
        optics_gfx_graphics_pipeline_desc desc = base_desc();
        optics_gfx_graphics_pipeline *p = nullptr;
        OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &desc, &p) == OPTICS_GFX_OK);
        OT_EXPECT(p != nullptr);
        OT_EXPECT(optics_gfx_graphics_pipeline_vk_pipeline(p) != VK_NULL_HANDLE);
        OT_EXPECT(optics_gfx_graphics_pipeline_vk_layout(p) != VK_NULL_HANDLE);

        OT_EXPECT(optics_gfx_graphics_pipeline_retain(p) == p);
        optics_gfx_graphics_pipeline_release(p); /* drop the retain */
        optics_gfx_graphics_pipeline_release(p); /* final */
    }

    /* --- blend presets cover the same shader without re-error --- */
    {
        for (uint32_t bp = OPTICS_GFX_BLEND_PRESET_NONE; bp <= OPTICS_GFX_BLEND_PRESET_ADDITIVE;
             ++bp) {
            optics_gfx_graphics_pipeline_desc desc = base_desc();
            desc.blend = (optics_gfx_blend_preset)bp;
            optics_gfx_graphics_pipeline *p = nullptr;
            OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &desc, &p) == OPTICS_GFX_OK);
            optics_gfx_graphics_pipeline_release(p);
        }
    }

    /* A BGRA swapchain may be absent, or support rendering without blending. */
    {
        VkFormatProperties props;
        vkGetPhysicalDeviceFormatProperties(optics_gfx_device_vk_physical_device(d),
                                            VK_FORMAT_B8G8R8A8_UNORM, &props);
        const VkFormatFeatureFlags features =
            props.optimalTilingFeatures | props.linearTilingFeatures;
        optics_gfx_graphics_pipeline_desc desc = base_desc();
        desc.color_format = OPTICS_GFX_FORMAT_BGRA8_UNORM;
        for (uint32_t bp = OPTICS_GFX_BLEND_PRESET_NONE; bp <= OPTICS_GFX_BLEND_PRESET_ADDITIVE;
             ++bp) {
            desc.blend = (optics_gfx_blend_preset)bp;
            const bool supported = (features & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) &&
                                   (bp == OPTICS_GFX_BLEND_PRESET_NONE ||
                                    (features & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT));
            optics_gfx_graphics_pipeline *p = nullptr;
            OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &desc, &p) ==
                      (supported ? OPTICS_GFX_OK : OPTICS_GFX_ERROR_UNSUPPORTED));
            OT_EXPECT((p != nullptr) == supported);
            optics_gfx_graphics_pipeline_release(p);
        }
    }

    /* Pipelines can accept views of either tiling. D32 alone is optional. */
    for (size_t i = 0; i < sizeof depth_formats / sizeof *depth_formats; ++i) {
        VkFormatProperties props;
        vkGetPhysicalDeviceFormatProperties(optics_gfx_device_vk_physical_device(d),
                                            depth_formats[i].vk, &props);
        const bool supported = ((props.optimalTilingFeatures | props.linearTilingFeatures) &
                                VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0;
        const optics_gfx_result expected = supported ? OPTICS_GFX_OK : OPTICS_GFX_ERROR_UNSUPPORTED;
        optics_gfx_graphics_pipeline_desc desc = base_desc();
        desc.depth = OPTICS_GFX_DEPTH_TEST_AND_WRITE;
        desc.depth_format = depth_formats[i].gfx;
        optics_gfx_graphics_pipeline *p = nullptr;
        OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &desc, &p) == expected);
        OT_EXPECT((p != nullptr) == supported);
        optics_gfx_graphics_pipeline_release(p);

        desc.depth = OPTICS_GFX_DEPTH_TEST_READONLY;
        p = nullptr;
        OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &desc, &p) == expected);
        OT_EXPECT((p != nullptr) == supported);
        optics_gfx_graphics_pipeline_release(p);
    }

    /* --- vertex binding --- */
    {
        optics_gfx_vertex_attribute attr = {
            .location = 0,
            .format = OPTICS_GFX_FORMAT_RG32_SFLOAT,
            .offset = 0,
        };
        optics_gfx_vertex_binding binding = {
            .stride = 2 * sizeof(float),
            .attribute_count = 1,
            .attributes = &attr,
        };
        optics_gfx_graphics_pipeline_desc desc = base_desc();
        desc.vertex_spirv = (const uint32_t *)triangle_attr_vert_spv;
        desc.vertex_spirv_word_count = sizeof(triangle_attr_vert_spv) / sizeof(uint32_t);
        desc.vertex_binding = &binding;
        optics_gfx_graphics_pipeline *p = nullptr;
        OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &desc, &p) == OPTICS_GFX_OK);
        optics_gfx_graphics_pipeline_release(p);
    }

    /* --- packed four-component format matches a float4 input --- */
    {
        optics_gfx_vertex_attribute attr = {
            .location = 0,
            .format = OPTICS_GFX_FORMAT_RGBA8_UNORM,
            .offset = 0,
        };
        optics_gfx_vertex_binding binding = {
            .stride = 4,
            .attribute_count = 1,
            .attributes = &attr,
        };
        optics_gfx_graphics_pipeline_desc desc = base_desc();
        desc.vertex_spirv = (const uint32_t *)triangle_attr4_vert_spv;
        desc.vertex_spirv_word_count = sizeof(triangle_attr4_vert_spv) / sizeof(uint32_t);
        desc.vertex_binding = &binding;
        optics_gfx_graphics_pipeline *p = nullptr;
        OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &desc, &p) == OPTICS_GFX_OK);
        optics_gfx_graphics_pipeline_release(p);
    }

    /* --- wrong sType / non-null next --- */
    {
        optics_gfx_graphics_pipeline_desc desc = base_desc();
        desc.type = OPTICS_GFX_TYPE_UNKNOWN;
        optics_gfx_graphics_pipeline *p = nullptr;
        OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);

        desc = base_desc();
        desc.next = &desc;
        OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    }

    /* --- missing / invalid shaders rejected --- */
    {
        optics_gfx_graphics_pipeline_desc desc = base_desc();
        desc.vertex_spirv = nullptr;
        optics_gfx_graphics_pipeline *p = nullptr;
        OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);

        desc = base_desc();
        desc.fragment_spirv = nullptr;
        OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);

        static const uint32_t bad_magic[5] = {0u, 0u, 0u, 0u, 0u};
        desc = base_desc();
        desc.fragment_spirv = bad_magic;
        desc.fragment_spirv_word_count = 5;
        OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);

        desc = base_desc();
        desc.vertex_spirv = (const uint32_t *)(const void *)((const char *)triangle_vert_spv + 1);
        OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    }

    /* --- push constant budget and word alignment --- */
    {
        optics_gfx_graphics_pipeline_desc desc = base_desc();
        desc.push_constant_bytes = OPTICS_GFX_PUSH_CONSTANT_BYTES + 4u;
        optics_gfx_graphics_pipeline *p = nullptr;
        OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        desc.push_constant_bytes = 3;
        OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(p == nullptr);
    }

    /* --- missing colour format and invalid depth mode rejected --- */
    {
        optics_gfx_graphics_pipeline_desc desc = base_desc();
        desc.color_format = OPTICS_GFX_FORMAT_UNDEFINED;
        optics_gfx_graphics_pipeline *p = nullptr;
        OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);

        desc = base_desc();
        desc.depth = (optics_gfx_depth_test)99u;
        OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        desc = base_desc();
        desc.depth_format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
        OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_UNSUPPORTED);
        desc = base_desc();
        desc.color_format = OPTICS_GFX_FORMAT_D32_SFLOAT;
        OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &desc, &p) ==
                  OPTICS_GFX_ERROR_UNSUPPORTED);
    }

    /* --- NULL accessors / release --- */
    optics_gfx_graphics_pipeline_release(nullptr);
    OT_EXPECT(optics_gfx_graphics_pipeline_vk_pipeline(nullptr) == VK_NULL_HANDLE);
    OT_EXPECT(optics_gfx_graphics_pipeline_vk_layout(nullptr) == VK_NULL_HANDLE);

    optics_gfx_device_release(d);
    return OT_REPORT();
}
