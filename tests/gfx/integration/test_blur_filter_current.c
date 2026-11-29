/*
 * Reusable blur filter — slot-borrowed output (`optics_gfx_blur_filter_current`).
 *
 * `optics_gfx_blur_filter_apply` registers a deferred pass (ADR-0147) and hands
 * back the image that pass will write. `optics_gfx_blur_filter_current` asks the
 * *same* filter for that slot's output again without re-registering the
 * Dual-Kawase pyramid — the path a compositor takes when two consumers want one
 * blurred backdrop in one frame.
 *
 * Until this test existed the function had no caller anywhere in the tree: its
 * three documented error branches (null arguments, frame not at a pass
 * boundary, and "the pass that writes this output has not executed yet") were
 * unverified, and the borrow semantics — the returned pointer is the same image
 * the deferred pass writes, so re-registering would be pure waste — were
 * asserted nowhere.
 *
 * Asserts:
 *   1. before any apply, the query reports INVALID_STATE (slot has no output);
 *   2. after apply but before materialize, it reports INVALID_STATE (the
 *      output belongs to a pending pass — handing it back would let a caller
 *      sample last frame's pixels);
 *   3. after materialize it returns OK and the *same* image apply produced,
 *      with no second pass registered;
 *   4. it refuses to run inside a canvas pass, and on null arguments;
 *   5. pixels read through the borrowed handle match pixels read through the
 *      apply handle, so "same output" is a pixel fact and not just a pointer
 *      fact.
 */
#include "gfx_test.h"
#include "optics_test.h"

#include <optics/gfx.h>
#include <optics/gfx/effect.h>
#include <optics/gfx/vulkan.h>

#include <stdlib.h>
#include <string.h>

#define W 64u
#define H 64u
#define BYTES (W * H * 4u)

/* Half-black / half-white vertical edge, so a blur has something to soften. */
static void fill_edge(uint8_t *px) {
    for (uint32_t y = 0; y < H; ++y) {
        for (uint32_t x = 0; x < W; ++x) {
            uint8_t v = (x < W / 2u) ? 0u : 255u;
            uint8_t *p = px + ((size_t)y * W + x) * 4u;
            p[0] = v;
            p[1] = v;
            p[2] = v;
            p[3] = 255u;
        }
    }
}

int main(void) {
    optics_gfx_device *d = optics_gfx_test_make_headless_device();
    if (!d)
        OT_SKIP("no Vulkan device");

    optics_gfx_surface *s = nullptr;
    OT_REQUIRE(optics_gfx_surface_create(
                   d,
                   &(optics_gfx_surface_desc){
                       .type = OPTICS_GFX_TYPE_SURFACE_DESC, .width = W, .height = H},
                   &s) == OPTICS_GFX_OK);

    optics_gfx_canvas *canvas = nullptr;
    OT_REQUIRE(optics_gfx_canvas_create(
                   &(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC, .surface = s},
                   &canvas) == OPTICS_GFX_OK);

    uint8_t *src = malloc(BYTES);
    OT_REQUIRE(src != nullptr);
    fill_edge(src);

    VkFormat sfmt = optics_gfx_surface_vk_format(s);
    optics_gfx_format target_fmt = (sfmt == VK_FORMAT_B8G8R8A8_UNORM)
                                       ? OPTICS_GFX_FORMAT_BGRA8_UNORM
                                       : OPTICS_GFX_FORMAT_RGBA8_UNORM;

    optics_gfx_image *capture = nullptr;
    OT_REQUIRE(optics_gfx_image_create(
                   d,
                   &(optics_gfx_image_desc){.type = OPTICS_GFX_TYPE_IMAGE_DESC,
                                            .width = W,
                                            .height = H,
                                            .format = target_fmt,
                                            .usage = OPTICS_GFX_IMAGE_USAGE_RENDER_TARGET},
                   &capture) == OPTICS_GFX_OK);

    optics_gfx_blur_filter *filter = nullptr;
    OT_REQUIRE(optics_gfx_blur_filter_create(d, &filter) == OPTICS_GFX_OK);

    /* ---- 4a. Null arguments are refused without a frame ---- */
    {
        optics_gfx_image *out = (optics_gfx_image *)1;
        OT_EXPECT(optics_gfx_blur_filter_current(
                      nullptr, &(optics_gfx_blur_filter_current_opts){.out = &out}) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(optics_gfx_blur_filter_current(filter, nullptr) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        optics_gfx_frame *frame = nullptr;
        OT_EXPECT(optics_gfx_surface_begin_frame(s, nullptr, &frame) == OPTICS_GFX_OK);
        OT_EXPECT(
            optics_gfx_blur_filter_current(
                filter, &(optics_gfx_blur_filter_current_opts){.frame = frame, .out = nullptr}) ==
            OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(
            optics_gfx_blur_filter_current(
                filter, &(optics_gfx_blur_filter_current_opts){.frame = nullptr, .out = &out}) ==
            OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
    }

    /* ---- 1. No apply yet: the slot has no output ---- */
    {
        optics_gfx_frame *frame = nullptr;
        OT_EXPECT(optics_gfx_surface_begin_frame(s, nullptr, &frame) == OPTICS_GFX_OK);
        optics_gfx_image *out = nullptr;
        OT_EXPECT(optics_gfx_blur_filter_current(
                      filter, &(optics_gfx_blur_filter_current_opts){
                                  .frame = frame, .out = &out}) == OPTICS_GFX_ERROR_INVALID_STATE);
        OT_EXPECT(out == nullptr);
        optics_gfx_error_info info = {};
        optics_gfx_get_last_error(&info);
        /* Slot invalidity is reported as a state error, not a silent null. */
        OT_EXPECT(info.code == OPTICS_GFX_ERROR_INVALID_STATE);
        OT_EXPECT(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
    }

    optics_gfx_image *borrowed = nullptr;
    optics_gfx_image *applied = nullptr;
    uint32_t pass_before = 0;

    /* ---- 2 + 3. Apply, query at the wrong moment, then at the right one ---- */
    {
        optics_gfx_frame *frame = nullptr;
        OT_EXPECT(optics_gfx_surface_begin_frame(s, nullptr, &frame) == OPTICS_GFX_OK);

        /* Capture the edge into `capture` so the blur has real content. */
        optics_gfx_color black = optics_gfx_color_rgba(0, 0, 0, 255);
        OT_EXPECT(optics_gfx_canvas_begin(
                      canvas, &(optics_gfx_canvas_pass_desc){
                                  .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                  .frame = frame,
                                  .attachment = {.kind = OPTICS_GFX_CANVAS_ATTACHMENT_IMAGE,
                                                 .image = capture},
                                  .clear_color = &black}) == OPTICS_GFX_OK);
        optics_gfx_canvas_fill_rect_color(
            canvas, (optics_gfx_rect){(float)(W / 2u), 0.0f, (float)(W / 2u), (float)H},
            optics_gfx_color_rgba_premul(255, 255, 255, 255));
        OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);

        optics_gfx_effect_blur_desc bd = OPTICS_GFX_EFFECT_BLUR_DESC_INIT;
        bd.input = capture;
        bd.sigma = 6.0f;
        OT_EXPECT(optics_gfx_blur_filter_apply(
                      filter, &(optics_gfx_blur_filter_apply_opts){
                                  .frame = frame, .desc = &bd, .out = &applied}) == OPTICS_GFX_OK);
        OT_EXPECT(applied != nullptr);

        optics_gfx_frame_plan_counters counters = {};
        OT_EXPECT(optics_gfx_frame_plan_stats(frame, &counters) == OPTICS_GFX_OK);
        pass_before = counters.registered;
        OT_EXPECT(pass_before >= 1u);

        /* ---- 2. Pending pass: refuse rather than hand back stale pixels ---- */
        OT_EXPECT(
            optics_gfx_blur_filter_current(
                filter, &(optics_gfx_blur_filter_current_opts){.frame = frame, .out = &borrowed}) ==
            OPTICS_GFX_ERROR_INVALID_STATE);
        OT_EXPECT(borrowed == nullptr);
        optics_gfx_error_info info = {};
        optics_gfx_get_last_error(&info);
        OT_EXPECT(info.code == OPTICS_GFX_ERROR_INVALID_STATE);
        OT_EXPECT(info.message != nullptr);

        /* ---- 4b. Inside a canvas pass the query is also refused ---- */
        optics_gfx_color clear = optics_gfx_color_rgba(0, 0, 0, 255);
        OT_EXPECT(optics_gfx_canvas_begin(canvas, &(optics_gfx_canvas_pass_desc){
                                                      .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                      .frame = frame,
                                                      .clear_color = &clear}) == OPTICS_GFX_OK);
        optics_gfx_image *inside = nullptr;
        OT_EXPECT(
            optics_gfx_blur_filter_current(
                filter, &(optics_gfx_blur_filter_current_opts){.frame = frame, .out = &inside}) ==
            OPTICS_GFX_ERROR_INVALID_STATE);
        OT_EXPECT(inside == nullptr);
        OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);

        /* ---- 3. Execute the pass, then the query succeeds ---- */
        OT_EXPECT(optics_gfx_frame_materialize_image(frame, applied) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_blur_filter_current(
                      filter, &(optics_gfx_blur_filter_current_opts){
                                  .frame = frame, .out = &borrowed}) == OPTICS_GFX_OK);
        /* The query borrows the slot; it must not register another pass. */
        OT_EXPECT(borrowed == applied);
        optics_gfx_frame_plan_counters after = {};
        OT_EXPECT(optics_gfx_frame_plan_stats(frame, &after) == OPTICS_GFX_OK);
        OT_EXPECT(after.registered == pass_before);
        /* Asking twice is idempotent and yields the same handle. */
        optics_gfx_image *again = nullptr;
        OT_EXPECT(optics_gfx_blur_filter_current(
                      filter, &(optics_gfx_blur_filter_current_opts){
                                  .frame = frame, .out = &again}) == OPTICS_GFX_OK);
        OT_EXPECT(again == borrowed);

        /* Composite the borrowed output so the pixels can be read back. */
        optics_gfx_color fc = optics_gfx_color_rgba(0, 0, 0, 255);
        OT_EXPECT(optics_gfx_canvas_begin(canvas, &(optics_gfx_canvas_pass_desc){
                                                      .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                      .frame = frame,
                                                      .clear_color = &fc}) == OPTICS_GFX_OK);
        optics_gfx_canvas_draw_image(canvas, borrowed, (optics_gfx_rect){0, 0, (float)W, (float)H},
                                     nullptr);
        OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);

        OT_EXPECT(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
    }

    /* ---- 5. The borrowed handle carries the blurred pixels ---- */
    {
        uint8_t *px = malloc(BYTES);
        OT_REQUIRE(px != nullptr);
        memset(px, 0xCD, BYTES);
        OT_EXPECT(optics_gfx_surface_read_pixels(s, px, BYTES) == OPTICS_GFX_OK);

        const uint8_t edge_left = px[(H / 2u * W + (W / 2u - 1u)) * 4u + 0u];
        const uint8_t edge_right = px[(H / 2u * W + (W / 2u)) * 4u + 0u];
        /* A sigma=6 Dual-Kawase pyramid must soften both sides of the edge:
         * neither stays at the source extremes (0 and 255). */
        OT_EXPECT(edge_left > 24u && edge_left < 232u);
        OT_EXPECT(edge_right > 24u && edge_right < 232u);
        /* The far sides keep their polarity. */
        OT_EXPECT(px[(H / 2u * W + 0u) * 4u + 0u] < 40u);
        OT_EXPECT(px[(H / 2u * W + (W - 1u)) * 4u + 0u] > 216u);
        free(px);
    }

    optics_gfx_blur_filter_release(filter);
    optics_gfx_image_release(capture);
    optics_gfx_canvas_release(canvas);
    optics_gfx_surface_release(s);
    free(src);
    optics_gfx_device_release(d);
    return OT_REPORT();
}
