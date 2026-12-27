/* Measure analytic coverage on an oblique edge (ADR-0119). Keep the
 * green channel constant across gradient stops so only coverage can
 * contribute new green levels against the black background. */
#include "gfx_test.h"
#include "optics_test.h"

#include <optics/gfx.h>
#include <optics/gfx/canvas.h>
#include <optics/gfx/canvas_cpu.h>
#include <optics/gfx/canvas_helpers.h>

#define W 128u
#define H 128u

/* An oblique edge crosses many distinct sub-pixel phases. */
static void draw_oblique(optics_gfx_canvas *c, optics_gfx_arena *arena,
                         const optics_gfx_brush *brush) {
    optics_gfx_path *p = nullptr;
    OT_REQUIRE(optics_gfx_path_create(&p, arena) == OPTICS_GFX_OK);
    optics_gfx_path_move_to(p, 0.0f, 6.0f);
    optics_gfx_path_line_to(p, 127.0f, 21.0f);
    optics_gfx_path_line_to(p, 127.0f, 127.0f);
    optics_gfx_path_line_to(p, 0.0f, 127.0f);
    optics_gfx_path_close(p);
    optics_gfx_canvas_fill_path(c, p, OPTICS_GFX_FILL_NON_ZERO, brush);
}

/* Distinct green values in the vertical band that contains the slanted edge. */
static int count_levels(const uint8_t *px, uint32_t stride, uint32_t w, uint32_t h) {
    bool seen[256] = {};
    for (uint32_t y = 8; y < 30 && y < h; ++y)
        for (uint32_t x = 0; x < w; ++x)
            seen[px[(size_t)y * stride + x * 4 + 1]] = true; /* green */
    int n = 0;
    for (int i = 0; i < 256; ++i)
        n += seen[i];
    return n;
}

int main(void) {
    optics_gfx_arena arena;
    OT_REQUIRE(optics_gfx_arena_init(&arena, 64 * 1024, nullptr) == OPTICS_GFX_OK);
    const optics_gfx_color clear = optics_gfx_color_rgba(0, 0, 0, 255);
    const optics_gfx_gradient_stop stops[] = {
        {0.0f, optics_gfx_color_rgba(0, 255, 40, 255)},
        {1.0f, optics_gfx_color_rgba(240, 255, 240, 255)},
    };
    const optics_gfx_brush solid =
        optics_gfx_brush_solid(optics_gfx_color_rgba(255, 255, 255, 255));
    const optics_gfx_brush gradient = optics_gfx_brush_linear_gradient(
        (optics_gfx_point){0, 0}, (optics_gfx_point){0, 127}, stops, 2);

    optics_gfx_canvas_desc desc = OPTICS_GFX_CANVAS_DESC_INIT;
    desc.backend = OPTICS_GFX_CANVAS_BACKEND_CPU;
    desc.width = W;
    desc.height = H;
    optics_gfx_canvas *cpu = nullptr;
    OT_REQUIRE(optics_gfx_canvas_create(&desc, &cpu) == OPTICS_GFX_OK);
    const optics_gfx_brush *brushes[] = {&solid, &gradient};
    for (size_t i = 0; i < sizeof brushes / sizeof brushes[0]; i++) {
        optics_gfx_canvas_pass_desc pass = OPTICS_GFX_CANVAS_PASS_DESC_INIT;
        pass.clear_color = &clear;
        OT_REQUIRE(optics_gfx_canvas_begin(cpu, &pass) == OPTICS_GFX_OK);
        draw_oblique(cpu, &arena, brushes[i]);
        OT_REQUIRE(optics_gfx_canvas_end(cpu) == OPTICS_GFX_OK);
        uint32_t w, h, stride;
        const uint8_t *px = optics_gfx_canvas_cpu_pixels(cpu, &w, &h, &stride);
        OT_REQUIRE(px != nullptr);
        int levels = count_levels(px, stride, w, h);
        fprintf(stderr, "  CPU %s fill: %d distinct levels along the edge\n",
                brushes[i] == &solid ? "solid" : "gradient", levels);
        OT_EXPECT(levels > 16);
    }
    optics_gfx_canvas_release(cpu);

    optics_gfx_device *d = optics_gfx_test_make_headless_device();
    if (!d) {
        optics_gfx_arena_deinit(&arena);
        OT_SKIP("no Vulkan device (GPU half)");
    }
    optics_gfx_surface *s = nullptr;
    {
        optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
        sd.width = W;
        sd.height = H;
        OT_REQUIRE(optics_gfx_surface_create(d, &sd, &s) == OPTICS_GFX_OK);
    }
    optics_gfx_canvas *gpu = nullptr;
    {
        optics_gfx_canvas_desc cd = OPTICS_GFX_CANVAS_DESC_INIT;
        cd.surface = s;
        OT_REQUIRE(optics_gfx_canvas_create(&cd, &gpu) == OPTICS_GFX_OK);
    }
    static uint8_t gpu_px[W * H * 4];
    {
        optics_gfx_frame *frame = nullptr;
        OT_REQUIRE(optics_gfx_surface_begin_frame(s, nullptr, &frame) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_canvas_begin(gpu, &(optics_gfx_canvas_pass_desc){
                                                    .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                    .frame = frame,
                                                    .clear_color = &clear}) == OPTICS_GFX_OK);
        draw_oblique(gpu, &arena, &solid);
        OT_REQUIRE(optics_gfx_canvas_end(gpu) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_surface_read_pixels(s, gpu_px, sizeof(gpu_px)) == OPTICS_GFX_OK);
    }
    int gpu_levels = count_levels(gpu_px, W * 4, W, H);
    fprintf(stderr, "  GPU coverage backend:  %d distinct levels along the edge\n", gpu_levels);

    OT_EXPECT(gpu_levels >= 80);

    optics_gfx_canvas_release(gpu);
    optics_gfx_surface_release(s);
    optics_gfx_device_release(d);
    optics_gfx_arena_deinit(&arena);
    return OT_REPORT();
}
