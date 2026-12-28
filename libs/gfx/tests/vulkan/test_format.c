/*
 * optics_gfx_format ↔ VkFormat round-trip and edge cases.
 */
#include "../../src/canvas/vulkan/renderer.h"
#include "optics_test.h"
#include <optics/gfx.h>
#include <optics/gfx/vulkan.h>

static void test_canvas_output_encoding(void) {
    static const struct {
        VkFormat format;
        optics_gfx_transfer_func destination, shader;
        float levels;
    } cases[] = {
        {VK_FORMAT_R8G8B8A8_SRGB, OPTICS_GFX_TRANSFER_SRGB, OPTICS_GFX_TRANSFER_LINEAR, 0},
        {VK_FORMAT_B8G8R8A8_SRGB, OPTICS_GFX_TRANSFER_SRGB, OPTICS_GFX_TRANSFER_LINEAR, 0},
        {VK_FORMAT_R8G8B8A8_UNORM, OPTICS_GFX_TRANSFER_SRGB, OPTICS_GFX_TRANSFER_SRGB, 255},
        {VK_FORMAT_B8G8R8A8_UNORM, OPTICS_GFX_TRANSFER_SRGB, OPTICS_GFX_TRANSFER_SRGB, 255},
        {VK_FORMAT_A2B10G10R10_UNORM_PACK32, OPTICS_GFX_TRANSFER_PQ, OPTICS_GFX_TRANSFER_PQ, 1023},
        {VK_FORMAT_R16G16B16A16_SFLOAT, OPTICS_GFX_TRANSFER_LINEAR, OPTICS_GFX_TRANSFER_LINEAR, 0},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const optics_gfx_output_push p =
            canvas_vk_output_encoding(cases[i].format, cases[i].destination);
        OT_EXPECT(p.transfer == cases[i].shader);
        OT_EXPECT(p.dither_levels == cases[i].levels);
        OT_EXPECT(((p.flags & OPTICS_GFX_OUTPUT_F_NO_DITHER) != 0) == (cases[i].levels == 0));
    }
}

int main(void) {
    test_canvas_output_encoding();
    /* Every defined optics_gfx_format must round-trip through to_vk → from_vk. */
    static const optics_gfx_format all[] = {
        OPTICS_GFX_FORMAT_UNDEFINED,     OPTICS_GFX_FORMAT_R8_UNORM,
        OPTICS_GFX_FORMAT_RGBA8_UNORM,   OPTICS_GFX_FORMAT_BGRA8_UNORM,
        OPTICS_GFX_FORMAT_RGBA8_SRGB,    OPTICS_GFX_FORMAT_BGRA8_SRGB,
        OPTICS_GFX_FORMAT_RGBA16_SFLOAT, OPTICS_GFX_FORMAT_D32_SFLOAT,
        OPTICS_GFX_FORMAT_D24_UNORM_S8,  OPTICS_GFX_FORMAT_D32_SFLOAT_S8,
        OPTICS_GFX_FORMAT_R32_SFLOAT,    OPTICS_GFX_FORMAT_RG32_SFLOAT,
        OPTICS_GFX_FORMAT_RGB32_SFLOAT,  OPTICS_GFX_FORMAT_RGBA32_SFLOAT,
    };
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); ++i) {
        VkFormat vk = optics_gfx_format_to_vk(all[i]);
        if (all[i] == OPTICS_GFX_FORMAT_UNDEFINED) {
            OT_EXPECT(vk == VK_FORMAT_UNDEFINED);
        } else {
            OT_EXPECT(vk != VK_FORMAT_UNDEFINED);
        }
        OT_EXPECT(optics_gfx_format_from_vk(vk) == all[i]);
    }

    /* Unknown VkFormat → UNDEFINED. R32_UINT is valid Vulkan but
     * deliberately not exposed by optics_gfx_format. */
    OT_EXPECT(optics_gfx_format_from_vk(VK_FORMAT_R32_UINT) == OPTICS_GFX_FORMAT_UNDEFINED);

    /* Out-of-range optics_gfx_format value → UNDEFINED on to_vk. */
    OT_EXPECT(optics_gfx_format_to_vk((optics_gfx_format)999) == VK_FORMAT_UNDEFINED);

    return OT_REPORT();
}
