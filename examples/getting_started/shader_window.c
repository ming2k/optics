/*
 * shader_window — a fragment shader you can edit, running in a real window.
 *
 * Every other starter draws vectors (`canvas_window`) or UI (`hello_app`), or
 * runs headless (`custom_effect`). This one is the missing shape: a full-screen
 * fragment shader whose only inputs are the frame's extent, a clock, and the
 * pointer, composited into the window every frame.
 *
 * Structure, in the order the frame loop calls it:
 *
 *   1. `start` builds the pipeline. Its `color_format` comes from
 *      `optics_gfx_frame_get_target_info`, so the pipeline always matches the
 *      swapchain the compositor actually gave us — including an HDR container or
 *      an RGB10A2 surface (ADR-0200). No hard-coded BGRA8.
 *   2. `prepare` runs at the frame's pass boundary, before the canvas. It draws
 *      one triangle straight into the frame's default attachment, which is the
 *      image that gets presented.
 *   3. There is no `record` callback. The shader *is* the frame; a canvas pass on
 *      top would only clear it again. `no_clear` is therefore set, so gfx does not
 *      wipe what `prepare` drew.
 *
 * The shader pair lives in `shaders/`:
 *
 *   shader_window.vert.slang — a full-screen triangle from SV_VertexID, no
 *                              vertex buffer, no vertex inputs.
 *   shader_window.frag.slang — the part you edit. Edit it, rebuild, rerun.
 *
 * `optics-sc` compiles both at build time (never at runtime, ADR-0156) and
 * reflects the push block into `*_PUSH_OFFSET_*` macros plus a `static_assert`
 * on its size and every offset. `shader_window_frag_push` below is that
 * reflected struct; a field renamed or reordered in the .slang file fails the C
 * build rather than silently feeding the GPU the wrong floats.
 *
 * Time is read from `optics_window_now_ns`, the clock the frame loop paces
 * against, not counted in frames: the shader runs at the same speed on a 60 Hz
 * and a 144 Hz display.
 *
 * Controls: Esc closes the window.
 */
#include <optics/gfx/canvas.h>
#include <optics/gfx/vulkan.h>
#include <optics/window.h>

#include <stdalign.h>
#include <stdbool.h>
#include <stdio.h>

/* Generated headers: the bytecode (`#embed`ed), the reflected module
 * descriptors, and — from the fragment stage only — the reflected push block.
 * The vertex stage is compiled with `--no-push-struct`: it mirrors the extent,
 * not the layout, so there is exactly one C struct to keep in step. */
#include "shader_window.frag.shader.h"
#include "shader_window.vert.shader.h"

/* A graphics pipeline has ONE layout for both stages, so the two push blocks
 * must have the same extent. The reflected constants are the authority on that;
 * the assertion is what makes a mismatch a build error instead of a black frame
 * at run time. */
static_assert(SHADER_WINDOW_VERT_PUSH_BYTES == SHADER_WINDOW_FRAG_PUSH_BYTES,
              "vertex and fragment push blocks must agree; a graphics pipeline has one layout");
static_assert(sizeof(shader_window_frag_push) == SHADER_WINDOW_FRAG_PUSH_BYTES,
              "shader_window_frag_push drifted from the shader's reflected block");

typedef struct shader_window_state {
    optics_gfx_shader_module *vertex;
    optics_gfx_shader_module *fragment;
    optics_gfx_graphics_pipeline *pipeline;
    /* The format the pipeline was built for. If the surface ever reports a
     * different one (a resize that renegotiates the container), the loop
     * rebuilds rather than drawing with a stale pipeline. */
    optics_gfx_format pipeline_format;

    int64_t start_ns; /* optics_window_now_ns at start; the shader's time zero */
    float pointer_x;  /* pointer position, in the shader's aspect-corrected units */
    float pointer_y;
} shader_window_state;

/* Error reporting through gfx's thread-local slot: one place that turns a
 * failure into a line a human can act on. */
static void report(const char *what, optics_gfx_result r) {
    optics_gfx_error_info info;
    optics_gfx_get_last_error(&info);
    fprintf(stderr, "%s -> %s\n  %s\n", what, optics_gfx_result_string(r),
            info.message ? info.message : "(no info)");
}

static void pipeline_destroy(shader_window_state *app) {
    if (app->pipeline) {
        optics_gfx_graphics_pipeline_release(app->pipeline);
        app->pipeline = nullptr;
    }
    app->pipeline_format = OPTICS_GFX_FORMAT_UNDEFINED;
}

/* Build (or rebuild) the pipeline for `format`. Both modules are already loaded;
 * only the target format can change under us. */
static bool pipeline_create(shader_window_state *app, optics_gfx_device *device,
                            optics_gfx_format format) {
    pipeline_destroy(app);
    optics_gfx_graphics_pipeline_desc desc = OPTICS_GFX_GRAPHICS_PIPELINE_DESC_INIT;
    desc.vertex_module = app->vertex;
    desc.fragment_module = app->fragment;
    desc.topology = OPTICS_GFX_TOPOLOGY_TRIANGLE_LIST;
    desc.cull = OPTICS_GFX_CULL_NONE;
    desc.blend = OPTICS_GFX_BLEND_PRESET_NONE; /* the shader writes every pixel */
    desc.depth = OPTICS_GFX_DEPTH_NONE;
    desc.color_format = format;
    desc.depth_format = OPTICS_GFX_FORMAT_UNDEFINED;
    optics_gfx_result r = optics_gfx_graphics_pipeline_create(device, &desc, &app->pipeline);
    if (r != OPTICS_GFX_OK) {
        report("graphics_pipeline_create", r);
        return false;
    }
    app->pipeline_format = format;
    return true;
}

static bool on_start(optics_gfx_device *device, void *user) {
    shader_window_state *app = user;
    app->start_ns = optics_window_now_ns();
    optics_gfx_result r = optics_gfx_shader_module_create(
        &(optics_gfx_shader_module_desc)SHADER_WINDOW_VERT_MODULE_DESC, &app->vertex);
    if (r != OPTICS_GFX_OK) {
        report("shader_module_create(vertex)", r);
        return false;
    }
    r = optics_gfx_shader_module_create(
        &(optics_gfx_shader_module_desc)SHADER_WINDOW_FRAG_MODULE_DESC, &app->fragment);
    if (r != OPTICS_GFX_OK) {
        report("shader_module_create(fragment)", r);
        return false;
    }
    /* The pipeline itself waits for the first frame: the target format is a
     * negotiation result that only exists once a frame is running. */
    return true;
}

static void on_stop(optics_gfx_device *device, void *user) {
    shader_window_state *app = user;
    (void)device;
    pipeline_destroy(app);
    optics_gfx_shader_module_release(app->vertex);
    optics_gfx_shader_module_release(app->fragment);
}

/* Draw one full-screen triangle into the frame's default attachment. */
static void on_prepare(optics_gfx_frame *frame, optics_gfx_canvas *canvas,
                       optics_gfx_device *device, float scale, void *user) {
    (void)canvas;
    (void)scale;
    shader_window_state *app = user;

    /* The recording context describes its own target (ADR-0200). These are
     * device pixels and the negotiated container — the two facts that decide
     * both the viewport and the pipeline state. */
    optics_gfx_frame_target_info target;
    optics_gfx_frame_get_target_info(frame, &target);

    if (app->pipeline == nullptr || app->pipeline_format != target.format) {
        if (!pipeline_create(app, device, target.format))
            return;
    }

    optics_gfx_pass_attachment color = {
        .load_op = OPTICS_GFX_LOAD_CLEAR,
        .store_op = OPTICS_GFX_STORE_STORE,
        .clear_color = {0.0f, 0.0f, 0.0f, 1.0f},
    };
    optics_gfx_pass_desc pass = {
        .type = OPTICS_GFX_TYPE_PASS_DESC,
        .color_attachment_count = 1,
        .color_attachments = &color,
        .label = "shader_window.fragment",
    };
    optics_gfx_frame_begin_pass(frame, &pass);
    optics_gfx_frame_set_viewport(frame, &(optics_gfx_frame_set_viewport_opts){
                                             .width = (float)target.width,
                                             .height = (float)target.height,
                                             .max_depth = 1.0f,
                                         });
    optics_gfx_frame_set_scissor(frame, &(optics_gfx_frame_set_scissor_opts){
                                            .width = target.width, .height = target.height});

    /* The reflected push block, filled from the frame's own clock and pointer.
     * `aspect` keeps circles round when the window is not; the shader does not
     * have to know the window ratio. */
    shader_window_frag_push push = {
        .resolution = {(float)target.width, (float)target.height},
        .aspect = target.height > 0u ? (float)target.width / (float)target.height : 1.0f,
        .time = (float)((double)(optics_window_now_ns() - app->start_ns) * 1e-9),
        .pointer = {app->pointer_x, app->pointer_y},
    };
    optics_gfx_graphics_pipeline_bind(frame, &(optics_gfx_graphics_pipeline_bind_opts){
                                                 .pipeline = app->pipeline,
                                                 .push_constants = &push,
                                                 .push_bytes = sizeof push,
                                             });
    vkCmdDraw(optics_gfx_frame_vk_command_buffer(frame), 3, 1, 0, 0);
    optics_gfx_frame_end_pass(frame);

    /* Keep the frame loop at its active cadence while the animation runs. This
     * is the only thing that keeps the window repainting from a `prepare`-only
     * host: without it the loop drops to its idle rate and the shader freezes. */
    optics_window_request_animation_frame();
}

static optics_window_event_disposition on_event(optics_window_event *ev, void *user) {
    shader_window_state *app = user;
    if (ev->type == OPTICS_WINDOW_EVENT_POINTER_MOVE) {
        int32_t w = 1;
        int32_t h = 1;
        (void)optics_window_get_geometry(&w, &h);
        /* Map logical pointer coordinates into the shader's [-1, 1] square,
         * corrected for the same aspect the push block reports. */
        const float nx = (float)ev->pointer.x / (float)(w > 0 ? w : 1);
        const float ny = (float)ev->pointer.y / (float)(h > 0 ? h : 1);
        const float aspect = (float)(w > 0 ? w : 1) / (float)(h > 0 ? h : 1);
        app->pointer_x = (nx - 0.5f) * 2.0f * aspect;
        app->pointer_y = (ny - 0.5f) * -2.0f;
    } else if (ev->type == OPTICS_WINDOW_EVENT_KEY && ev->keyboard.pressed &&
               ev->keyboard.key == OPTICS_WINDOW_KEY_ESCAPE) {
        optics_window_close();
    }
    return OPTICS_WINDOW_EVENT_PASS;
}

int main(void) {
    shader_window_state app = {};
    return optics_window_run(&(optics_window_opts){
        .title = "Optics — Shader Window",
        .app_id = "org.optics.getting-started.shader-window",
        .width = 960,
        .height = 600,
        .start = on_start,
        .stop = on_stop,
        .prepare = on_prepare,
        .on_event = on_event,
        .user = &app,
        /* `prepare` drew the frame; a canvas pass on top would clear it. */
        .no_clear = true,
    });
}
