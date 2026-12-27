#include "gfx_test.h"
#include "optics_test.h"

#include <string.h>

int main(void) {
    optics_gfx_device_limits limits = {.max_image_dimension1d = 1, .timestamp_valid_bits = 1};
    OT_EXPECT(optics_gfx_device_get_limits(nullptr, &limits) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    OT_EXPECT(limits.max_image_dimension1d == 0 && limits.timestamp_valid_bits == 0);
    optics_gfx_device *d = optics_gfx_test_make_headless_device();
    if (!d)
        OT_SKIP("no native GPU");
    OT_REQUIRE(optics_gfx_device_get_limits(d, &limits) == OPTICS_GFX_OK);
    OT_EXPECT(limits.max_frames_in_flight == 1);
    const uint32_t pattern = 0x12345678u;
    optics_gfx_buffer_desc bd = OPTICS_GFX_BUFFER_DESC_INIT;
    bd.size = sizeof pattern;
    bd.initial_data = &pattern;
    bd.location = OPTICS_GFX_BUFFER_HOST_VISIBLE;
    bd.usage = OPTICS_GFX_BUFFER_USAGE_UNIFORM;
    optics_gfx_buffer *b = nullptr;
    OT_REQUIRE(optics_gfx_buffer_create(d, &bd, &b) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_buffer_mapped(b) != nullptr);
    OT_EXPECT(memcmp(optics_gfx_buffer_mapped(b), &pattern, sizeof pattern) == 0);
    optics_gfx_buffer_release(b);
    optics_gfx_readback *saved = nullptr;
    optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
    sd.width = 67;
    sd.height = 33;
    optics_gfx_surface *s = nullptr;
    OT_REQUIRE(optics_gfx_surface_create(d, &sd, &s) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_surface_last_slot(s) == UINT32_MAX);
    OT_REQUIRE(optics_gfx_surface_prepare_readback_region(s, 39, 26) == OPTICS_GFX_OK);
    optics_gfx_canvas_desc cd = OPTICS_GFX_CANVAS_DESC_INIT;
    cd.surface = s;
    optics_gfx_canvas *c = nullptr;
    OT_REQUIRE(optics_gfx_canvas_create(&cd, &c) == OPTICS_GFX_OK);
    for (unsigned i = 0; i < 3; i++) {
        if (i == 1)
            OT_REQUIRE(optics_gfx_surface_resize(s, 71, 37) == OPTICS_GFX_OK);
        optics_gfx_frame *f = nullptr;
        OT_REQUIRE(optics_gfx_surface_begin_frame(s, nullptr, &f) == OPTICS_GFX_OK);
        optics_gfx_transient t = {};
        OT_REQUIRE(optics_gfx_frame_alloc_transient(
                       f, &(optics_gfx_frame_alloc_transient_opts){
                              .bytes = 257, .alignment = 256, .out = &t}) == OPTICS_GFX_OK);
        OT_EXPECT(t.cpu && t.gpu_address && t.size == 257 && !(t.offset % 256));
        optics_gfx_color clear = optics_gfx_color_rgba(3, 7, 211, 255);
        optics_gfx_canvas_pass_desc pass = {
            .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC, .frame = f, .clear_color = &clear};
        OT_REQUIRE(optics_gfx_canvas_begin(c, &pass) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_submit(f) == OPTICS_GFX_ERROR_INVALID_STATE);
        optics_gfx_canvas_fill_rect_color(c, (optics_gfx_rect){11, 9, 19, 17},
                                          optics_gfx_color_rgba(241, 17, 33, 255));
        OT_REQUIRE(optics_gfx_canvas_end(c) == OPTICS_GFX_OK);
        optics_gfx_readback_region r = {7, 5, 39, 26};
        OT_REQUIRE(optics_gfx_frame_request_readback_region(f, &r) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_frame_submit(f) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_frame_present(f) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_present(f) == OPTICS_GFX_ERROR_INVALID_STATE);
        uint8_t pixels[39 * 26 * 4];
        OT_REQUIRE(optics_gfx_surface_read_pixels(s, pixels, sizeof pixels) == OPTICS_GFX_OK);
        if (i == 0)
            OT_REQUIRE(optics_gfx_surface_take_readback(s, &saved) == OPTICS_GFX_OK);
        const uint8_t bg[] = {3, 7, 211, 255}, fg[] = {241, 17, 33, 255};
        for (unsigned y = 0; y < 26; y++)
            for (unsigned x = 0; x < 39; x++) {
                bool inside = x >= 4 && x < 23 && y >= 4 && y < 21;
                OT_REQUIRE(memcmp(pixels + 4 * (y * 39 + x), inside ? fg : bg, 4) == 0);
            }
    }
    optics_gfx_canvas_release(c);
    optics_gfx_surface_release(s);
    optics_gfx_device_release(d);
    optics_gfx_readback_region region = {};
    optics_gfx_readback_get_region(saved, &region);
    OT_EXPECT(region.x == 7 && region.y == 5 && region.width == 39 && region.height == 26);
    uint8_t bytes[39 * 26 * 4];
    OT_REQUIRE(optics_gfx_readback_read_pixels(saved, bytes, sizeof bytes) == OPTICS_GFX_OK);
    OT_EXPECT(memcmp(bytes, (uint8_t[]){3, 7, 211, 255}, 4) == 0);
    optics_gfx_readback_release(saved);
    return OT_REPORT();
}
