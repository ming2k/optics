/* Exercise swapchain policy and Canvas pre-rotation without a display or ICD. */
#include "../../src/canvas/internal.h"
#include "../../src/vulkan/surface/wsi.h"
#include "optics_test.h"
#include <optics/gfx/canvas_helpers.h>

/* An Android window can be replaced while a two-call enumeration runs. */
static unsigned format_reads;
static VkResult next_result;
static bool empty_result;

static VKAPI_ATTR VkResult VKAPI_CALL query_formats(VkPhysicalDevice gpu, VkSurfaceKHR surface,
                                                    uint32_t *count, VkSurfaceFormatKHR *items) {
    if (!items) {
        *count = format_reads ? 2u : 1u;
        return VK_SUCCESS;
    }
    ++format_reads;
    if (*count < 2)
        return VK_INCOMPLETE;
    if (empty_result) {
        *count = 0;
        return VK_SUCCESS;
    }
    items[0] = (VkSurfaceFormatKHR){VK_FORMAT_R8G8B8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    items[1] = (VkSurfaceFormatKHR){VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    return next_result;
}

static void test_surface_formats(void) {
    const VkColorSpaceKHR srgb = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    const VkFormat preferred[] = {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM,
                                  VK_FORMAT_UNDEFINED};
    wsi_formats formats;
    next_result = VK_SUCCESS;
    format_reads = 0;
    OT_REQUIRE(wsi_query_formats(query_formats, VK_NULL_HANDLE, VK_NULL_HANDLE, &formats) ==
               OPTICS_GFX_OK);
    OT_REQUIRE(format_reads == 2 && formats.count == 2 && formats.items);
    OT_EXPECT(wsi_find_format(&formats, srgb, preferred) == &formats.items[1]);
    formats.count = 1;
    OT_EXPECT(wsi_find_format(&formats, srgb, preferred) == &formats.items[0]);
    free(formats.items);

    format_reads = 0;
    next_result = VK_ERROR_SURFACE_LOST_KHR;
    OT_EXPECT(wsi_query_formats(query_formats, VK_NULL_HANDLE, VK_NULL_HANDLE, &formats) ==
              OPTICS_GFX_ERROR_NATIVE_SURFACE_LOST);
    OT_EXPECT(format_reads == 2 && !formats.count && !formats.items);
    format_reads = 0;
    next_result = VK_INCOMPLETE;
    OT_EXPECT(wsi_query_formats(query_formats, VK_NULL_HANDLE, VK_NULL_HANDLE, &formats) ==
              OPTICS_GFX_ERROR_BACKEND_FAILURE);
    OT_EXPECT(format_reads == 3 && !formats.count && !formats.items);
    format_reads = 0;
    empty_result = true;
    OT_EXPECT(wsi_query_formats(query_formats, VK_NULL_HANDLE, VK_NULL_HANDLE, &formats) ==
              OPTICS_GFX_ERROR_UNSUPPORTED);
    OT_EXPECT(format_reads == 2 && !formats.count && !formats.items);

    VkSurfaceFormatKHR offered[] = {
        {VK_FORMAT_R5G6B5_UNORM_PACK16, srgb},
        {VK_FORMAT_A2B10G10R10_UNORM_PACK32, VK_COLOR_SPACE_HDR10_ST2084_EXT},
        {VK_FORMAT_B8G8R8A8_SRGB, srgb},
    };
    formats = (wsi_formats){.items = offered, .count = 3};
    OT_EXPECT(wsi_find_format(&formats, srgb, preferred) == &offered[2]);
    formats.count = 2;
    OT_EXPECT(wsi_find_format(&formats, srgb, preferred) == nullptr);
    OT_EXPECT(wsi_find_format(&formats, srgb, nullptr) == &offered[1]);
    formats.count = 1;
    OT_EXPECT(wsi_find_format(&formats, srgb, nullptr) == nullptr);
}

static void test_renegotiation(void) {
    OT_EXPECT(wsi_result(VK_SUCCESS) == OPTICS_GFX_OK);
    OT_EXPECT(wsi_result(VK_SUBOPTIMAL_KHR) == OPTICS_GFX_OK);
    OT_EXPECT(wsi_result(VK_ERROR_OUT_OF_DATE_KHR) == OPTICS_GFX_ERROR_SURFACE_LOST);
    OT_EXPECT(wsi_result(VK_ERROR_SURFACE_LOST_KHR) == OPTICS_GFX_ERROR_NATIVE_SURFACE_LOST);
    OT_EXPECT(wsi_result(VK_ERROR_DEVICE_LOST) == OPTICS_GFX_ERROR_DEVICE_LOST);
    OT_EXPECT(wsi_result(VK_ERROR_OUT_OF_HOST_MEMORY) == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
    OT_EXPECT(wsi_result(VK_ERROR_OUT_OF_DEVICE_MEMORY) == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
    OT_EXPECT(wsi_result(VK_ERROR_INITIALIZATION_FAILED) == OPTICS_GFX_ERROR_BACKEND_FAILURE);
    OT_EXPECT_STR_EQ(optics_gfx_result_string(OPTICS_GFX_ERROR_NATIVE_SURFACE_LOST),
                     "OPTICS_GFX_ERROR_NATIVE_SURFACE_LOST");

    const VkPresentModeKHR modes[] = {VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR,
                                      VK_PRESENT_MODE_MAILBOX_KHR};
    OT_EXPECT(wsi_present_mode(modes, 1) == VK_PRESENT_MODE_FIFO_KHR);
    OT_EXPECT(wsi_present_mode(modes, 2) == VK_PRESENT_MODE_IMMEDIATE_KHR);
    OT_EXPECT(wsi_present_mode(modes, 3) == VK_PRESENT_MODE_MAILBOX_KHR);
    OT_EXPECT(wsi_composite_alpha(VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR) ==
              VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR);
    OT_EXPECT(wsi_composite_alpha(VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) ==
              VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR);
    OT_EXPECT(wsi_composite_alpha(VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR |
                                  VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR) ==
              VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR);

    VkSurfaceCapabilitiesKHR caps = {
        .currentExtent = {1920, 1080},
        .currentTransform = VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR,
    };
    const VkExtent2D buffer = wsi_extent(&caps, (VkExtent2D){});
    OT_EXPECT(buffer.width == 1080 && buffer.height == 1920);
    OT_EXPECT(!wsi_geometry_changed(&caps, VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR, buffer));
    caps.currentTransform = VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR;
    OT_EXPECT(wsi_geometry_changed(&caps, VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR, buffer));
    OT_EXPECT(!wsi_geometry_changed(&caps, VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR, buffer));
    caps.currentExtent.width = 1280;
    OT_EXPECT(wsi_geometry_changed(&caps, caps.currentTransform, buffer));
    caps.currentExtent = (VkExtent2D){};
    const VkExtent2D minimized = wsi_extent(&caps, buffer);
    OT_EXPECT(minimized.width == 0 && minimized.height == 0);
    OT_EXPECT(wsi_geometry_changed(&caps, caps.currentTransform, buffer));

    caps = (VkSurfaceCapabilitiesKHR){
        .currentExtent = {UINT32_MAX, UINT32_MAX},
        .minImageExtent = {1, 1},
        .maxImageExtent = {1024, 4096},
        .currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
    };
    const VkExtent2D desktop = wsi_extent(&caps, (VkExtent2D){2048, 0});
    OT_EXPECT(desktop.width == 1024 && desktop.height == 1);
    OT_EXPECT(!wsi_geometry_changed(&caps, caps.currentTransform, desktop));
    caps.maxImageExtent.width = 640;
    OT_EXPECT(wsi_geometry_changed(&caps, caps.currentTransform, desktop));

    caps.minImageCount = 2;
    OT_EXPECT(wsi_image_count(&caps, 1) == 3);
    OT_EXPECT(wsi_image_count(&caps, 3) == 4);
    caps.maxImageCount = 2;
    OT_EXPECT(wsi_image_count(&caps, 3) == 2);
    caps.maxImageCount = 0;
    caps.minImageCount = UINT32_MAX;
    OT_EXPECT(wsi_image_count(&caps, 2) == UINT32_MAX);

    const VkImageUsageFlags color = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    const VkImageUsageFlags copy = color | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    const VkImageUsageFlags direct = color | VK_IMAGE_USAGE_SAMPLED_BIT;
    OT_EXPECT(!wsi_usage(color));
    OT_EXPECT(!wsi_usage(VK_IMAGE_USAGE_TRANSFER_DST_BIT));
    OT_EXPECT(wsi_usage(copy) == copy);
    OT_EXPECT(wsi_usage(direct) == direct);
    OT_EXPECT(wsi_usage(copy | direct | VK_IMAGE_USAGE_STORAGE_BIT) == (copy | direct));
    OT_EXPECT(wsi_usage(direct | VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ==
              (direct | VK_IMAGE_USAGE_TRANSFER_SRC_BIT));
}

/* Inject the orientation a Vulkan window supplies into the shared Canvas
 * front end. Read CPU pixels to check the immediate and isolated list paths
 * at 2x, including clipping and a non-square buffer. */
static void test_canvas_rotation(void) {
    optics_gfx_canvas_desc desc = OPTICS_GFX_CANVAS_DESC_INIT;
    desc.backend = OPTICS_GFX_CANVAS_BACKEND_CPU;
    desc.width = 32;
    desc.height = 24;
    desc.scale = 2;
    optics_gfx_canvas *c = nullptr;
    OT_REQUIRE(optics_gfx_canvas_create(&desc, &c) == OPTICS_GFX_OK);

    optics_gfx_encoder *enc = nullptr;
    OT_REQUIRE(optics_gfx_encoder_create(nullptr, &enc) == OPTICS_GFX_OK);
    const optics_gfx_geometry g = optics_gfx_geom_rect((optics_gfx_rect){4, 0, 2, 2});
    const optics_gfx_brush brush = optics_gfx_brush_solid(0xffffffff);
    optics_gfx_encoder_draw_geometry(
        enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &g, .brush = &brush});
    optics_gfx_display_list *list = nullptr;
    OT_REQUIRE(optics_gfx_encoder_finish(enc, &list) == OPTICS_GFX_OK);
    optics_gfx_encoder_destroy(enc);

    const struct {
        VkSurfaceTransformFlagBitsKHR transform;
        optics_gfx_surface_rotation rotation;
        unsigned x, y, list_x, list_y;
    } cases[] = {
        {VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR, OPTICS_GFX_SURFACE_ROTATION_0, 0, 0, 8, 0},
        {VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR, OPTICS_GFX_SURFACE_ROTATION_90, 28, 0, 28, 8},
        {VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR, OPTICS_GFX_SURFACE_ROTATION_180, 28, 20, 20, 20},
        {VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR, OPTICS_GFX_SURFACE_ROTATION_270, 0, 20, 0, 12},
    };
    const optics_gfx_color clear = 0;
    optics_gfx_canvas_pass_desc pass = OPTICS_GFX_CANVAS_PASS_DESC_INIT;
    pass.clear_color = &clear;
    for (unsigned i = 0; i < sizeof cases / sizeof *cases; ++i) {
        c->pass_rotation = wsi_rotation(cases[i].transform);
        OT_EXPECT(c->pass_rotation == cases[i].rotation);
        OT_REQUIRE(optics_gfx_canvas_begin(c, &pass) == OPTICS_GFX_OK);
        optics_gfx_canvas_clip_rect(c, (optics_gfx_rect){0, 0, 2, 2});
        optics_gfx_canvas_fill_rect_color(c, (optics_gfx_rect){0, 0, 5, 5}, 0xffffffff);
        OT_REQUIRE(optics_gfx_canvas_submit_display_list(
                       c, &(optics_gfx_canvas_submit_display_list_opts){.list = list}) ==
                   OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_canvas_end(c) == OPTICS_GFX_OK);
        uint32_t stride = 0;
        const uint8_t *pixels = optics_gfx_canvas_read_pixels(c, nullptr, nullptr, &stride);
        OT_REQUIRE(pixels != nullptr);
        for (unsigned y = 0; y < desc.height; ++y) {
            for (unsigned x = 0; x < desc.width; ++x) {
                const bool direct = x - cases[i].x < 4 && y - cases[i].y < 4;
                const bool replay = x - cases[i].list_x < 4 && y - cases[i].list_y < 4;
                OT_EXPECT(pixels[y * stride + x * 4 + 3] == (direct || replay ? 255 : 0));
            }
        }
    }
    optics_gfx_display_list_release(list);
    optics_gfx_canvas_release(c);
}

int main(void) {
    test_surface_formats();
    test_renegotiation();
    test_canvas_rotation();
    return OT_REPORT();
}
