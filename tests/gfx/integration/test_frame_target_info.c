/*
 * optics_gfx_frame_get_target_info — the recording context describes the
 * target it writes into (ADR-0200).
 *
 * The accessor's whole reason to exist is that a caller-owned graphics
 * pipeline needs the surface's negotiated format and device extent, and a gfx
 * `optics_gfx_frame` is opaque: without this call the only way to satisfy
 * `optics_gfx_graphics_pipeline_desc.color_format` is to hard-code a constant
 * and hope the negotiation agreed.
 *
 * This test therefore does not merely read the struct. It builds a pipeline
 * whose `color_format` comes *only* from the accessor, draws a known triangle
 * into the frame's default attachment (the presented image, not an offscreen
 * one), and asserts the read-back pixels. A format the driver disagrees with
 * is a validation error and a black frame, so a green run is proof that the
 * reported format is the one the pass actually renders in.
 *
 * It also pins the extent: the frame reports device pixels, which is what
 * `optics_gfx_frame_set_viewport` consumes. A logical-pixel answer would leave
 * most of a HiDPI surface unpainted.
 */
#include "gfx_test.h"
#include "optics_test.h"
#include <optics/gfx.h>
#include <optics/gfx/vulkan.h>

#include <stdalign.h>
#include <stdlib.h>

alignas(uint32_t) static const unsigned char triangle_vert_spv[] = {
#embed "triangle.vert.spv"
};
alignas(uint32_t) static const unsigned char triangle_frag_spv[] = {
#embed "triangle.frag.spv"
};

#define SURF_W 96u
#define SURF_H 64u

int main(void) {
    /* --- A NULL / unbegun frame answers a coherent zero, never garbage. --- */
    {
        optics_gfx_frame_target_info info = {.width = 1u, .height = 1u};
        optics_gfx_frame_get_target_info(nullptr, &info);
        OT_EXPECT(info.width == 0u);
        OT_EXPECT(info.height == 0u);
        OT_EXPECT(info.format == OPTICS_GFX_FORMAT_UNDEFINED);

        /* A NULL out is a no-op, not a crash. */
        optics_gfx_frame_get_target_info(nullptr, nullptr);
    }

    optics_gfx_device *d = optics_gfx_test_make_headless_device();
    if (!d) {
        fprintf(stderr, "test_frame_target_info: no Vulkan device; skipping\n");
        OT_SKIP("no Vulkan device");
    }

    optics_gfx_surface *s = nullptr;
    {
        optics_gfx_surface_readback_desc rb = OPTICS_GFX_SURFACE_READBACK_DESC_INIT;
        rb.require_readback = true;
        /* Pin the container so the test has an independent ground truth: the
         * accessor must report what the caller asked the surface to negotiate,
         * not a value the test could have baked in. RGBA8 is a valid
         * sRGB-transfer container (offscreen_format_suitable), so a device that
         * can render anything at all accepts it. */
        static const optics_gfx_format wanted[] = {OPTICS_GFX_FORMAT_RGBA8_UNORM};
        optics_gfx_surface_offscreen_format_desc fmt =
            OPTICS_GFX_SURFACE_OFFSCREEN_FORMAT_DESC_INIT;
        fmt.formats = wanted;
        fmt.format_count = 1u;
        fmt.next = &rb;
        optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
        sd.next = &fmt;
        sd.width = SURF_W;
        sd.height = SURF_H;
        OT_REQUIRE(optics_gfx_surface_create(d, &sd, &s) == OPTICS_GFX_OK);
    }

    optics_gfx_frame *frame = nullptr;
    OT_REQUIRE(optics_gfx_surface_begin_frame(s, nullptr, &frame) == OPTICS_GFX_OK);

    /* --- The accessor agrees with the surface it came from. --- */
    optics_gfx_frame_target_info info;
    optics_gfx_frame_get_target_info(frame, &info);

    optics_gfx_surface_info sinfo;
    optics_gfx_surface_get_info(s, &sinfo);
    OT_EXPECT(info.width == sinfo.width);
    OT_EXPECT(info.height == sinfo.height);
    OT_EXPECT(info.format == sinfo.format);
    OT_EXPECT(info.width == SURF_W && info.height == SURF_H);
    /* The independent ground truth: the container the surface was told to
     * negotiate. This is what a hard-coded constant in the accessor could not
     * satisfy. */
    OT_EXPECT(info.format == OPTICS_GFX_FORMAT_RGBA8_UNORM);

    /* --- The frame's device is the same borrowed device. --- */
    OT_EXPECT(optics_gfx_frame_device(frame) == d);

    /* --- A pipeline built from the *reported* format, drawn into the frame's
     *     default attachment. Nothing here restates the container. --- */
    optics_gfx_graphics_pipeline_desc pd = OPTICS_GFX_GRAPHICS_PIPELINE_DESC_INIT;
    pd.vertex_spirv = (const uint32_t *)triangle_vert_spv;
    pd.vertex_spirv_word_count = sizeof(triangle_vert_spv) / sizeof(uint32_t);
    pd.fragment_spirv = (const uint32_t *)triangle_frag_spv;
    pd.fragment_spirv_word_count = sizeof(triangle_frag_spv) / sizeof(uint32_t);
    pd.topology = OPTICS_GFX_TOPOLOGY_TRIANGLE_LIST;
    pd.cull = OPTICS_GFX_CULL_NONE;
    pd.blend = OPTICS_GFX_BLEND_PRESET_NONE;
    pd.depth = OPTICS_GFX_DEPTH_NONE;
    pd.color_format = info.format;
    pd.depth_format = OPTICS_GFX_FORMAT_UNDEFINED;

    optics_gfx_graphics_pipeline *pipeline = nullptr;
    OT_REQUIRE(optics_gfx_graphics_pipeline_create(d, &pd, &pipeline) == OPTICS_GFX_OK);

    /* Attachment-less pass: gfx targets the frame's render image, and the
     * attachment format defaults to the surface's. The pipeline was told that
     * same format by the accessor and by nothing else. */
    optics_gfx_pass_attachment color = {
        .load_op = OPTICS_GFX_LOAD_CLEAR,
        .store_op = OPTICS_GFX_STORE_STORE,
        .clear_color = {0.0f, 0.0f, 0.0f, 1.0f},
    };
    optics_gfx_pass_desc pass = {
        .type = OPTICS_GFX_TYPE_PASS_DESC,
        .color_attachment_count = 1,
        .color_attachments = &color,
        .label = "frame_target_info.triangle",
    };
    optics_gfx_frame_begin_pass(frame, &pass);

    /* The reported extent is the viewport extent. If the accessor answered in
     * logical pixels on a HiDPI surface, the triangle would cover only a corner
     * and the centre assertions below would fail. */
    optics_gfx_frame_set_viewport(frame, &(optics_gfx_frame_set_viewport_opts){
                                             .width = (float)info.width,
                                             .height = (float)info.height,
                                             .max_depth = 1.0f,
                                         });
    optics_gfx_frame_set_scissor(
        frame, &(optics_gfx_frame_set_scissor_opts){.width = info.width, .height = info.height});

    /* A missing payload must be rejected even before binding the pipeline. */
    optics_gfx_set_diagnostic(&(optics_gfx_error_info){});
    optics_gfx_graphics_pipeline_bind(
        frame, &(optics_gfx_graphics_pipeline_bind_opts){.pipeline = pipeline, .push_bytes = 4});
    optics_gfx_error_info error = {};
    optics_gfx_get_last_error(&error);
    OT_EXPECT(error.code == OPTICS_GFX_ERROR_INVALID_ARGUMENT);

    /* triangle.vert declares no push block. */
    optics_gfx_graphics_pipeline_bind(
        frame, &(optics_gfx_graphics_pipeline_bind_opts){.pipeline = pipeline});
    vkCmdDraw(optics_gfx_frame_vk_command_buffer(frame), 3, 1, 0, 0);
    optics_gfx_frame_end_pass(frame);

    OT_EXPECT(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);

    /* --- Pixels: the pass really rendered in the reported format. --- */
    {
        const size_t bytes = (size_t)SURF_W * SURF_H * 4u;
        uint8_t *px = malloc(bytes);
        OT_REQUIRE(px != nullptr);
        OT_REQUIRE(optics_gfx_surface_read_pixels(s, px, bytes) == OPTICS_GFX_OK);

        /* The cleared background is black; the triangle spans the middle of
         * NDC, so the surface centre must be lit and the top-left corner must
         * not be. A format mismatch produces an all-black image and fails
         * both assertions. */
        const uint8_t *centre = px + ((size_t)(SURF_H / 2u) * SURF_W + (SURF_W / 2u)) * 4u;
        const uint8_t *corner = px;
        const uint32_t centre_sum = (uint32_t)centre[0] + centre[1] + centre[2];
        const uint32_t corner_sum = (uint32_t)corner[0] + corner[1] + corner[2];
        OT_EXPECT(centre_sum > 0u);
        OT_EXPECT(corner_sum == 0u);

        /* The pixel read back is RGBA8 on this path regardless of the surface
         * container, so the centre's alpha is the pass's opaque store. */
        OT_EXPECT(centre[3] == 255u);
        free(px);
    }

    optics_gfx_graphics_pipeline_release(pipeline);
    optics_gfx_surface_release(s);
    optics_gfx_device_release(d);
    return OT_REPORT();
}
