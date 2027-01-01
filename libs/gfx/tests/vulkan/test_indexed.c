/* Exercise the public indexed pass, including an immediately following
 * Canvas LOAD, through the same offscreen frame that gets read back. */
#include "gfx_test.h"
#include "optics_test.h"
#include <optics/gfx.h>

alignas(uint32_t) static const unsigned char probe_spv[] = {
#embed "indexed_probe.frag.spv"
};
alignas(uint32_t) static const unsigned char projection_spv[] = {
#embed "indexed_projection.frag.spv"
};

static optics_gfx_indexed_geometry *make_quad(optics_gfx_device *device) {
    const optics_gfx_color_vertex vertices[] = {
        {{-1, -1, 0, 1}, {1, 0.5f, 1, 1}, {-0.25f, 1.25f}, {0, 0, 1}, {1, 0, 0, 1}},
        {{1, -1, 0, 1}, {1, 0.5f, 1, 1}, {1.25f, 1.25f}, {0, 0, 1}, {1, 0, 0, 1}},
        {{1, 1, 0, 1}, {1, 0.5f, 1, 1}, {1.25f, -0.25f}, {0, 0, 1}, {1, 0, 0, 1}},
        {{-1, 1, 0, 1}, {1, 0.5f, 1, 1}, {-0.25f, -0.25f}, {0, 0, 1}, {1, 0, 0, 1}},
    };
    /* The two triangles deliberately have opposite windings. */
    uint32_t indices[] = {0, 1, 2, 3, 2, 4};
    optics_gfx_indexed_geometry *g = nullptr;
    optics_gfx_indexed_geometry_desc desc = {
        .type = OPTICS_GFX_TYPE_INDEXED_GEOMETRY_DESC,
        .vertices = vertices,
        .vertex_count = 4,
        .indices = indices,
        .index_count = 6,
    };
    OT_EXPECT(optics_gfx_indexed_geometry_create(device, &desc, &g) ==
              OPTICS_GFX_ERROR_OUT_OF_RANGE);
    OT_EXPECT(!g);
    indices[5] = 0;
    desc.index_count = 5;
    OT_EXPECT(optics_gfx_indexed_geometry_create(device, &desc, &g) ==
              OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    OT_EXPECT(!g);
    desc.index_count = 6;
    OT_REQUIRE(optics_gfx_indexed_geometry_create(device, &desc, &g) == OPTICS_GFX_OK);
    return g;
}

static void expect_rgb(const uint8_t pixel[4], int r, int g, int b) {
    /* Canvas decodes the surface and dithers the final sRGB encoding. */
    OT_EXPECT_NEAR(pixel[0], r, 2);
    OT_EXPECT_NEAR(pixel[1], g, 2);
    OT_EXPECT_NEAR(pixel[2], b, 2);
    OT_EXPECT(pixel[3] == 255);
}

static void draw_hud(optics_gfx_canvas *canvas, optics_gfx_frame *frame) {
    optics_gfx_canvas_pass_desc overlay = OPTICS_GFX_CANVAS_PASS_DESC_INIT;
    overlay.frame = frame;
    OT_REQUIRE(optics_gfx_canvas_begin(canvas, &overlay) == OPTICS_GFX_OK);
    optics_gfx_canvas_save_layer(canvas, &(optics_gfx_canvas_save_layer_opts){.opacity = 0.5f});
    optics_gfx_canvas_fill_rect_color(canvas, (optics_gfx_rect){0, 0, 6, 6}, 0xffff0000);
    optics_gfx_canvas_restore(canvas);
    OT_REQUIRE(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
}

static void test_texture(optics_gfx_device *device, optics_gfx_surface *surface) {
    optics_gfx_indexed_geometry *quad = make_quad(device);
    optics_gfx_frame *frame = nullptr;
    OT_REQUIRE(optics_gfx_surface_begin_frame(surface, nullptr, &frame) == OPTICS_GFX_OK);
    optics_gfx_indexed_pipeline_desc pd = OPTICS_GFX_INDEXED_PIPELINE_DESC_INIT;
    optics_gfx_frame_get_target_info(frame, &pd.target);
    optics_gfx_indexed_pipeline *pipeline = nullptr;
    const optics_gfx_indexed_fragment web_only = {.wgsl = "x", .wgsl_bytes = 1};
    pd.fragments = &web_only;
    pd.fragment_count = 1;
    OT_EXPECT(optics_gfx_indexed_pipeline_create(device, &pd, &pipeline) ==
              OPTICS_GFX_ERROR_UNSUPPORTED);
    OT_EXPECT(!pipeline);
    pd.fragments = nullptr;
    pd.fragment_count = 0;
    OT_REQUIRE(optics_gfx_indexed_pipeline_create(device, &pd, &pipeline) == OPTICS_GFX_OK);

    uint8_t texels[] = {128, 0, 0, 128, 0, 255, 0, 255, 255, 255, 255, 127, 0, 0, 255, 255};
    optics_gfx_indexed_texture_desc td = OPTICS_GFX_INDEXED_TEXTURE_DESC_INIT;
    td.width = td.height = 2;
    td.rgba = texels;
    td.byte_count = sizeof texels - 1;
    optics_gfx_indexed_texture *textures[65] = {};
    OT_EXPECT(optics_gfx_indexed_texture_create(device, &td, &textures[0]) ==
              OPTICS_GFX_ERROR_OUT_OF_RANGE);
    OT_EXPECT(!textures[0]);
    td.byte_count = sizeof texels;
    /* Cross a descriptor page boundary. The last texture and the pipeline's
     * fallback must have compatible layouts and independent lifetimes. */
    OT_REQUIRE(optics_gfx_uploads_begin(device) == OPTICS_GFX_OK);
    for (unsigned i = 0; i < 65; ++i)
        OT_REQUIRE(optics_gfx_indexed_texture_create(device, &td, &textures[i]) == OPTICS_GFX_OK);
    texels[0] = 0; /* Creation copied the input even inside an upload batch. */
    optics_gfx_indexed_draw draws[] = {
        {.geometry = quad,
         .transform = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0.25f, 1},
         .tint = {0.5f, 1, 1, 1},
         .texture = textures[64]},
        /* Two atlas regions, one mesh and one descriptor set. */
        {.geometry = quad,
         .transform = {0.25f, 0, 0, 0, 0, 0.25f, 0, 0, 0, 0, 1, 0, -0.5f, 0.5f, 0.1f, 1},
         .tint = {1, 1, 1, 1},
         .uv_rect = {0.5f, 0.5f, 0.5f, 0.5f},
         .texture = textures[64]},
        {.geometry = quad,
         .transform = {0.25f, 0, 0, 0, 0, 0.25f, 0, 0, 0, 0, 1, 0, -0.5f, -0.5f, 0.1f, 1},
         .tint = {1, 1, 1, 1},
         .uv_rect = {0, 0, 0.5f, 0.5f},
         .texture = textures[64]},
        {.geometry = quad,
         .transform = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0.75f, 1},
         .tint = {0.5f, 1, 0, 1}},
    };
    const optics_gfx_indexed_pass pass = {
        .pipeline = pipeline, .draws = draws, .draw_count = 4, .clear = {0, 0, 0, 1}};
    OT_EXPECT(optics_gfx_frame_draw_indexed(frame, &pass) == OPTICS_GFX_ERROR_INVALID_STATE);
    OT_REQUIRE(optics_gfx_uploads_flush(device) == OPTICS_GFX_OK);
    draws[1].uv_rect[2] = 0;
    OT_EXPECT(optics_gfx_frame_draw_indexed(frame, &pass) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    draws[1].uv_rect[2] = 0.5f;
    OT_REQUIRE(optics_gfx_frame_draw_indexed(frame, &pass) == OPTICS_GFX_OK);
    for (unsigned i = 0; i < 65; ++i)
        optics_gfx_indexed_texture_release(textures[i]);
    optics_gfx_indexed_pipeline_release(pipeline);
    optics_gfx_indexed_geometry_release(quad);
    OT_REQUIRE(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
    uint8_t pixels[48][64][4];
    OT_REQUIRE(optics_gfx_surface_read_pixels(surface, pixels, sizeof pixels) == OPTICS_GFX_OK);
    /* UVs extend outside [0,1]. The centre pair straddles the nearest
     * boundary. Red is sRGB 128 multiplied by 0.5 in linear space. */
    expect_rgb(pixels[0][0], 92, 0, 0);
    expect_rgb(pixels[0][63], 0, 188, 0);
    expect_rgb(pixels[47][0], 188, 188, 0); /* alpha 127 discarded before depth */
    expect_rgb(pixels[47][63], 0, 0, 255);
    expect_rgb(pixels[23][31], 92, 0, 0);
    expect_rgb(pixels[23][32], 0, 188, 0);
    /* Both sides of the quad centre sample the selected atlas cell. */
    expect_rgb(pixels[10][14], 0, 0, 255);
    expect_rgb(pixels[14][18], 0, 0, 255);
    expect_rgb(pixels[34][14], 128, 0, 0);
    expect_rgb(pixels[38][18], 128, 0, 0);
}

static void test_projection(optics_gfx_device *device, optics_gfx_surface *surface) {
    const optics_gfx_indexed_fragment materials[] = {
        {.unorm_spirv = (const uint32_t *)probe_spv,
         .unorm_words = sizeof probe_spv / sizeof(uint32_t)},
        {.unorm_spirv = (const uint32_t *)projection_spv,
         .unorm_words = sizeof projection_spv / sizeof(uint32_t)},
    };
    optics_gfx_indexed_geometry *quad = make_quad(device);
    const uint8_t mask[] = {0, 0, 0, 128, 0, 0, 0, 127, 0, 0, 0, 127, 0, 0, 0, 128};
    const optics_gfx_indexed_texture_desc td = {
        .type = OPTICS_GFX_TYPE_INDEXED_TEXTURE_DESC,
        .width = 2,
        .height = 2,
        .rgba = mask,
        .byte_count = sizeof mask,
    };
    optics_gfx_indexed_texture *cutout = nullptr;
    OT_REQUIRE(optics_gfx_indexed_texture_create(device, &td, &cutout) == OPTICS_GFX_OK);
    const uint32_t hidden = OPTICS_GFX_INDEXED_CAST_DEPTH | OPTICS_GFX_INDEXED_DEPTH_ONLY;
    optics_gfx_indexed_draw draws[] = {
        /* Two hidden casters. A later opaque left half must lose to the
         * nearer texels and fill only the discarded portion of the mask. */
        {.geometry = quad,
         .transform = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0.25f, 1},
         .tint = {1, 1, 1, 1},
         .texture = cutout,
         .fragment_index = 1,
         .flags = hidden},
        {.geometry = quad,
         .transform = {0.5f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -0.5f, 0, 0.5f, 1},
         .tint = {1, 1, 1, 1},
         .flags = hidden},
        /* Visible to the projection but behind the full-screen receiver. */
        {.geometry = quad,
         .transform = {0.125f, 0, 0, 0, 0, 0.125f, 0, 0, 0, 0, 1, 0, 0.5f, 0.5f, 0.9f, 1},
         .tint = {1, 1, 1, 1},
         .flags = OPTICS_GFX_INDEXED_CAST_DEPTH},
        {.geometry = quad,
         .transform = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0.875f, 1},
         .tint = {1, 1, 1, 1},
         .normal_transform = {-1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 2, 0},
         .parameters = {0.25f, 0, 0, 0, 0.5f, 0, 0, 1},
         .fragment_index = 2},
        /* Switch to the built-in program, then another custom program
         * with two distinct instances and a singular normal transform. */
        {.geometry = quad,
         .transform = {0.125f, 0, 0, 0, 0, 0.125f, 0, 0, 0, 0, 1, 0, -0.5f, 0, 0.1f, 1},
         .tint = {1, 0, 0, 1}},
        {.geometry = quad,
         .transform = {0.125f, 0, 0, 0, 0, 0.125f, 0, 0, 0, 0, 1, 0, 0, 0, 0.1f, 1},
         .tint = {1, 1, 1, 1},
         .normal_transform = {-1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 2, 0},
         .parameters = {0.25f, 0, 0, 0, 0.75f, 0, 0, 1},
         .fragment_index = 1},
        {.geometry = quad,
         .transform = {0.125f, 0, 0, 0, 0, 0.125f, 0, 0, 0, 0, 1, 0, 0.5f, 0, 0.1f, 1},
         .tint = {1, 0.5f, 1, 1},
         .parameters = {0.75f, 0, 0, 0, 0.25f, 0, 0, 0},
         .fragment_index = 1},
    };
    optics_gfx_indexed_pass pass = {
        .draws = draws,
        .draw_count = 7,
        .clear = {0, 0, 0, 1},
        .depth_from_clip = {0.5f, 0, 0, 0, 0, 0.5f, 0, 0, 0, 0, 0.75f, 0, 0.25f, 0.125f, 0.125f, 1},
    };
    optics_gfx_indexed_pipeline_desc pd = OPTICS_GFX_INDEXED_PIPELINE_DESC_INIT;
    pd.fragments = materials;
    uint8_t pixels[48][64][4];
    for (unsigned i = 0; i < 5; ++i) {
        optics_gfx_frame *frame = nullptr;
        OT_REQUIRE(optics_gfx_surface_begin_frame(surface, nullptr, &frame) == OPTICS_GFX_OK);
        if (i == 0) {
            /* A single material may run without set 1. */
            optics_gfx_frame_get_target_info(frame, &pd.target);
            pd.fragment_count = 1;
            OT_REQUIRE(optics_gfx_indexed_pipeline_create(device, &pd, &pass.pipeline) ==
                       OPTICS_GFX_OK);
            pass.draws = draws + 4;
            pass.draw_count = 3;
        } else if (i == 1) {
            pd.fragment_count = 2;
            pd.depth_size = 64;
            OT_REQUIRE(optics_gfx_indexed_pipeline_create(device, &pd, &pass.pipeline) ==
                       OPTICS_GFX_OK);
            pass.draws = draws;
            pass.draw_count = 7;
            draws[0].flags = OPTICS_GFX_INDEXED_DEPTH_ONLY;
            OT_EXPECT(optics_gfx_frame_draw_indexed(frame, &pass) ==
                      OPTICS_GFX_ERROR_INVALID_ARGUMENT);
            draws[0].flags = hidden;
            draws[3].fragment_index = 3;
            OT_EXPECT(optics_gfx_frame_draw_indexed(frame, &pass) == OPTICS_GFX_ERROR_OUT_OF_RANGE);
            draws[3].fragment_index = 2;
        } else if (i == 4) {
            pass.draws = draws + 3;
            pass.draw_count = 4;
        }
        OT_REQUIRE(optics_gfx_frame_draw_indexed(frame, &pass) == OPTICS_GFX_OK);
        if (i == 1) {
            optics_gfx_frame_cancel(frame);
            continue;
        }
        if (i == 0 || i == 4)
            optics_gfx_indexed_pipeline_release(pass.pipeline);
        if (i == 4) {
            optics_gfx_indexed_geometry_release(quad);
            optics_gfx_indexed_texture_release(cutout);
        }
        OT_REQUIRE(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
        if (i == 2)
            continue; /* Re-record the projected depth map without a host wait. */
        OT_REQUIRE(optics_gfx_surface_read_pixels(surface, pixels, sizeof pixels) == OPTICS_GFX_OK);
        expect_rgb(pixels[24][16], 255, 0, 0);
        expect_rgb(pixels[24][32], 64, 128, 191);
        expect_rgb(pixels[24][48], 191, 64, 64);
        if (i == 3) {
            /* Red is projected depth = 0.75 * clip.z + 0.125. */
            expect_rgb(pixels[12][16], 80, 64, 128);
            expect_rgb(pixels[36][16], 128, 64, 128);
            expect_rgb(pixels[12][40], 255, 64, 128);
            expect_rgb(pixels[12][48], 204, 64, 128);
            expect_rgb(pixels[36][48], 80, 64, 128);
        } else if (i == 4) {
            expect_rgb(pixels[12][16], 255, 64, 128);
            expect_rgb(pixels[36][48], 255, 64, 128);
        }
    }
}

static void test_blend_overlay_and_sampler(optics_gfx_device *device, optics_gfx_surface *surface) {
    optics_gfx_indexed_geometry *quad = make_quad(device);
    /* 2x1 checkerboard: left red, right blue, opaque. */
    const uint8_t stripe[] = {255, 0, 0, 255, 0, 0, 255, 255};
    optics_gfx_indexed_texture_desc td = OPTICS_GFX_INDEXED_TEXTURE_DESC_INIT;
    td.width = 2;
    td.height = 1;
    td.rgba = stripe;
    td.byte_count = sizeof stripe;
    td.filter = OPTICS_GFX_INDEXED_FILTER_LINEAR;
    td.address = OPTICS_GFX_INDEXED_ADDRESS_REPEAT;
    optics_gfx_indexed_texture *tiled = nullptr;
    OT_REQUIRE(optics_gfx_indexed_texture_create(device, &td, &tiled) == OPTICS_GFX_OK);

    optics_gfx_frame *frame = nullptr;
    OT_REQUIRE(optics_gfx_surface_begin_frame(surface, nullptr, &frame) == OPTICS_GFX_OK);
    optics_gfx_indexed_pipeline_desc pd = OPTICS_GFX_INDEXED_PIPELINE_DESC_INIT;
    optics_gfx_frame_get_target_info(frame, &pd.target);
    optics_gfx_indexed_pipeline *pipeline = nullptr;
    OT_REQUIRE(optics_gfx_indexed_pipeline_create(device, &pd, &pipeline) == OPTICS_GFX_OK);

    /* Reject contradictory blend flags. */
    optics_gfx_indexed_draw bad = {
        .geometry = quad,
        .transform = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0.5f, 1},
        .tint = {1, 1, 1, 1},
        .flags = OPTICS_GFX_INDEXED_BLEND_ALPHA | OPTICS_GFX_INDEXED_BLEND_ADDITIVE,
    };
    optics_gfx_indexed_pass pass = {
        .pipeline = pipeline, .draws = &bad, .draw_count = 1, .clear = {0, 0, 0, 1}};
    OT_EXPECT(optics_gfx_frame_draw_indexed(frame, &pass) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);

    /* Left half: green background (z=0.5) + 50% red alpha blend (z=0.4) -> mixed.
     * Center-left: blue wall (z=0.1) overridden by far overlay green quad (z=0.9, OVERLAY).
     * Right half: additive red over green (z=0.4) -> yellow. */
    optics_gfx_indexed_draw draws[] = {
        {.geometry = quad,
         .transform = {0.5f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -0.5f, 0, 0.5f, 1},
         .tint = {0, 1, 0, 1}},
        {.geometry = quad,
         .transform = {0.5f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -0.5f, 0, 0.4f, 1},
         .tint = {1, 0, 0, 0.5f},
         .flags = OPTICS_GFX_INDEXED_BLEND_ALPHA},
        {.geometry = quad,
         .transform = {0.5f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0.5f, 0, 0.5f, 1},
         .tint = {0, 0.5f, 0, 1}},
        {.geometry = quad,
         .transform = {0.5f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0.5f, 0, 0.4f, 1},
         .tint = {0.5f, 0, 0, 1},
         .flags = OPTICS_GFX_INDEXED_BLEND_ADDITIVE},
        /* Close blue wall at center, then farther overlay quad with tiled linear texture. */
        {.geometry = quad,
         .transform = {0.25f, 0, 0, 0, 0, 0.25f, 0, 0, 0, 0, 1, 0, 0, 0, 0.1f, 1},
         .tint = {0, 0, 1, 1}},
        {.geometry = quad,
         .texture = tiled,
         .transform = {0.25f, 0, 0, 0, 0, 0.25f, 0, 0, 0, 0, 1, 0, 0, 0, 0.9f, 1},
         .tint = {1, 1, 1, 1},
         .uv_rect = {0.25f, 0, 2.0f, 1.0f},
         .flags = OPTICS_GFX_INDEXED_OVERLAY},
    };
    pass.draws = draws;
    pass.draw_count = 6;
    OT_REQUIRE(optics_gfx_frame_draw_indexed(frame, &pass) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
    uint8_t pixels[48][64][4];
    OT_REQUIRE(optics_gfx_surface_read_pixels(surface, pixels, sizeof pixels) == OPTICS_GFX_OK);
    /* make_quad has vertex color {1, 0.5, 1, 1}. On UNORM surface:
     * Left: 50% red (1.0 -> 128) over green (0.5 -> sRGB 188, * 0.5 -> 94).
     * Right: additive red (0.5 -> sRGB 188) + green (0.25 -> sRGB 137). */
    expect_rgb(pixels[24][8], 128, 94, 0);
    expect_rgb(pixels[24][56], 188, 137, 0);
    /* Overlay (z=0.9) cleared depth and overwrote the close blue wall (z=0.1) with red/blue tiled
     * texture */
    OT_EXPECT(pixels[24][32][0] > 40);
    optics_gfx_indexed_pipeline_release(pipeline);
    optics_gfx_indexed_texture_release(tiled);
    optics_gfx_indexed_geometry_release(quad);
}

int main(void) {
    optics_gfx_device *device = optics_gfx_test_make_headless_device_in_flight(2);
    OT_SKIP_IF(!device, "no Vulkan device");
    optics_gfx_surface_readback_desc rb = OPTICS_GFX_SURFACE_READBACK_DESC_INIT;
    rb.require_readback = true;
    optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
    sd.next = &rb;
    sd.width = 64;
    sd.height = 48;
    optics_gfx_surface *surface = nullptr;
    OT_REQUIRE(optics_gfx_surface_create(device, &sd, &surface) == OPTICS_GFX_OK);
    optics_gfx_canvas_desc cd = OPTICS_GFX_CANVAS_DESC_INIT;
    cd.surface = surface;
    optics_gfx_canvas *canvas = nullptr;
    OT_REQUIRE(optics_gfx_canvas_create(&cd, &canvas) == OPTICS_GFX_OK);

    optics_gfx_indexed_geometry *quad = make_quad(device);
    optics_gfx_indexed_draw draws[] = {
        {.geometry = quad,
         .transform = {0.25f, 0, 0, 0, 0, 0.25f, 0, 0, 0, 0, 1, 0, -0.125f, 0.5f, 0.25f, 1},
         .tint = {0.5f, 0, 0, 1}},
        {.geometry = quad,
         .transform = {0.25f, 0, 0, 0, 0, 0.25f, 0, 0, 0, 0, 1, 0, 0.125f, 0.5f, 0.75f, 1},
         .tint = {0, 1, 0, 1}},
    };
    optics_gfx_indexed_pass pass = {.draws = draws, .clear = {0, 0, 0.25f, 1}};
    for (unsigned i = 0; i < 5; ++i) {
        optics_gfx_frame *frame = nullptr;
        OT_REQUIRE(optics_gfx_surface_begin_frame(surface, nullptr, &frame) == OPTICS_GFX_OK);
        if (i == 0) {
            optics_gfx_indexed_pipeline_desc pd = OPTICS_GFX_INDEXED_PIPELINE_DESC_INIT;
            optics_gfx_frame_get_target_info(frame, &pd.target);
            pd.target.width = UINT32_MAX;
            OT_EXPECT(optics_gfx_indexed_pipeline_create(device, &pd, &pass.pipeline) ==
                      OPTICS_GFX_ERROR_OUT_OF_RANGE);
            OT_EXPECT(!pass.pipeline);
            optics_gfx_frame_get_target_info(frame, &pd.target);
            OT_REQUIRE(optics_gfx_indexed_pipeline_create(device, &pd, &pass.pipeline) ==
                       OPTICS_GFX_OK);
            pass.draw_count = 2;
            draws[1].transform[0] = NAN;
            OT_EXPECT(optics_gfx_frame_draw_indexed(frame, &pass) ==
                      OPTICS_GFX_ERROR_INVALID_ARGUMENT);
            draws[1].transform[0] = 0.25f;
        }
        /* A zero-draw pass must still clear the entire surface. */
        pass.draw_count = i == 3 ? 0 : 2;
        if (i == 4)
            draws[1].transform[14] = 0.25f; /* equal depth also fails LESS */
        OT_REQUIRE(optics_gfx_frame_draw_indexed(frame, &pass) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_draw_indexed(frame, &pass) == OPTICS_GFX_ERROR_INVALID_STATE);
        if (i == 4) {
            optics_gfx_indexed_geometry_release(quad);
            optics_gfx_indexed_pipeline_release(pass.pipeline);
        }
        if (i == 0 || i == 1 || i == 4)
            draw_hud(canvas, frame);
        if (i == 0) {
            /* Neither the first surface intermediate nor the layer has
             * actually transitioned on the GPU. Retry the same slot. */
            optics_gfx_frame_cancel(frame);
            continue;
        }
        OT_REQUIRE(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
        if (i == 2)
            continue; /* Reuse depth without a host-side wait. */
        uint8_t pixels[48][64][4];
        OT_REQUIRE(optics_gfx_surface_read_pixels(surface, pixels, sizeof pixels) == OPTICS_GFX_OK);
        expect_rgb(pixels[36][32], 0, 0, 137); /* positive Y above centre */
        if (i == 3) {
            expect_rgb(pixels[10][32], 0, 0, 137);
            continue;
        }
        expect_rgb(pixels[9][22], 188, 0, 0);
        expect_rgb(pixels[15][26], 188, 0, 0);
        expect_rgb(pixels[10][32], 188, 0, 0); /* first red wins the overlap */
        expect_rgb(pixels[14][40], 0, 188, 0);
        expect_rgb(pixels[2][2], 188, 0, 99); /* half-red layer over blue */
    }
    optics_gfx_canvas_release(canvas);
    test_texture(device, surface);
    test_projection(device, surface);
    test_blend_overlay_and_sampler(device, surface);
    optics_gfx_surface_release(surface);
    optics_gfx_device_release(device);
    return OT_REPORT();
}
