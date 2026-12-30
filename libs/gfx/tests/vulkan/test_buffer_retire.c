/*
 * optics_gfx_buffer / optics_gfx_target retire queue: a buffer or target released
 * right after a frame that referenced it must survive until the GPU
 * provably passes that batch. The pre-fix behaviour destroyed the
 * handle and freed the memory inline — the same hazard that motivated
 * the image retire queue (i915: GPU hang -> context reset ->
 * VK_ERROR_DEVICE_LOST). This test churns create -> draw -> release
 * every frame so any inline destruction trips an error on real
 * hardware. Skips if no Vulkan device.
 */
#include "depth_formats.h"
#include "gfx_test.h"
#include "optics_test.h"
#include <optics/gfx.h>
#include <optics/gfx/vulkan.h>

#include <stdalign.h>

alignas(uint32_t) static const unsigned char triangle_attr_vert_spv[] = {
#embed "triangle_attr.vert.spv"
};
alignas(uint32_t) static const unsigned char triangle_frag_spv[] = {
#embed "triangle.frag.spv"
};

#define SURF_W 64u
#define SURF_H 64u
#define CHURN_FRAMES 400u

static optics_gfx_buffer *make_triangle_vb(optics_gfx_device *d) {
    const float positions[3][2] = {{0.0f, -0.5f}, {0.5f, 0.5f}, {-0.5f, 0.5f}};
    optics_gfx_buffer_desc desc = OPTICS_GFX_BUFFER_DESC_INIT;
    desc.size = sizeof(positions);
    desc.usage = OPTICS_GFX_BUFFER_USAGE_VERTEX;
    desc.location = OPTICS_GFX_BUFFER_GPU_LOCAL;
    desc.initial_data = positions;
    optics_gfx_buffer *out = nullptr;
    return optics_gfx_buffer_create(d, &desc, &out) == OPTICS_GFX_OK ? out : nullptr;
}

static optics_gfx_result make_depth(optics_gfx_device *d, optics_gfx_format format,
                                    optics_gfx_target **out) {
    optics_gfx_target_desc desc = {
        .type = OPTICS_GFX_TYPE_TARGET_DESC,
        .usage = OPTICS_GFX_TARGET_DEPTH,
        .format = format,
        .width = SURF_W,
        .height = SURF_H,
    };
    return optics_gfx_target_create(d, &desc, out);
}

/* A second surface may consume the next submission serial while the first
 * command buffer is still recording. Waiting for that submission must not
 * free the first command buffer's attachment. */
static void interleaved_target(optics_gfx_device *d, optics_gfx_surface *other,
                               optics_gfx_format format) {
    optics_gfx_surface_desc desc = OPTICS_GFX_SURFACE_DESC_INIT;
    desc.width = SURF_W;
    desc.height = SURF_H;
    optics_gfx_surface *s = nullptr;
    OT_REQUIRE(optics_gfx_surface_create(d, &desc, &s) == OPTICS_GFX_OK);
    optics_gfx_frame *first = nullptr, *second = nullptr;
    OT_REQUIRE(optics_gfx_surface_begin_frame(s, nullptr, &first) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_surface_begin_frame(other, nullptr, &second) == OPTICS_GFX_OK);
    optics_gfx_memory_stats baseline, pending;
    optics_gfx_device_memory_stats(d, &baseline);
    optics_gfx_target *depth = nullptr;
    OT_REQUIRE(make_depth(d, format, &depth) == OPTICS_GFX_OK);
    optics_gfx_frame_prepare_target(first, depth);
    optics_gfx_target_release(depth);
    OT_REQUIRE(optics_gfx_frame_submit(second) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_frame_present(second) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
    optics_gfx_device_memory_stats(d, &pending);
    OT_REQUIRE(pending.live_allocations == baseline.live_allocations + 1);
    OT_REQUIRE(optics_gfx_frame_submit(first) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_frame_present(first) == OPTICS_GFX_OK);
    optics_gfx_surface_release(s);
}

int main(void) {
    optics_gfx_device *d = optics_gfx_test_make_headless_device();
    if (!d) {
        fprintf(stderr, "test_buffer_retire: no Vulkan device; skipping\n");
        OT_SKIP("no Vulkan device");
    }

    optics_gfx_surface *surface = nullptr;
    {
        optics_gfx_surface_desc desc = OPTICS_GFX_SURFACE_DESC_INIT;
        desc.width = SURF_W;
        desc.height = SURF_H;
        OT_REQUIRE(optics_gfx_surface_create(d, &desc, &surface) == OPTICS_GFX_OK);
    }

    /* Some devices expose only combined depth/stencil attachments. Exercise
     * all usable layouts and verify that unsupported ones fail before use. */
    struct {
        optics_gfx_format format;
        VkFormat vk;
        optics_gfx_graphics_pipeline *pipeline;
    } targets[sizeof depth_formats / sizeof *depth_formats] = {};
    size_t count = 0;
    for (size_t i = 0; i < sizeof depth_formats / sizeof *depth_formats; ++i) {
        VkFormatProperties props;
        vkGetPhysicalDeviceFormatProperties(optics_gfx_device_vk_physical_device(d),
                                            depth_formats[i].vk, &props);
        if (!(props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) {
            optics_gfx_target *target = nullptr;
            OT_EXPECT(make_depth(d, depth_formats[i].gfx, &target) == OPTICS_GFX_ERROR_UNSUPPORTED);
            OT_EXPECT(target == nullptr);
            optics_gfx_target_release(target);
            continue;
        }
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
        optics_gfx_graphics_pipeline_desc desc = OPTICS_GFX_GRAPHICS_PIPELINE_DESC_INIT;
        desc.vertex_spirv = (const uint32_t *)triangle_attr_vert_spv;
        desc.vertex_spirv_word_count = sizeof(triangle_attr_vert_spv) / sizeof(uint32_t);
        desc.fragment_spirv = (const uint32_t *)triangle_frag_spv;
        desc.fragment_spirv_word_count = sizeof(triangle_frag_spv) / sizeof(uint32_t);
        desc.vertex_binding = &binding;
        desc.topology = OPTICS_GFX_TOPOLOGY_TRIANGLE_LIST;
        desc.cull = OPTICS_GFX_CULL_NONE;
        desc.blend = OPTICS_GFX_BLEND_PRESET_NONE;
        desc.depth = OPTICS_GFX_DEPTH_TEST_AND_WRITE;
        desc.color_format = optics_gfx_format_from_vk(optics_gfx_surface_vk_format(surface));
        desc.depth_format = depth_formats[i].gfx;
        targets[count].format = desc.depth_format;
        targets[count].vk = depth_formats[i].vk;
        OT_REQUIRE(optics_gfx_graphics_pipeline_create(d, &desc, &targets[count].pipeline) ==
                   OPTICS_GFX_OK);
        ++count;
    }
    OT_REQUIRE(count > 0);
    optics_gfx_target *invalid = nullptr;
    OT_EXPECT(make_depth(d, OPTICS_GFX_FORMAT_RGBA8_UNORM, &invalid) ==
              OPTICS_GFX_ERROR_UNSUPPORTED);
    OT_EXPECT(invalid == nullptr);
    interleaved_target(d, surface, targets[0].format);

    /* Churn: each frame draws from a fresh vertex buffer into a pass
     * with a fresh depth target, then releases both immediately after
     * present — while the batch referencing them may still be in
     * flight. Deferred destruction must keep those references valid. */
    for (uint32_t i = 0; i < CHURN_FRAMES; ++i) {
        const size_t index = i % count;
        optics_gfx_buffer *vb = make_triangle_vb(d);
        OT_REQUIRE(vb != nullptr);
        optics_gfx_target *depth = nullptr;
        OT_REQUIRE(make_depth(d, targets[index].format, &depth) == OPTICS_GFX_OK);
        OT_REQUIRE(depth != nullptr);

        optics_gfx_frame *frame = nullptr;
        OT_REQUIRE(optics_gfx_surface_begin_frame(surface, nullptr, &frame) == OPTICS_GFX_OK);
        optics_gfx_frame_prepare_target(frame, depth);
        optics_gfx_pass_attachment color = {
            .load_op = OPTICS_GFX_LOAD_CLEAR,
            .store_op = OPTICS_GFX_STORE_STORE,
            .clear_color = {0.0f, 0.0f, 0.0f, 1.0f},
        };
        optics_gfx_pass_depth_attachment depth_att = {
            .view = optics_gfx_target_vk_view(depth),
            .format = targets[index].vk,
            .load_op = OPTICS_GFX_LOAD_CLEAR,
            .store_op = OPTICS_GFX_STORE_DONT_CARE,
            .clear_depth = 1.0f,
        };
        optics_gfx_pass_desc pass = {
            .type = OPTICS_GFX_TYPE_PASS_DESC,
            .color_attachment_count = 1,
            .color_attachments = &color,
            .depth = &depth_att,
        };
        optics_gfx_frame_begin_pass(frame, &pass);
        optics_gfx_frame_set_viewport(frame,
                                      &(optics_gfx_frame_set_viewport_opts){.x = 0.0f,
                                                                            .y = 0.0f,
                                                                            .width = (float)SURF_W,
                                                                            .height = (float)SURF_H,
                                                                            .min_depth = 0.0f,
                                                                            .max_depth = 1.0f});
        optics_gfx_frame_set_scissor(frame, &(optics_gfx_frame_set_scissor_opts){
                                                .x = 0, .y = 0, .width = SURF_W, .height = SURF_H});

        VkCommandBuffer cmd = optics_gfx_frame_vk_command_buffer(frame);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          optics_gfx_graphics_pipeline_vk_pipeline(targets[index].pipeline));
        VkBuffer vkb = optics_gfx_buffer_vk_buffer(vb);
        VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &vkb, &offset);
        vkCmdDraw(cmd, 3, 1, 0, 0);

        optics_gfx_frame_end_pass(frame);
        OT_EXPECT(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);

        optics_gfx_buffer_release(vb);
        optics_gfx_target_release(depth);
    }

    /* Release-without-frame: zombies parked after the last submission
     * must be destroyed by device teardown (drain path). */
    optics_gfx_buffer *stray_buf = make_triangle_vb(d);
    OT_EXPECT(stray_buf != nullptr);
    optics_gfx_buffer_release(stray_buf);
    optics_gfx_target *stray_depth = nullptr;
    OT_EXPECT(make_depth(d, targets[0].format, &stray_depth) == OPTICS_GFX_OK);
    OT_EXPECT(stray_depth != nullptr);
    optics_gfx_target_release(stray_depth);

    for (size_t i = 0; i < count; ++i)
        optics_gfx_graphics_pipeline_release(targets[i].pipeline);
    optics_gfx_surface_release(surface);
    optics_gfx_device_release(d);
    return OT_REPORT();
}
