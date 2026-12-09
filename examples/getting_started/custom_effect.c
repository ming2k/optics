/*
 * custom_effect — write your own image-domain effect on the gfx seams.
 *
 * This is the extension path a caller takes when they want a surface look of
 * their own (a tinted lens, a frost, an optical surface) without forking the
 * library. gfx ships mechanism — a bindless heap, compute pipelines, deferred
 * passes, a push-constant budget — and publishes a shader-visible contract.
 * The look lives in your shader.
 *
 * The effect here is deliberately trivial (a warm tint that lifts contrast) so
 * the *structure* is what you copy:
 *
 *   1. capture the backdrop into a render-target image with a canvas pass;
 *   2. blur it with the reusable Dual-Kawase filter (a deferred pass);
 *   3. register your own compute pass that reads the blurred capture and
 *      writes your output — the pass is pruned if nothing samples it;
 *   4. require the pass so its dispatches are actually built;
 *   5. composite the result and read the frame back to a PPM.
 *
 * Teaches:
 *   - the published bindless contract:
 *     `#include <optics/gfx/shaders/optics_gfx_bindless.slang>` in your shader,
 *     `optics_gfx_image_bindless_handle` / `..._bindless_storage_handle` on the
 *     host, and `OPTICS_GFX_PUSH_CONSTANT_BYTES` as the budget you may size to;
 *   - `optics_gfx_frame_register_pass` — how a custom operator joins the
 *     frame's plan so an unsampled pass costs no GPU time (ADR-0147);
 *   - the deferred-effect rule: compute cannot be recorded inside a render
 *     pass, so custom work lands at a pass boundary.
 *
 * Key gfx APIs: optics_gfx_compute_pipeline_create, optics_gfx_compute_dispatch,
 *   optics_gfx_frame_register_pass, optics_gfx_frame_require_pass,
 *   optics_gfx_blur_filter_apply, optics_gfx_canvas_begin/end,
 *   optics_gfx_surface_read_pixels.
 *
 * Build (Meson runs `optics-sc`, exactly as your own build would):
 *   meson setup build -Dexamples=true && meson compile -C build
 *   ./build/examples/getting_started/custom_effect /tmp/custom_effect.ppm
 */
#include <optics/gfx.h>
#include <optics/gfx/compute.h>
#include <optics/gfx/vulkan.h>

#include <stdalign.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The shader artifact: optics-sc reflected the push block, the workgroup size and
 * the storage format into this header, and it #embeds the SPIR-V that sits next
 * to it. Nothing below re-types a layout the shader already declared (ADR-0197). */
#include "custom_effect.comp.shader.h"

#define W 480u
#define H 320u
#define BYTES ((size_t)W * H * 4u)
/* The effect writes into an 8-bit storage image, so the pipeline uses the
 * rgba8 variant of the bindless header (no OPTICS_GFX_BINDLESS_STORAGE_RGBA16F). */

/* The push block is the shader's own struct, generated from reflection:
 * `custom_effect_comp_push`, with `static_assert`s on its size and every field
 * offset. A renamed or reordered field in the .slang file fails the C build. */
typedef custom_effect_comp_push custom_push;

static_assert(sizeof(custom_push) <= OPTICS_GFX_PUSH_CONSTANT_BYTES,
              "custom_push must fit the published push-constant budget");

/* What the deferred pass replays. Copied into the frame's plan arena, so this
 * may live on the caller's stack. */
typedef struct custom_pass_params {
    optics_gfx_compute_pipeline *pipeline; /* borrowed; outlives the frame */
    custom_push push;
} custom_pass_params;

static void custom_pass_record(void *params, VkCommandBuffer cmd) {
    const custom_pass_params *p = params;
    if (!p || cmd == VK_NULL_HANDLE)
        return;
    /* One workgroup covers the whole image; group counts follow the contract
     * that the shader's numthreads(8, 8) tiles the extent. */
    optics_gfx_compute_dispatch(&(optics_gfx_compute_dispatch_opts){
        .cmd = cmd,
        .pipeline = p->pipeline,
        .push_constants = &p->push,
        .push_bytes = sizeof(p->push),
        .group_x =
            (p->push.width + CUSTOM_EFFECT_COMP_WORKGROUP_X - 1u) / CUSTOM_EFFECT_COMP_WORKGROUP_X,
        .group_y =
            (p->push.height + CUSTOM_EFFECT_COMP_WORKGROUP_Y - 1u) / CUSTOM_EFFECT_COMP_WORKGROUP_Y,
        .group_z = 1u,
    });
}

/* One place that turns a failure into a readable line: gfx keeps the message in
 * a thread-local slot, so this asks for it rather than guessing. */
static void report(const char *what, optics_gfx_result r) {
    optics_gfx_error_info ei;
    optics_gfx_get_last_error(&ei);
    fprintf(stderr, "%s -> %s\n  %s\n", what, optics_gfx_result_string(r),
            ei.message ? ei.message : "(no info)");
}

static optics_gfx_image *make_image(optics_gfx_device *d, optics_gfx_image_usage usage) {
    optics_gfx_image *img = nullptr;
    optics_gfx_result r =
        optics_gfx_image_create(d,
                                &(optics_gfx_image_desc){.type = OPTICS_GFX_TYPE_IMAGE_DESC,
                                                         .width = W,
                                                         .height = H,
                                                         .format = OPTICS_GFX_FORMAT_RGBA8_UNORM,
                                                         .usage = usage},
                                &img);
    if (r != OPTICS_GFX_OK) {
        report("image_create", r);
        return nullptr;
    }
    return img;
}

static bool write_ppm(const char *path, const uint8_t *px, uint32_t w, uint32_t h) {
    FILE *f = fopen(path, "wb");
    if (!f)
        return false;
    bool written = fprintf(f, "P6\n%u %u\n255\n", w, h) >= 0;
    for (uint32_t y = 0; written && y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
            const uint8_t *p = px + ((size_t)y * w + x) * 4u;
            if (fwrite(p, 1, 3, f) != 3) {
                written = false;
                break;
            }
        }
    }
    return fclose(f) == 0 && written;
}

int main(int argc, char **argv) {
    const char *out_path = argc > 1 ? argv[1] : "custom_effect.ppm";
    int status = EXIT_FAILURE;
    optics_gfx_device *device = nullptr;
    optics_gfx_surface *surface = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    optics_gfx_image *capture = nullptr;
    optics_gfx_image *effect_out = nullptr;
    optics_gfx_blur_filter *blur = nullptr;
    optics_gfx_shader_module *module = nullptr;
    optics_gfx_compute_pipeline *pipeline = nullptr;
    uint8_t *px = nullptr;

    optics_gfx_device_desc ddesc = {
        .type = OPTICS_GFX_TYPE_DEVICE_DESC,
        .log = optics_gfx_console_logger,
        .validation = OPTICS_GFX_VALIDATION_AUTO,
        .headless = true,
        .frames_in_flight = 1,
    };
    optics_gfx_result r = optics_gfx_device_create(&ddesc, &device);
    if (r != OPTICS_GFX_OK) {
        report("device_create", r);
        goto cleanup;
    }

    /* Readback needs a non-exportable offscreen surface, which is an
     * extension descriptor rather than a field (optics_gfx_surface_readback_desc). */
    optics_gfx_surface_readback_desc readback = OPTICS_GFX_SURFACE_READBACK_DESC_INIT;
    readback.require_readback = true;
    r = optics_gfx_surface_create(
        device,
        &(optics_gfx_surface_desc){
            .type = OPTICS_GFX_TYPE_SURFACE_DESC, .next = &readback, .width = W, .height = H},
        &surface);
    if (r != OPTICS_GFX_OK) {
        report("surface_create", r);
        goto cleanup;
    }

    r = optics_gfx_canvas_create(
        &(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC, .surface = surface},
        &canvas);
    if (r != OPTICS_GFX_OK) {
        report("canvas_create", r);
        goto cleanup;
    }

    /* 1. Backdrop capture target, and the blur that prepares it. */
    capture = make_image(device, OPTICS_GFX_IMAGE_USAGE_RENDER_TARGET);
    if (!capture)
        goto cleanup;
    effect_out = make_image(device, OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE);
    if (!effect_out)
        goto cleanup;
    r = optics_gfx_blur_filter_create(device, &blur);
    if (r != OPTICS_GFX_OK) {
        report("blur_filter_create", r);
        goto cleanup;
    }

    /* 2. Your shader module, then your pipeline. The module is the bytecode plus
     *    everything optics-sc reflected from it; CUSTOM_EFFECT_COMP_MODULE_DESC
     *    is that description as a constant, so nothing here is re-typed. */
    r = optics_gfx_shader_module_create(
        &(optics_gfx_shader_module_desc)CUSTOM_EFFECT_COMP_MODULE_DESC, &module);
    if (r != OPTICS_GFX_OK) {
        report("shader_module_create", r);
        goto cleanup;
    }

    r = optics_gfx_compute_pipeline_create(device,
                                           &(optics_gfx_compute_pipeline_desc){
                                               .type = OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC,
                                               .module = module,
                                           },
                                           &pipeline);
    if (r != OPTICS_GFX_OK) {
        report("compute_pipeline_create", r);
        goto cleanup;
    }

    /* The pipeline retained the module, and the deferred pass is about to name
     * it, so this reference stays ours until cleanup. */

    optics_gfx_frame *frame = nullptr;
    r = optics_gfx_surface_begin_frame(surface, nullptr, &frame);
    if (r != OPTICS_GFX_OK) {
        report("begin_frame", r);
        goto cleanup;
    }

    /* 3a. Capture: a canvas pass drawing into `capture`. Opaque, so the blur
     *     has hard edges to soften. */
    {
        optics_gfx_color bg = optics_gfx_color_rgba(18, 22, 34, 255);
        r = optics_gfx_canvas_begin(
            canvas,
            &(optics_gfx_canvas_pass_desc){
                .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                .frame = frame,
                .attachment = {.kind = OPTICS_GFX_CANVAS_ATTACHMENT_IMAGE, .image = capture},
                .clear_color = &bg});
        if (r != OPTICS_GFX_OK) {
            report("canvas_begin(capture)", r);
            goto cleanup;
        }
        for (int i = 0; i < 6; ++i) {
            float x = 30.0f + (float)i * 74.0f;
            optics_gfx_brush b = optics_gfx_brush_solid(optics_gfx_color_rgba_premul(
                (uint8_t)(40 + i * 30), (uint8_t)(200 - i * 20), (uint8_t)(120 + i * 18), 255));
            optics_gfx_geometry g = optics_gfx_geom_rrect(
                (optics_gfx_rect){x, 60.0f + (float)(i % 3) * 70.0f, 60.0f, 60.0f},
                optics_gfx_corner_radii_uniform(14.0f), 0.0f);
            optics_gfx_canvas_draw_geometry(
                canvas, &(optics_gfx_canvas_draw_geometry_opts){.geom = &g, .brush = &b});
        }
        r = optics_gfx_canvas_end(canvas);
        if (r != OPTICS_GFX_OK) {
            report("canvas_end(capture)", r);
            goto cleanup;
        }
    }

    /* 3b. Blur it. `apply` only *registers* the pyramid (ADR-0147). */
    optics_gfx_image *blurred = nullptr;
    optics_gfx_effect_blur_desc bd = OPTICS_GFX_EFFECT_BLUR_DESC_INIT;
    bd.input = capture;
    bd.sigma = 8.0f;
    r = optics_gfx_blur_filter_apply(
        blur, &(optics_gfx_blur_filter_apply_opts){.frame = frame, .desc = &bd, .out = &blurred});
    if (r != OPTICS_GFX_OK) {
        report("blur_filter_apply", r);
        goto cleanup;
    }

    /* 3c. Register your own pass. Naming the blur's output as an input is what
     *     orders the two passes; naming the token is what lets pruning treat
     *     this pass as required by whatever consumes it. */
    optics_gfx_deferred_token *tint_token = nullptr;
    {
        custom_push push = {
            .input_handle = (uint32_t)optics_gfx_image_bindless_handle(blurred),
            .sampler_handle = (uint32_t)optics_gfx_device_default_sampler_handle(device),
            .output_handle = (uint32_t)optics_gfx_image_bindless_storage_handle(effect_out),
            .tint_r = 1.00f,
            .tint_g = 0.62f,
            .tint_b = 0.30f,
            .strength = 0.55f,
            .width = W,
            .height = H,
        };
        /* The parameters are copied into the frame's plan arena, so `params`
         * may be a stack temporary. */
        custom_pass_params params = {.pipeline = pipeline, .push = push};
        optics_gfx_deferred_pass_desc pass = OPTICS_GFX_DEFERRED_PASS_DESC_INIT;
        pass.record = custom_pass_record;
        pass.params = &params;
        pass.params_size = sizeof(params);
        pass.label = "custom.tint";
        /* Declaring the shader to the pass is what makes a storage-format
         * mismatch a named error at registration instead of a black frame:
         * gfx compares `module->info.storage_format` with every output image. */
        pass.module = module;
        pass.inputs[0] = blurred;
        pass.input_count = 1u;
        pass.outputs[0] = effect_out;
        pass.output_count = 1u;
        r = optics_gfx_frame_register_pass(frame, &pass, &tint_token);
        if (r != OPTICS_GFX_OK) {
            report("frame_register_pass", r);
            goto cleanup;
        }
    }

    /* 3d. Require it: without this, nothing samples `effect_out` before submit
     *     and the whole chain — blur included — is pruned as dead work. */
    r = optics_gfx_frame_require_pass(frame, tint_token);
    if (r != OPTICS_GFX_OK) {
        report("frame_require_pass", r);
        goto cleanup;
    }

    /* 4. Composite to the surface and present. */
    {
        optics_gfx_color black = optics_gfx_color_rgba(0, 0, 0, 255);
        r = optics_gfx_canvas_begin(
            canvas, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                   .frame = frame,
                                                   .clear_color = &black});
        if (r != OPTICS_GFX_OK) {
            report("canvas_begin(composite)", r);
            goto cleanup;
        }
        optics_gfx_canvas_draw_image(canvas, effect_out,
                                     (optics_gfx_rect){0, 0, (float)W, (float)H}, nullptr);
        r = optics_gfx_canvas_end(canvas);
        if (r != OPTICS_GFX_OK) {
            report("canvas_end(composite)", r);
            goto cleanup;
        }
    }

    r = optics_gfx_frame_submit(frame);
    if (r != OPTICS_GFX_OK) {
        report("frame_submit", r);
        goto cleanup;
    }
    r = optics_gfx_frame_present(frame);
    if (r != OPTICS_GFX_OK) {
        report("frame_present", r);
        goto cleanup;
    }

    px = malloc(BYTES);
    if (!px) {
        fprintf(stderr, "could not allocate readback buffer\n");
        goto cleanup;
    }
    r = optics_gfx_surface_read_pixels(surface, px, BYTES);
    if (r != OPTICS_GFX_OK) {
        report("surface_read_pixels", r);
        goto cleanup;
    }
    if (!write_ppm(out_path, px, W, H)) {
        fprintf(stderr, "could not write %s\n", out_path);
        goto cleanup;
    }
    printf("wrote %s (%ux%u) — capture -> blur -> custom tint pass -> composite\n", out_path, W, H);
    status = EXIT_SUCCESS;

cleanup:
    free(px);
    /* Releasing the surface ends an unfinished recording or drains a
     * submitted frame before its borrowed resources are released. */
    optics_gfx_canvas_release(canvas);
    optics_gfx_surface_release(surface);
    optics_gfx_compute_pipeline_release(pipeline);
    optics_gfx_shader_module_release(module);
    optics_gfx_blur_filter_release(blur);
    optics_gfx_image_release(effect_out);
    optics_gfx_image_release(capture);
    optics_gfx_device_release(device);
    return status;
}
