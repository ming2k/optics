/*
 * shader_window_pixels — prove the `shader_window` starter really shades.
 *
 * The starter draws into a live window, which no automated layer can see. This
 * test runs the *same two shader artifacts* through the same public sequence
 * (`optics_gfx_frame_get_target_info` → pipeline → pass → draw → readback) on a
 * headless surface, and asserts the properties that distinguish "the fragment
 * shader ran" from "the attachment was cleared":
 *
 *   - the image is not a constant: several sampled pixels differ from each
 *     other, so the field is actually evaluated per pixel;
 *   - it is not black: the palette lands in the mid range;
 *   - `time` reaches the shader: advancing the push block's clock changes the
 *     readback, which catches a push block that is declared but never bound;
 *   - `pointer` reaches the shader: moving it changes the readback too.
 *
 * The last two are the assertions that would fail if the example regressed to a
 * hard-coded clear or a mis-sized push layout, which is the failure mode the
 * generated `static_assert`s cannot see at run time.
 *
 * The artifacts are the `shader_window` starter's own: the example's meson
 * target compiles them once, and this test reuses those generated headers
 * through `sw_shaders`, so the shader the test exercises is byte-for-byte the
 * shader the example ships. It is registered in the integration suite because it
 * needs a Vulkan device.
 */
#include "gfx_test.h"
#include "optics_test.h"
#include <optics/gfx.h>
#include <optics/gfx/vulkan.h>

#include <stdalign.h>
#include <stdlib.h>
#include <string.h>

#include "shader_window.frag.shader.h"
#include "shader_window.vert.shader.h"

#define W 64u
#define H 48u
#define BYTES ((size_t)W * H * 4u)

static_assert(SHADER_WINDOW_VERT_PUSH_BYTES == SHADER_WINDOW_FRAG_PUSH_BYTES,
              "the two stages must declare the same push extent");
static_assert(sizeof(shader_window_frag_push) == SHADER_WINDOW_FRAG_PUSH_BYTES,
              "the example's push struct must match the reflected block");

/* Render one frame with the given push block and return the readback. The caller
 * owns the buffer. Returns nullptr on a failed step, after reporting it. */
static uint8_t *render_once(optics_gfx_device *d, optics_gfx_surface *s,
                            optics_gfx_graphics_pipeline *pipeline, shader_window_frag_push push) {
    optics_gfx_frame *frame = nullptr;
    if (optics_gfx_surface_begin_frame(s, nullptr, &frame) != OPTICS_GFX_OK)
        return nullptr;

    optics_gfx_frame_target_info target;
    optics_gfx_frame_get_target_info(frame, &target);

    optics_gfx_pass_attachment color = {
        .load_op = OPTICS_GFX_LOAD_CLEAR,
        .store_op = OPTICS_GFX_STORE_STORE,
        .clear_color = {0.0f, 0.0f, 0.0f, 1.0f},
    };
    optics_gfx_pass_desc pass = {
        .type = OPTICS_GFX_TYPE_PASS_DESC,
        .color_attachment_count = 1,
        .color_attachments = &color,
        .label = "shader_window_pixels",
    };
    optics_gfx_frame_begin_pass(frame, &pass);
    optics_gfx_frame_set_viewport(frame, &(optics_gfx_frame_set_viewport_opts){
                                             .width = (float)target.width,
                                             .height = (float)target.height,
                                             .max_depth = 1.0f,
                                         });
    optics_gfx_frame_set_scissor(frame, &(optics_gfx_frame_set_scissor_opts){
                                            .width = target.width, .height = target.height});
    optics_gfx_graphics_pipeline_bind(frame, &(optics_gfx_graphics_pipeline_bind_opts){
                                                 .pipeline = pipeline,
                                                 .push_constants = &push,
                                                 .push_bytes = sizeof push,
                                             });
    vkCmdDraw(optics_gfx_frame_vk_command_buffer(frame), 3, 1, 0, 0);
    optics_gfx_frame_end_pass(frame);

    if (optics_gfx_frame_submit(frame) != OPTICS_GFX_OK)
        return nullptr;
    if (optics_gfx_frame_present(frame) != OPTICS_GFX_OK)
        return nullptr;

    uint8_t *px = malloc(BYTES);
    if (!px)
        return nullptr;
    if (optics_gfx_surface_read_pixels(s, px, BYTES) != OPTICS_GFX_OK) {
        free(px);
        return nullptr;
    }
    (void)d;
    return px;
}

/* Number of bytes that differ between two readbacks. */
static size_t pixel_delta(const uint8_t *a, const uint8_t *b) {
    size_t changed = 0;
    for (size_t i = 0; i < BYTES; i += 4u) {
        if (a[i] != b[i] || a[i + 1] != b[i + 1] || a[i + 2] != b[i + 2])
            changed++;
    }
    return changed;
}

int main(void) {
    optics_gfx_device *d = optics_gfx_test_make_headless_device();
    if (!d) {
        fprintf(stderr, "shader_window_pixels: no Vulkan device; skipping\n");
        OT_SKIP("no Vulkan device");
    }

    optics_gfx_surface *s = nullptr;
    {
        optics_gfx_surface_readback_desc rb = OPTICS_GFX_SURFACE_READBACK_DESC_INIT;
        rb.require_readback = true;
        optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
        sd.next = &rb;
        sd.width = W;
        sd.height = H;
        OT_REQUIRE(optics_gfx_surface_create(d, &sd, &s) == OPTICS_GFX_OK);
    }

    optics_gfx_shader_module *vertex =
        optics_gfx_test_make_module(&(optics_gfx_shader_module_desc)SHADER_WINDOW_VERT_MODULE_DESC);
    optics_gfx_shader_module *fragment =
        optics_gfx_test_make_module(&(optics_gfx_shader_module_desc)SHADER_WINDOW_FRAG_MODULE_DESC);
    OT_REQUIRE(vertex != nullptr);
    OT_REQUIRE(fragment != nullptr);

    /* The pipeline's format comes from the frame, never from a constant — the
     * same rule the starter itself follows. The probe frame is completed (not
     * abandoned: abandon only accepts a submitted frame) so the next
     * begin_frame gets a free slot. */
    optics_gfx_frame *probe_frame = nullptr;
    OT_REQUIRE(optics_gfx_surface_begin_frame(s, nullptr, &probe_frame) == OPTICS_GFX_OK);
    optics_gfx_frame_target_info target;
    optics_gfx_frame_get_target_info(probe_frame, &target);
    OT_EXPECT(target.width == W && target.height == H);
    OT_EXPECT(target.format != OPTICS_GFX_FORMAT_UNDEFINED);
    OT_REQUIRE(optics_gfx_frame_submit(probe_frame) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_frame_present(probe_frame) == OPTICS_GFX_OK);

    optics_gfx_graphics_pipeline_desc pd = OPTICS_GFX_GRAPHICS_PIPELINE_DESC_INIT;
    pd.vertex_module = vertex;
    pd.fragment_module = fragment;
    pd.topology = OPTICS_GFX_TOPOLOGY_TRIANGLE_LIST;
    pd.cull = OPTICS_GFX_CULL_NONE;
    pd.blend = OPTICS_GFX_BLEND_PRESET_NONE;
    pd.depth = OPTICS_GFX_DEPTH_NONE;
    pd.color_format = target.format;
    pd.depth_format = OPTICS_GFX_FORMAT_UNDEFINED;

    optics_gfx_graphics_pipeline *pipeline = nullptr;
    OT_REQUIRE(optics_gfx_graphics_pipeline_create(d, &pd, &pipeline) == OPTICS_GFX_OK);

    const shader_window_frag_push base = {
        .resolution = {(float)W, (float)H},
        .aspect = (float)W / (float)H,
        .time = 0.75f,
        .pointer = {0.0f, 0.0f},
    };

    uint8_t *first = render_once(d, s, pipeline, base);
    OT_REQUIRE(first != nullptr);

    /* --- Not a constant, not black. --- */
    {
        size_t distinct = 0;
        for (size_t i = 4u; i < BYTES; i += 4u) {
            if (memcmp(first, first + i, 3u) != 0)
                distinct++;
        }
        OT_EXPECT(distinct > (size_t)W * H / 4u);

        uint64_t sum = 0;
        for (size_t i = 0; i < BYTES; i += 4u)
            sum += (uint64_t)first[i] + first[i + 1] + first[i + 2];
        const double mean = (double)sum / (double)((size_t)W * H * 3u);
        /* The cosine palette centres on 0.5; a cleared or uniformly saturated
         * image sits at 0 or 255. */
        OT_EXPECT(mean > 20.0 && mean < 235.0);
    }

    /* --- The clock reaches the shader. --- */
    {
        shader_window_frag_push later = base;
        later.time = base.time + 3.0f;
        uint8_t *second = render_once(d, s, pipeline, later);
        OT_REQUIRE(second != nullptr);
        const size_t changed = pixel_delta(first, second);
        OT_EXPECT(changed > (size_t)W * H / 8u);
        free(second);
    }

    /* --- The pointer reaches the shader. --- */
    {
        shader_window_frag_push moved = base;
        moved.pointer[0] = 0.6f;
        moved.pointer[1] = -0.4f;
        uint8_t *third = render_once(d, s, pipeline, moved);
        OT_REQUIRE(third != nullptr);
        const size_t changed = pixel_delta(first, third);
        OT_EXPECT(changed > (size_t)W * H / 8u);
        free(third);
    }

    free(first);
    optics_gfx_graphics_pipeline_release(pipeline);
    optics_gfx_shader_module_release(vertex);
    optics_gfx_shader_module_release(fragment);
    optics_gfx_surface_release(s);
    optics_gfx_device_release(d);
    return OT_REPORT();
}
