/*
 * Pipeline replacement with frames in flight (ADR-0197, phase 4).
 *
 * The developer-loop claim that made a core `pipeline_reload` unnecessary is
 * that replacing a pipeline is three lines of existing API:
 *
 *   create a new pipeline      — a fresh object
 *   publish the new pointer    — the caller's job
 *   release the old pipeline   — its VkPipeline retires after the work that
 *                                already referenced it completes
 *
 * That claim was never tested. The retire queue is exercised for images and
 * buffers (`test_image_retire`, `test_buffer_retire`) but not for pipelines, so
 * "a replaced pipeline is safe" was an assumption — and destroying a VkPipeline
 * that a submitted command buffer still references is a device-lost-class bug,
 * while never destroying it is a leak.
 *
 * Every iteration below builds a replacement, publishes it, and releases the one
 * it replaced *before* submitting the frame that uses the new one, with two
 * frames in flight. What is asserted, per half of the test:
 *
 *   1. the release path **parks** the VkPipeline instead of destroying it inline
 *      (the retire FIFO depth rises at the moment of release) — an inline
 *      destroy is undefined behaviour that a real driver may happen to tolerate,
 *      so "it did not crash" is not evidence;
 *   2. the FIFO **drains** once the GPU is idle (depth back to zero), so the
 *      deferral is not just an unbounded queue;
 *   3. the wrapper ledger balances (no host-side leak), and
 *   4. with the validation layer installed, the whole churn produces zero
 *      validation errors — that is where "destroyed while still in use" is
 *      actually reported.
 *
 * A *leaked* VkPipeline is not this test's subject: a driver may tolerate an
 * inline destroy, so "no crash" proves nothing here, and the object's memory
 * belongs to the driver. What makes a leak observable is gfx's own object ledger
 * (`vk_pipeline` spans creation to destruction, ADR-0197 §6c), asserted in
 * `tests/gfx/integration/test_resource_leak.c`. This test pins the API contract
 * that the reload loop rests on: deferral and drainage.
 *
 * Skips when no Vulkan device is available.
 */
#include "gfx_test.h"
#include "optics_test.h"
#include <optics/gfx.h>
#include <optics/gfx/observe.h>
#include <optics/gfx/vulkan.h>

/* The retire queue itself is the seam under test: a released pipeline must be
 * *parked* (deferred) rather than destroyed, and then destroyed once the GPU
 * covers its serial. Neither is observable through the public API, and a driver
 * is free to tolerate the inline-destroy mistake instead of crashing on it, so
 * the queue's own pending count is what makes this assertion mechanical rather
 * than "it did not crash today". */
#include "../../../libs/gfx/src/core/internal.h"

#include <stdatomic.h>

#include "fill_pattern.comp.shader.h"
#include "triangle.frag.shader.h"
#include "triangle.vert.shader.h"

#define SURF_W 64u
#define SURF_H 64u
/* Enough frames that a swap routinely happens with frames still in flight
 * (OPTICS_GFX_MAX_FRAMES_IN_FLIGHT is 3), not only with an idle queue. */
#define SWAP_FRAMES 120u
#define COMPUTE_SWAPS 32u
/* The fixture's own push block: a device address for the output buffer. */
#define FILL_COUNT 256u

typedef struct fill_push {
    uint64_t out_buffer_address;
    uint32_t count;
    uint32_t _pad;
} fill_push;

static_assert(sizeof(fill_push) == FILL_PATTERN_COMP_PUSH_BYTES,
              "fill_push no longer matches fill_pattern.comp");

static optics_gfx_observe_counters row_of(optics_gfx_device *d, const char *kind) {
    optics_gfx_observe_counters c = {};
    if (optics_gfx_observe_read_counters(
            d,
            &(optics_gfx_observe_read_counters_opts){
                .scope = OPTICS_GFX_SCOPE_DEVICE, .kind = kind, .owner = "gfx/core", .out = &c}) !=
        OPTICS_GFX_OK) {
        c = (optics_gfx_observe_counters){};
    }
    return c;
}

static optics_gfx_compute_pipeline *
make_compute_pipeline(optics_gfx_device *d, optics_gfx_shader_module *module, bool *ok) {
    optics_gfx_compute_pipeline *p = nullptr;
    optics_gfx_result r = optics_gfx_compute_pipeline_create(
        d,
        &(optics_gfx_compute_pipeline_desc){.type = OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC,
                                            .module = module},
        &p);
    *ok = (r == OPTICS_GFX_OK);
    return p;
}

static atomic_uint g_validation_errors = 0;

static void counting_logger(optics_gfx_log_level level, const char *file, int line, const char *fmt,
                            const char *msg, void *user) {
    (void)file;
    (void)line;
    (void)fmt;
    (void)user;
    if (level == OPTICS_GFX_LOG_ERROR)
        atomic_fetch_add(&g_validation_errors, 1u);
    if (level >= OPTICS_GFX_LOG_ERROR && msg)
        fprintf(stderr, "[gfx validation] %s\n", msg);
}

int main(void) {
    /* Prefer a validation device: a pipeline destroyed while a submitted command
     * buffer still references it is reported there, and that is the only
     * portable way to see the mistake. Fall back to a plain device (the
     * mechanical assertions still hold; the error-count assertion is skipped). */
    bool have_validation = true;
    optics_gfx_device *d = optics_gfx_test_make_validation_device(counting_logger);
    if (!d) {
        have_validation = false;
        d = optics_gfx_test_make_headless_device_in_flight(2);
    }
    if (!d) {
        fprintf(stderr, "test_pipeline_swap: no Vulkan device; skipping\n");
        OT_SKIP("no Vulkan device");
    }

    optics_gfx_surface *s = nullptr;
    {
        optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
        sd.width = SURF_W;
        sd.height = SURF_H;
        OT_EXPECT(optics_gfx_surface_create(d, &sd, &s) == OPTICS_GFX_OK);
    }

    optics_gfx_shader_module *vertex =
        optics_gfx_test_make_module(&(optics_gfx_shader_module_desc)TRIANGLE_VERT_MODULE_DESC);
    optics_gfx_shader_module *fragment =
        optics_gfx_test_make_module(&(optics_gfx_shader_module_desc)TRIANGLE_FRAG_MODULE_DESC);
    optics_gfx_shader_module *fill =
        optics_gfx_test_make_module(&(optics_gfx_shader_module_desc)FILL_PATTERN_COMP_MODULE_DESC);
    OT_EXPECT(vertex != nullptr && fragment != nullptr && fill != nullptr);
    if (!vertex || !fragment || !fill) {
        OT_REPORT();
        return 1;
    }

    /* A compute pipeline registers in the same `vk_pipeline` ledger row as a
     * graphics one, so one baseline covers both halves of this test. */
    const optics_gfx_observe_counters baseline = row_of(d, "vk_pipeline");

    /* ---- 1. Graphics pipelines: churn under frames in flight ---------- */
    /* Parked-pipeline evidence is a *delta* around each release, not the
     * absolute FIFO depth: a zombie from a previous phase must not be able to
     * stand in for the release under test. */
    uint32_t graphics_parked = 0;
    optics_gfx_graphics_pipeline *current = nullptr;
    for (uint32_t frame_no = 0; frame_no < SWAP_FRAMES; ++frame_no) {
        optics_gfx_graphics_pipeline_desc pd = OPTICS_GFX_GRAPHICS_PIPELINE_DESC_INIT;
        pd.vertex_module = vertex;
        pd.fragment_module = fragment;
        pd.topology = OPTICS_GFX_TOPOLOGY_TRIANGLE_LIST;
        pd.cull = OPTICS_GFX_CULL_NONE;
        pd.blend = OPTICS_GFX_BLEND_PRESET_NONE;
        pd.depth = OPTICS_GFX_DEPTH_NONE;
        pd.color_format = optics_gfx_format_from_vk(optics_gfx_surface_vk_format(s));
        pd.depth_format = OPTICS_GFX_FORMAT_UNDEFINED;
        optics_gfx_graphics_pipeline *fresh = nullptr;
        OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &pd, &fresh) == OPTICS_GFX_OK);
        OT_EXPECT(fresh != nullptr);

        /* Publish, then retire the previous one — the hot-reload order. The
         * replaced pipeline may still be referenced by a frame the GPU has not
         * finished, so this is only legal because release defers destruction. */
        optics_gfx_graphics_pipeline *previous = current;
        current = fresh;
        if (previous) {
            uint32_t before = d->retire_pending;
            optics_gfx_graphics_pipeline_release(previous);
            if (d->retire_pending > before)
                graphics_parked++;
        }

        optics_gfx_frame *frame = nullptr;
        OT_EXPECT(optics_gfx_surface_begin_frame(s, nullptr, &frame) == OPTICS_GFX_OK);

        optics_gfx_pass_attachment color = {
            .load_op = OPTICS_GFX_LOAD_CLEAR,
            .store_op = OPTICS_GFX_STORE_STORE,
            .clear_color = {0.0f, 0.0f, 0.0f, 1.0f},
        };
        optics_gfx_pass_desc pass = {
            .type = OPTICS_GFX_TYPE_PASS_DESC,
            .color_attachment_count = 1,
            .color_attachments = &color,
        };
        optics_gfx_frame_begin_pass(frame, &pass);
        optics_gfx_frame_set_viewport(
            frame, &(optics_gfx_frame_set_viewport_opts){
                       .width = (float)SURF_W, .height = (float)SURF_H, .max_depth = 1.0f});
        optics_gfx_frame_set_scissor(
            frame, &(optics_gfx_frame_set_scissor_opts){.width = SURF_W, .height = SURF_H});
        /* triangle.vert declares no push block, so the reflection says zero
         * bytes and nothing is pushed. */
        optics_gfx_graphics_pipeline_bind(
            frame, &(optics_gfx_graphics_pipeline_bind_opts){.pipeline = current});
        vkCmdDraw(optics_gfx_frame_vk_command_buffer(frame), 3, 1, 0, 0);
        optics_gfx_frame_end_pass(frame);

        OT_EXPECT(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
    }
    optics_gfx_graphics_pipeline_release(current);

    /* ---- 2. Compute pipelines: the effect module's own pattern --------- */
    uint32_t compute_parked = 0;
    optics_gfx_buffer *out_buf = nullptr;
    {
        optics_gfx_buffer_desc bd = OPTICS_GFX_BUFFER_DESC_INIT;
        bd.size = FILL_COUNT * sizeof(float);
        bd.usage = OPTICS_GFX_BUFFER_USAGE_STORAGE;
        bd.location = OPTICS_GFX_BUFFER_GPU_LOCAL;
        bd.device_address = true;
        OT_EXPECT(optics_gfx_buffer_create(d, &bd, &out_buf) == OPTICS_GFX_OK);
    }
    if (out_buf) {
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        const fill_push push = {.out_buffer_address = optics_gfx_buffer_device_address(out_buf),
                                .count = FILL_COUNT};
        OT_EXPECT(optics_gfx_oneshot_begin(d, &cmd) == OPTICS_GFX_OK);

        optics_gfx_compute_pipeline *current_compute = nullptr;
        for (uint32_t i = 0; i < COMPUTE_SWAPS; ++i) {
            bool created = false;
            optics_gfx_compute_pipeline *fresh = make_compute_pipeline(d, fill, &created);
            OT_EXPECT(created);
            OT_EXPECT(fresh != nullptr);

            optics_gfx_compute_pipeline *previous = current_compute;
            current_compute = fresh;
            if (previous) {
                uint32_t before = d->retire_pending;
                optics_gfx_compute_pipeline_release(previous);
                if (d->retire_pending > before)
                    compute_parked++;
            }

            optics_gfx_compute_dispatch(&(optics_gfx_compute_dispatch_opts){
                .cmd = cmd,
                .pipeline = current_compute,
                .push_constants = &push,
                .push_bytes = sizeof push,
                .group_x = (FILL_COUNT + FILL_PATTERN_COMP_WORKGROUP_X - 1u) /
                           FILL_PATTERN_COMP_WORKGROUP_X,
                .group_y = 1u,
                .group_z = 1u,
            });
        }
        optics_gfx_compute_pipeline_release(current_compute);
        /* Submit the command buffer that referenced every one of them: the
         * releases above happened while it was still recording, so the retire
         * queue must hold their VkPipelines until this completes. */
        OT_EXPECT(optics_gfx_oneshot_submit_and_end(d, cmd) == OPTICS_GFX_OK);
    }

    /* ---- 3. The per-frame Vulkan rows are counted and drained -------- */
    /* A surface owns one command pool, one fence and one semaphore per frame in
     * flight. Before ADR-0130 nothing asserted them, so a surface teardown that
     * missed one leaked a pool (and its device memory) invisibly. The rows now
     * span the objects, so they must be live while the surface is and zero after
     * it is released. */
    {
        optics_gfx_observe_counters cmd_live = row_of(d, "vk_cmd");
        optics_gfx_observe_counters sync_live = row_of(d, "vk_fence");
        OT_EXPECT(cmd_live.live >= 1u);
        OT_EXPECT(sync_live.live >= 1u);
        if (cmd_live.live == 0u)
            fprintf(stderr, "  no vk_cmd row: surface command pools are unaccounted\n");
        if (sync_live.live == 0u)
            fprintf(stderr, "  no vk_fence row: surface fences/semaphores are unaccounted\n");
    }

    /* ---- 4. Parked, not destroyed inline; then drained --------------- */
    /* A pipeline released while a recording/submitted frame still references it
     * must be parked on the retire FIFO. The count is the only mechanical proof
     * of deferral: a driver may well survive an inline destroy, so "no crash" is
     * not evidence. */
    /* Both halves, measured separately: a bug in one release path cannot be
     * covered by the other's parking. */
    OT_EXPECT(graphics_parked > 0u);
    OT_EXPECT(compute_parked > 0u);
    if (graphics_parked == 0u || compute_parked == 0u)
        fprintf(stderr,
                "  a release destroyed inline (graphics parked=%u of %u, "
                "compute parked=%u of %u)\n",
                graphics_parked, (uint32_t)(SWAP_FRAMES - 1u), compute_parked,
                (uint32_t)(COMPUTE_SWAPS - 1u));

    optics_gfx_device_wait_idle(d); /* the retire queue drains here */
    optics_gfx_observe_counters after = row_of(d, "vk_pipeline");
    if (after.live != baseline.live) {
        fprintf(stderr, "FAIL %s: vk_pipeline live %llu -> %llu after %u swaps\n", __FILE__,
                (unsigned long long)baseline.live, (unsigned long long)after.live,
                (uint32_t)(SWAP_FRAMES + COMPUTE_SWAPS));
        OT_MANUAL_FAIL();
    }
    OT_MANUAL_CHECK();
    /* Retiring means destroying: more releases than the baseline live count, so
     * a "leak instead of destroy" implementation cannot pass this. */
    OT_EXPECT(after.release_total > baseline.release_total);
    /* ...and the queue itself is empty again, so the destruction happened rather
     * than the zombies accumulating until device teardown. */
    OT_EXPECT(d->retire_pending == 0u);

    /* ---- 4. No validation error across the whole churn ---------------- */
    if (have_validation) {
        OT_EXPECT(atomic_load(&g_validation_errors) == 0u);
        if (atomic_load(&g_validation_errors) != 0u)
            fprintf(stderr, "  the validation layer reported %u error(s)\n",
                    atomic_load(&g_validation_errors));
    } else {
        fprintf(stderr, "test_pipeline_swap: validation layer unavailable; the "
                        "destroyed-while-in-use assertion was not run\n");
    }

    /* Surface release is the only place the per-frame slots are destroyed, so the
     * rows must return to zero here — that is the drain assertion the new
     * vk_cmd/vk_fence rows buy (ADR-0130). */
    const optics_gfx_observe_counters cmd_before_release = row_of(d, "vk_cmd");
    optics_gfx_surface_release(s);
    s = nullptr;
    {
        optics_gfx_observe_counters cmd_after = row_of(d, "vk_cmd");
        optics_gfx_observe_counters sync_after = row_of(d, "vk_fence");
        /* Every fence and semaphore is either a per-frame slot or a temporary, so
         * all of them die with the surface or with their own scope: zero here is
         * the whole truth. Command pools are not zero, and should not be: the
         * transient submission cache (`transient_pool_idle`) legitimately keeps
         * the pooled ones until device teardown. What must hold is that the
         * per-frame slots went away, which is a *drop* of at least one slot. */
        OT_EXPECT(sync_after.live == 0u);
        OT_EXPECT(cmd_after.live < cmd_before_release.live);
        if (cmd_after.live >= cmd_before_release.live)
            fprintf(stderr, "  surface teardown released no vk_cmd row (%llu -> %llu)\n",
                    (unsigned long long)cmd_before_release.live,
                    (unsigned long long)cmd_after.live);
        if (sync_after.live != 0u)
            fprintf(stderr, "  surface teardown left vk_fence live: %llu\n",
                    (unsigned long long)sync_after.live);
    }

    if (out_buf)
        optics_gfx_buffer_release(out_buf);
    optics_gfx_shader_module_release(fill);
    optics_gfx_shader_module_release(fragment);
    optics_gfx_shader_module_release(vertex);
    optics_gfx_device_release(d);
    return OT_REPORT();
}
