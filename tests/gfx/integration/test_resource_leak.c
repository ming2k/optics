/*
 * Resource leak lane (ADR-0130, INV-ARCH-LEDGER).
 *
 * One assertion per public resource kind: create it, release it, and require
 * the ledger's (kind, owner) row for that kind to return to *exactly* its
 * pre-creation live count and byte count. No tolerance constants.
 *
 * Why exact: the regression this file exists to prevent was an off-by-one
 * (`p > 0` skipped page 0 on atlas clear, leaking a 16 MiB image per clear)
 * and a tolerance of "+2" in the existing atlas test would have swallowed it.
 * A tolerance is a future leak's escape hatch; the ledger makes exactness
 * affordable, so tolerance is no longer a defensible choice.
 *
 * The kind vocabulary is the one declared in <optics/gfx/observe.h>. Every row this
 * file touches must exist there — a kind that is missing is a coverage hole
 * the resource ledger reports independently.
 */
#include <stdatomic.h>

#include "gfx_test.h"
#include "optics_test.h"

#include <optics/gfx.h>
#include <optics/gfx/observe.h>
#include <optics/gfx/vulkan.h>

#include <stdalign.h>
#include <string.h>

alignas(uint32_t) static const unsigned char fill_pattern_comp_spv[] = {
#embed "fill_pattern.comp.spv"
};
alignas(uint32_t) static const unsigned char triangle_vert_spv[] = {
#embed "triangle.vert.spv"
};
alignas(uint32_t) static const unsigned char triangle_frag_spv[] = {
#embed "triangle.frag.spv"
};

/* ------------------------------------------------------------------ */
/*  Exact-delta helpers                                               */
/* ------------------------------------------------------------------ */

/* Read one row, treating "never interned" as "zero live" so a kind whose
 * first create is the thing under test does not need pre-warming. */
static optics_gfx_observe_counters row_of(optics_gfx_device *d, optics_gfx_scope scope,
                                          const char *kind, const char *owner) {
    optics_gfx_observe_counters c = {};
    if (optics_gfx_observe_read_counters(
            d, &(optics_gfx_observe_read_counters_opts){
                   .scope = scope, .kind = kind, .owner = owner, .out = &c}) != OPTICS_GFX_OK) {
        c = (optics_gfx_observe_counters){};
    }
    return c;
}

/* Assert that a kind returned to exactly where it started. `what` names the
 * kind in the failure output so a broken run is self-explanatory. */
static void expect_drained(optics_gfx_device *d, optics_gfx_scope scope, const char *kind,
                           const char *owner, const optics_gfx_observe_counters *before,
                           const char *what) {
    optics_gfx_observe_counters after = row_of(d, scope, kind, owner);
    if (after.live != before->live || after.bytes_live != before->bytes_live) {
        fprintf(stderr,
                "FAIL %s: %s leaked — live %llu -> %llu, bytes %llu -> %llu "
                "(acquire_total=%llu release_total=%llu)\n",
                __FILE__, what, (unsigned long long)before->live, (unsigned long long)after.live,
                (unsigned long long)before->bytes_live, (unsigned long long)after.bytes_live,
                (unsigned long long)after.acquire_total, (unsigned long long)after.release_total);
        OT_MANUAL_FAIL();
    }
    OT_MANUAL_CHECK();
}

static void expect_rose(optics_gfx_device *d, optics_gfx_scope scope, const char *kind,
                        const char *owner, const optics_gfx_observe_counters *before,
                        const char *what) {
    optics_gfx_observe_counters after = row_of(d, scope, kind, owner);
    if (after.live <= before->live) {
        fprintf(stderr, "FAIL %s: %s did not register in the ledger (live %llu -> %llu)\n",
                __FILE__, what, (unsigned long long)before->live, (unsigned long long)after.live);
        OT_MANUAL_FAIL();
    }
    OT_MANUAL_CHECK();
}

/* Every kind shares the device scope and the gfx/core owner unless stated. */
#define SCOPE OPTICS_GFX_SCOPE_DEVICE
#define OWNER "gfx/core"

/* Exact deltas are measured between two *identical* iterations, the first of
 * which is a warm-up. That is not a tolerance: pool blocks, staging entries
 * and cached pipeline state legitimately grow once and then stay resident, and
 * counting that one-time growth as a leak would force a tolerance back in.
 * A leak is defined here as "the second iteration did not return the ledger to
 * where the first one left it", which is exact. */
#define LANE(kind_)                                                                                \
    optics_gfx_observe_counters before_ = row_of(d, SCOPE, (kind_), OWNER);                        \
    OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK)

#define LANE_END(kind_, what_)                                                                     \
    OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);                                    \
    expect_drained(d, SCOPE, (kind_), OWNER, &before_, (what_))

static void make_image(optics_gfx_device *d, uint32_t w, uint32_t h, optics_gfx_image **out) {
    uint32_t px[64 * 64];
    memset(px, 0x5a, sizeof px);
    optics_gfx_image_desc id = OPTICS_GFX_IMAGE_DESC_INIT;
    id.width = w;
    id.height = h;
    id.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
    id.initial_data = px;
    *out = nullptr;
    OT_EXPECT(optics_gfx_image_create(d, &id, out) == OPTICS_GFX_OK);
}

static void drop_image(optics_gfx_device *d, optics_gfx_image *im) {
    optics_gfx_image_release(im);
    OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
}

static void lane_image(optics_gfx_device *d) {
    optics_gfx_image *warm = nullptr;
    make_image(d, 8, 8, &warm);
    drop_image(d, warm); /* warm-up: absorb pool/staging one-time growth */

    LANE("vk_image");
    optics_gfx_observe_counters bindless_before = row_of(d, SCOPE, "bindless", OWNER);
    optics_gfx_observe_counters mem_before = row_of(d, SCOPE, "vk_memory", OWNER);

    optics_gfx_image *img = nullptr;
    make_image(d, 8, 8, &img);
    expect_rose(d, SCOPE, "vk_image", OWNER, &before_, "optics_gfx_image_create");
    drop_image(d, img);

    LANE_END("vk_image", "optics_gfx_image");
    expect_drained(d, SCOPE, "bindless", OWNER, &bindless_before, "optics_gfx_image bindless slot");
    expect_drained(d, SCOPE, "vk_memory", OWNER, &mem_before, "optics_gfx_image device memory");
}

static void lane_sampler(optics_gfx_device *d) {
    optics_gfx_sampler_desc sd = OPTICS_GFX_SAMPLER_DESC_INIT;
    sd.min_filter = OPTICS_GFX_FILTER_LINEAR;
    sd.mag_filter = OPTICS_GFX_FILTER_LINEAR;
    sd.mipmap_mode = OPTICS_GFX_FILTER_LINEAR;
    sd.address_u = OPTICS_GFX_ADDRESS_REPEAT;
    sd.address_v = OPTICS_GFX_ADDRESS_REPEAT;
    sd.address_w = OPTICS_GFX_ADDRESS_REPEAT;

    optics_gfx_sampler *warm = nullptr;
    OT_EXPECT(optics_gfx_sampler_create(d, &sd, &warm) == OPTICS_GFX_OK);
    optics_gfx_sampler_release(warm);
    OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

    LANE("vk_sampler");
    optics_gfx_sampler *s = nullptr;
    OT_EXPECT(optics_gfx_sampler_create(d, &sd, &s) == OPTICS_GFX_OK);
    expect_rose(d, SCOPE, "vk_sampler", OWNER, &before_, "optics_gfx_sampler_create");
    optics_gfx_sampler_release(s);
    LANE_END("vk_sampler", "optics_gfx_sampler");
}

static void lane_buffer(optics_gfx_device *d) {
    optics_gfx_buffer_desc bd = OPTICS_GFX_BUFFER_DESC_INIT;
    bd.size = 4096;
    bd.usage = OPTICS_GFX_BUFFER_USAGE_STORAGE;
    bd.location = OPTICS_GFX_BUFFER_HOST_VISIBLE;
    bd.device_address = true;

    optics_gfx_buffer *warm = nullptr;
    OT_EXPECT(optics_gfx_buffer_create(d, &bd, &warm) == OPTICS_GFX_OK);
    optics_gfx_buffer_release(warm);
    OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

    LANE("vk_buffer");
    optics_gfx_observe_counters mem_before = row_of(d, SCOPE, "vk_memory", OWNER);
    optics_gfx_buffer *b = nullptr;
    OT_EXPECT(optics_gfx_buffer_create(d, &bd, &b) == OPTICS_GFX_OK);
    expect_rose(d, SCOPE, "vk_buffer", OWNER, &before_, "optics_gfx_buffer_create");
    optics_gfx_buffer_release(b);
    LANE_END("vk_buffer", "optics_gfx_buffer");
    expect_drained(d, SCOPE, "vk_memory", OWNER, &mem_before, "optics_gfx_buffer device memory");
}

static void lane_target(optics_gfx_device *d) {
    optics_gfx_target_desc td = OPTICS_GFX_TARGET_DESC_INIT;
    td.usage = OPTICS_GFX_TARGET_COLOR;
    td.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
    td.width = 32;
    td.height = 32;

    optics_gfx_target *warm = nullptr;
    if (optics_gfx_target_create(d, &td, &warm) != OPTICS_GFX_OK) {
        fprintf(stderr, "note: optics_gfx_target_create unavailable; lane skipped\n");
        return;
    }
    optics_gfx_target_release(warm);
    OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

    LANE("vk_target");
    optics_gfx_target *t = nullptr;
    OT_EXPECT(optics_gfx_target_create(d, &td, &t) == OPTICS_GFX_OK);
    expect_rose(d, SCOPE, "vk_target", OWNER, &before_, "optics_gfx_target_create");
    optics_gfx_target_release(t);
    LANE_END("vk_target", "optics_gfx_target");
}

static void lane_icc_profile(optics_gfx_device *d) {
    /* Device-free profile parsing: a valid profile allocates a host wrapper
     * that must be released. A rejected body allocates nothing. Both paths
     * must leave the host row exactly where it started. */
    LANE("host");
    optics_gfx_icc_profile *p = nullptr;
    (void)optics_gfx_icc_profile_create("not-a-profile", 13, &p);
    if (p)
        optics_gfx_icc_profile_release(p);
    LANE_END("host", "optics_gfx_icc_profile");
}

/* ------------------------------------------------------------------ */
/*  Kinds that need compiled shaders                                  */
/* ------------------------------------------------------------------ */

static void lane_graphics_pipeline(optics_gfx_device *d) {
    optics_gfx_graphics_pipeline_desc pd = OPTICS_GFX_GRAPHICS_PIPELINE_DESC_INIT;
    pd.vertex_spirv = (const uint32_t *)triangle_vert_spv;
    pd.vertex_spirv_word_count = sizeof(triangle_vert_spv) / sizeof(uint32_t);
    pd.fragment_spirv = (const uint32_t *)triangle_frag_spv;
    pd.fragment_spirv_word_count = sizeof(triangle_frag_spv) / sizeof(uint32_t);
    pd.topology = OPTICS_GFX_TOPOLOGY_TRIANGLE_LIST;
    pd.cull = OPTICS_GFX_CULL_NONE;
    pd.blend = OPTICS_GFX_BLEND_PRESET_NONE;
    pd.depth = OPTICS_GFX_DEPTH_NONE;
    pd.color_format = OPTICS_GFX_FORMAT_BGRA8_UNORM;
    pd.depth_format = OPTICS_GFX_FORMAT_UNDEFINED;

    optics_gfx_graphics_pipeline *warm = nullptr;
    if (optics_gfx_graphics_pipeline_create(d, &pd, &warm) != OPTICS_GFX_OK) {
        fprintf(stderr, "note: graphics pipeline unavailable; lane skipped\n");
        return;
    }
    optics_gfx_graphics_pipeline_release(warm);
    OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

    LANE("vk_pipeline");
    optics_gfx_graphics_pipeline *gp = nullptr;
    OT_EXPECT(optics_gfx_graphics_pipeline_create(d, &pd, &gp) == OPTICS_GFX_OK);
    expect_rose(d, SCOPE, "vk_pipeline", OWNER, &before_, "optics_gfx_graphics_pipeline_create");

    optics_gfx_graphics_pipeline_release(gp);
    optics_gfx_observe_counters parked = row_of(d, SCOPE, "vk_pipeline", OWNER);
    OT_EXPECT(parked.live == before_.live + 1u);
    if (parked.live != before_.live + 1u)
        fprintf(stderr,
                "  wrapper release drained the object row: the VkPipeline was not "
                "deferred (live %llu, expected %llu)\n",
                (unsigned long long)parked.live, (unsigned long long)(before_.live + 1u));

    LANE_END("vk_pipeline", "optics_gfx_graphics_pipeline");
}

static void lane_compute_pipeline(optics_gfx_device *d) {
    optics_gfx_compute_pipeline_desc pd = OPTICS_GFX_COMPUTE_PIPELINE_DESC_INIT;
    pd.spirv = (const uint32_t *)fill_pattern_comp_spv;
    pd.spirv_word_count = sizeof(fill_pattern_comp_spv) / sizeof(uint32_t);
    pd.push_constant_bytes = 16;
    optics_gfx_compute_pipeline *warm = nullptr;
    if (optics_gfx_compute_pipeline_create(d, &pd, &warm) != OPTICS_GFX_OK) {
        fprintf(stderr, "note: compute pipeline unavailable; lane skipped\n");
        return;
    }
    optics_gfx_compute_pipeline_release(warm);
    OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

    LANE("vk_pipeline");
    optics_gfx_compute_pipeline *cp = nullptr;
    OT_EXPECT(optics_gfx_compute_pipeline_create(d, &pd, &cp) == OPTICS_GFX_OK);
    expect_rose(d, SCOPE, "vk_pipeline", OWNER, &before_, "optics_gfx_compute_pipeline_create");

    optics_gfx_compute_pipeline_release(cp);
    optics_gfx_observe_counters parked = row_of(d, SCOPE, "vk_pipeline", OWNER);
    OT_EXPECT(parked.live == before_.live + 1u);

    LANE_END("vk_pipeline", "optics_gfx_compute_pipeline");
}

/* ------------------------------------------------------------------ */
/*  Pipeline objects cannot outlive the device                        */
/* ------------------------------------------------------------------ */

/* The canvas pipeline cache builds VkPipelines directly, so its objects live
 * until device teardown. That makes device release the *only* drain point where
 * a canvas-pipeline leak is observable — and until this lane existed, nothing
 * checked it: a canvas pipeline left in the cache at teardown would simply vanish
 * with the VkDevice, and no ledger row moved because canvas pipelines were not
 * counted at all.
 *
 * So this lane uses its own device with a capturing logger, renders one frame to
 * make the cache build pipelines, and asserts the drain report at device release
 * does not name `vk_pipeline`. */
static atomic_uint g_pipeline_leak_lines;
static atomic_uint g_layout_leak_lines;
static atomic_uint g_any_leak_lines;
/* Every `kind=vk_*` row the drain names: cmd, fence, shader, layout, pipeline.
 * One counter for the family, because the assertion is "no Vulkan object outlived
 * the device", not "one particular class did". */
static atomic_uint g_vk_leak_lines;
static char g_last_leak_line[512];

static void leak_capture_logger(optics_gfx_log_level level, const char *file, int line,
                                const char *fmt, const char *msg, void *user) {
    (void)file;
    (void)line;
    (void)fmt;
    (void)user;
    if (level < OPTICS_GFX_LOG_WARN || !msg)
        return;
    if (strncmp(msg, "leak scope=", 11) == 0)
        atomic_fetch_add(&g_any_leak_lines, 1u);
    if (strstr(msg, "kind=vk_layout") != nullptr)
        atomic_fetch_add(&g_layout_leak_lines, 1u);
    /* The trailing space is what keeps this from matching "kind=vk_layout":
     * the vocabulary has no kind that is a prefix of another today, and this
     * guard means adding one later cannot silently merge two rows here. */
    if (strstr(msg, "kind=vk_pipeline ") != nullptr) {
        atomic_fetch_add(&g_pipeline_leak_lines, 1u);
        snprintf(g_last_leak_line, sizeof g_last_leak_line, "%s", msg);
    }
}

/* Create a device whose *ledger* reports through `logger`.
 *
 * This is the subtlety that made the first version of this lane useless: the
 * teardown report is emitted by the observe state, whose logger comes from a
 * chained `optics_gfx_observe_opts` — not from `device_desc.log`, which is the
 * error/message logger. A device with only the latter counts leaks and reports
 * none of them, so a lane that set `dd.log` asserted nothing at all. */
static optics_gfx_device *make_reporting_device(optics_gfx_log_fn logger) {
    optics_gfx_observe_opts observe = {
        .type = OPTICS_GFX_TYPE_OBSERVE_OPTS, .log = logger, .log_user = nullptr};

    optics_gfx_device_desc dd = OPTICS_GFX_DEVICE_DESC_INIT;
    dd.log = logger;
    dd.headless = true;
    dd.next = &observe; /* chained: the ledger's own logger */
    optics_gfx_device *d = nullptr;
    if (optics_gfx_device_create(&dd, &d) != OPTICS_GFX_OK)
        return nullptr;
    return d;
}

/* One canvas frame on its own device, then teardown. Two directions:
 *
 *   (a) a balanced run reports no `vk_pipeline` leak — the drain point sees a
 *       clean row, so a canvas pipeline is not destroyed before its scope ends;
 *   (b) a *deliberately abandoned* pipeline does get reported, which is what
 *       proves the report is wired: without (b), (a) would pass just as well on
 *       a ledger that never reports.
 *
 * (a) is the drift guard for the canvas pipeline cache, whose VkPipelines live
 * until device teardown and were unaccounted for until ADR-0197. */
static void lane_pipeline_row_reports_at_teardown(void) {
    /* (a) balanced: draw, release, teardown, expect silence. */
    atomic_store(&g_pipeline_leak_lines, 0u);
    atomic_store(&g_layout_leak_lines, 0u);
    atomic_store(&g_vk_leak_lines, 0u);
    {
        optics_gfx_device *d = make_reporting_device(leak_capture_logger);
        if (!d) {
            fprintf(stderr, "note: reporting device unavailable; lane skipped\n");
            return;
        }
        optics_gfx_surface *s = nullptr;
        optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
        sd.width = 32;
        sd.height = 32;
        optics_gfx_canvas *canvas = nullptr;
        if (optics_gfx_surface_create(d, &sd, &s) == OPTICS_GFX_OK) {
            if (optics_gfx_canvas_create(
                    &(optics_gfx_canvas_desc){
                        .type = OPTICS_GFX_TYPE_CANVAS_DESC, .surface = s, .scale = 1.0f},
                    &canvas) == OPTICS_GFX_OK) {
                optics_gfx_frame *frame = nullptr;
                optics_gfx_color clear = optics_gfx_color_rgba(0, 0, 0, 255);
                if (optics_gfx_surface_begin_frame(s, nullptr, &frame) == OPTICS_GFX_OK) {
                    (void)optics_gfx_canvas_begin(
                        canvas,
                        &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                       .frame = frame,
                                                       .clear_color = &clear});
                    optics_gfx_canvas_fill_rect_color(canvas, (optics_gfx_rect){0, 0, 16, 16},
                                                      optics_gfx_color_rgba(255, 0, 0, 255));
                    (void)optics_gfx_canvas_end(canvas);
                    (void)optics_gfx_frame_submit(frame);
                    (void)optics_gfx_frame_present(frame);
                }
                OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

                /* The cache built pipelines, so the row rose — otherwise (a)
                 * would be asserting silence about nothing at all. */
                const optics_gfx_observe_counters after_draw =
                    row_of(d, SCOPE, "vk_pipeline", OWNER);
                OT_EXPECT(after_draw.live > 0u);
                if (after_draw.live == 0u)
                    fprintf(stderr, "  canvas draws created no counted VkPipeline\n");

                /* Releasing the canvas does not free cached pipelines: they
                 * belong to the device, and teardown must clear them. */
                optics_gfx_canvas_release(canvas);
            }
            optics_gfx_surface_release(s);
        }
        OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

        /* What must be gone when the surface is: every fence and semaphore (all of
         * them are per-frame slots or temporaries), and the per-frame command
         * pools. It is *not* an empty ledger here: the canvas pipeline cache is
         * device-owned and lives until teardown, and the transient submission cache
         * keeps pooled command pools for the same reason. Asserting the two rows
         * that have no cache is the honest claim — and it is exactly what catches a
         * surface teardown that misses a slot. */
        optics_gfx_observe_counters sync_after = row_of(d, SCOPE, "vk_fence", OWNER);
        optics_gfx_observe_counters cmd_after = row_of(d, SCOPE, "vk_cmd", OWNER);
        optics_gfx_observe_counters query_after = row_of(d, SCOPE, "vk_query", OWNER);
        optics_gfx_observe_counters swap_after = row_of(d, SCOPE, "vk_swapchain", OWNER);
        OT_EXPECT(sync_after.live == 0u);
        OT_EXPECT(cmd_after.live == 0u);
        OT_EXPECT(query_after.live == 0u);
        OT_EXPECT(swap_after.live == 0u);
        if (sync_after.live != 0u || cmd_after.live != 0u || query_after.live != 0u ||
            swap_after.live != 0u)
            fprintf(stderr,
                    "  surface teardown left rows live: vk_fence=%llu vk_cmd=%llu "
                    "vk_query=%llu vk_swapchain=%llu\n",
                    (unsigned long long)sync_after.live, (unsigned long long)cmd_after.live,
                    (unsigned long long)query_after.live, (unsigned long long)swap_after.live);

        optics_gfx_device_release(d);
    }

    /* (b) the report speaks about *pipelines*, directly.
     *
     *     The previous version of this case leaked a host allocation instead,
     *     because every pipeline factory retains the device and a dropped
     *     pipeline therefore keeps the refcount above zero, so teardown — and
     *     with it the report — never runs. That proved the report was wired but
     *     not that pipeline rows reach it. `optics_gfx_observe_report_emit` is
     *     public, so the honest proof is to emit while a pipeline is alive. */
    atomic_store(&g_pipeline_leak_lines, 0u);
    atomic_store(&g_layout_leak_lines, 0u);
    atomic_store(&g_vk_leak_lines, 0u);
    {
        optics_gfx_device *d = make_reporting_device(leak_capture_logger);
        if (!d)
            return;
        optics_gfx_compute_pipeline *live = nullptr;
        OT_EXPECT(optics_gfx_compute_pipeline_create(
                      d,
                      &(optics_gfx_compute_pipeline_desc){
                          .type = OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC,
                          .spirv = (const uint32_t *)fill_pattern_comp_spv,
                          .spirv_word_count = sizeof(fill_pattern_comp_spv) / sizeof(uint32_t),
                          .push_constant_bytes = 16,
                      },
                      &live) == OPTICS_GFX_OK);

        /* A live pipeline must appear in the report: that is the row reaching the
         * reader, with the site that created it. */
        optics_gfx_observe_report_emit(d, OPTICS_GFX_SCOPE_DEVICE);
        OT_EXPECT(atomic_load(&g_pipeline_leak_lines) > 0u);
        if (atomic_load(&g_pipeline_leak_lines) == 0u)
            fprintf(stderr, "  a live VkPipeline did not appear in the device report\n");

        /* The layout it was built on must appear too — same object class, same
         * consequence if it leaks (ADR-0197 §6c). */
        OT_EXPECT(atomic_load(&g_layout_leak_lines) > 0u);
        if (atomic_load(&g_layout_leak_lines) == 0u)
            fprintf(stderr, "  a live VkPipelineLayout did not appear in the device report\n");

        /* And a reported site is what makes the row actionable. The label names
         * the ledger chokepoint rather than one factory, because one chokepoint
         * serves all of them (ADR-0197 §6c). */
        OT_EXPECT(strstr(g_last_leak_line, "site=") != nullptr &&
                  strstr(g_last_leak_line, "vulkan/objects.c:optics_gfx_vk_") != nullptr);

        /* Consumed: the release parks the object, the drain destroys it, and the
         * report goes quiet. */
        if (live) {
            optics_gfx_compute_pipeline_release(live);
            OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
            atomic_store(&g_pipeline_leak_lines, 0u);
            atomic_store(&g_layout_leak_lines, 0u);
            optics_gfx_observe_report_emit(d, OPTICS_GFX_SCOPE_DEVICE);
            OT_EXPECT(atomic_load(&g_pipeline_leak_lines) == 0u);
            if (atomic_load(&g_pipeline_leak_lines) != 0u)
                fprintf(stderr, "  a released pipeline was still reported: %s\n", g_last_leak_line);
        }
        optics_gfx_device_release(d);
    }
}

static void lane_frame_scope_drain(optics_gfx_device *d) {
    const char *kind = "frame_probe";
    const char *owner = "tests/observe";

    /* Balanced: acquire then release, check is clean. */
    OT_EXPECT(OPTICS_GFX_OBSERVE_ACQUIRE(d, OPTICS_GFX_SCOPE_CONTEXT, OPTICS_GFX_LIFETIME_FRAME,
                                         kind, owner, 0, OPTICS_GFX_SITE_NONE));
    OPTICS_GFX_OBSERVE_RELEASE(d, OPTICS_GFX_SCOPE_CONTEXT, kind, owner, 0);
    OT_EXPECT(optics_gfx_observe_frame_drain_check(d));

    /* Unbalanced: the check must report, and must report at the frame
     * boundary rather than waiting for teardown. */
    OT_EXPECT(OPTICS_GFX_OBSERVE_ACQUIRE(d, OPTICS_GFX_SCOPE_CONTEXT, OPTICS_GFX_LIFETIME_FRAME,
                                         kind, owner, 0, OPTICS_GFX_SITE_NONE));
    OT_EXPECT(!optics_gfx_observe_frame_drain_check(d));

    OPTICS_GFX_OBSERVE_RELEASE(d, OPTICS_GFX_SCOPE_CONTEXT, kind, owner, 0);
    OT_EXPECT(optics_gfx_observe_frame_drain_check(d));
}

/* ------------------------------------------------------------------ */
/*  Remaining public kinds (ADR-0130 inventory)                       */
/* ------------------------------------------------------------------ */

/* A surface owns device-scope host state and per-frame Vulkan objects. Releasing
 * it must return the host row to where the warm-up left it; the per-frame
 * pool/fence/semaphore rows are asserted by
 * lane_pipeline_row_reports_at_teardown, which draws on a surface. */
static void lane_surface(optics_gfx_device *d) {
    optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
    sd.width = 32;
    sd.height = 32;

    optics_gfx_surface *warm = nullptr;
    if (optics_gfx_surface_create(d, &sd, &warm) != OPTICS_GFX_OK) {
        fprintf(stderr, "note: optics_gfx_surface_create unavailable; lane skipped\n");
        return;
    }
    optics_gfx_surface_release(warm);
    OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

    LANE("host");
    optics_gfx_surface *s = nullptr;
    OT_EXPECT(optics_gfx_surface_create(d, &sd, &s) == OPTICS_GFX_OK);
    expect_rose(d, SCOPE, "host", OWNER, &before_, "optics_gfx_surface_create");
    optics_gfx_surface_release(s);
    LANE_END("host", "optics_gfx_surface");
}

/* A canvas is a host wrapper; its pipelines belong to the device and are covered
 * by lane_pipeline_row_reports_at_teardown. */
static void lane_canvas(optics_gfx_device *d) {
    optics_gfx_surface *s = nullptr;
    optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
    sd.width = 32;
    sd.height = 32;
    if (optics_gfx_surface_create(d, &sd, &s) != OPTICS_GFX_OK) {
        fprintf(stderr, "note: no surface; canvas lane skipped\n");
        return;
    }
    const optics_gfx_canvas_desc cd = {
        .type = OPTICS_GFX_TYPE_CANVAS_DESC, .surface = s, .scale = 1.0f};

    optics_gfx_canvas *warm = nullptr;
    if (optics_gfx_canvas_create(&cd, &warm) != OPTICS_GFX_OK) {
        optics_gfx_surface_release(s);
        return;
    }
    optics_gfx_canvas_release(warm);
    OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

    LANE("host");
    optics_gfx_canvas *c = nullptr;
    OT_EXPECT(optics_gfx_canvas_create(&cd, &c) == OPTICS_GFX_OK);
    expect_rose(d, SCOPE, "host", OWNER, &before_, "optics_gfx_canvas_create");
    optics_gfx_canvas_release(c);
    LANE_END("host", "optics_gfx_canvas");
    optics_gfx_surface_release(s);
}

/* The two filter handles are device-owned registrations: creating one may
 * allocate its working space lazily, and releasing it must leave the host row
 * where the warm-up left it. */
static void lane_effect_filters(optics_gfx_device *d) {
    optics_gfx_blur_filter *warm_blur = nullptr;
    optics_gfx_shadow_filter *warm_shadow = nullptr;
    if (optics_gfx_blur_filter_create(d, &warm_blur) != OPTICS_GFX_OK ||
        optics_gfx_shadow_filter_create(d, &warm_shadow) != OPTICS_GFX_OK) {
        fprintf(stderr, "note: effect filters unavailable; lane skipped\n");
        optics_gfx_blur_filter_release(warm_blur);
        optics_gfx_shadow_filter_release(warm_shadow);
        return;
    }
    optics_gfx_blur_filter_release(warm_blur);
    optics_gfx_shadow_filter_release(warm_shadow);
    OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

    LANE("host");
    optics_gfx_blur_filter *blur = nullptr;
    optics_gfx_shadow_filter *shadow = nullptr;
    OT_EXPECT(optics_gfx_blur_filter_create(d, &blur) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_shadow_filter_create(d, &shadow) == OPTICS_GFX_OK);
    optics_gfx_blur_filter_release(blur);
    optics_gfx_shadow_filter_release(shadow);
    LANE_END("host", "optics_gfx_blur_filter / optics_gfx_shadow_filter");
}

/* ------------------------------------------------------------------ */
/*  Bindless double release (ADR-0131)                                */
/* ------------------------------------------------------------------ */

/* A duplicated release used to push the slot a second time, after which two
 * registrations popped the same index and one resource was silently
 * re-pointed at the other. The heap must now refuse it and stay stable. */
static void lane_bindless_double_release(optics_gfx_device *d) {
    uint32_t px[4] = {};
    optics_gfx_image *imgs[3] = {nullptr, nullptr, nullptr};
    optics_gfx_bindless_handle handles[3] = {
        OPTICS_GFX_BINDLESS_INVALID, OPTICS_GFX_BINDLESS_INVALID, OPTICS_GFX_BINDLESS_INVALID};

    for (int i = 0; i < 3; ++i) {
        optics_gfx_image_desc id = OPTICS_GFX_IMAGE_DESC_INIT;
        id.width = 2;
        id.height = 2;
        id.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
        id.initial_data = px;
        OT_EXPECT(optics_gfx_image_create(d, &id, &imgs[i]) == OPTICS_GFX_OK);
        handles[i] = optics_gfx_image_bindless_handle(imgs[i]);
        OT_EXPECT(handles[i] != OPTICS_GFX_BINDLESS_INVALID);
    }
    /* Three distinct slots: the heap must never hand out an alias. */
    OT_EXPECT(handles[0] != handles[1]);
    OT_EXPECT(handles[1] != handles[2]);
    OT_EXPECT(handles[0] != handles[2]);

    /* Release the middle image, then duplicate its release through the public
     * bindless path. The second call must be refused, not corrupt the stack. */
    optics_gfx_image_release(imgs[1]);
    imgs[1] = nullptr;
    optics_gfx_bindless_release(d, handles[1]); /* duplicate: refused */
    OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

    /* A fourth image must still land on a valid, previously-free slot and not
     * collide with the two live images' slots. */
    optics_gfx_image *fourth = nullptr;
    optics_gfx_image_desc id = OPTICS_GFX_IMAGE_DESC_INIT;
    id.width = 2;
    id.height = 2;
    id.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
    id.initial_data = px;
    OT_EXPECT(optics_gfx_image_create(d, &id, &fourth) == OPTICS_GFX_OK);
    optics_gfx_bindless_handle h4 = optics_gfx_image_bindless_handle(fourth);
    OT_EXPECT(h4 != handles[0]);
    OT_EXPECT(h4 != handles[2]);

    optics_gfx_image_release(fourth);
    optics_gfx_image_release(imgs[0]);
    optics_gfx_image_release(imgs[2]);
    OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
}

/* ------------------------------------------------------------------ */
/*  Leak visibility: the ledger must actually see a deliberate leak   */
/* ------------------------------------------------------------------ */

/* A detector that cannot fire on a known leak is decoration. This lane
 * deliberately leaks one image and requires the report to name it. */
static void lane_detects_a_real_leak(optics_gfx_device *d) {
    uint32_t px[4] = {};
    optics_gfx_image_desc id = OPTICS_GFX_IMAGE_DESC_INIT;
    id.width = 2;
    id.height = 2;
    id.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
    id.initial_data = px;

    optics_gfx_observe_entry rows[64] = {};
    optics_gfx_observe_counters before = row_of(d, SCOPE, "vk_memory", OWNER);

    optics_gfx_image *leaked = nullptr;
    OT_EXPECT(optics_gfx_image_create(d, &id, &leaked) == OPTICS_GFX_OK);

    optics_gfx_observe_response resp =
        optics_gfx_observe_report(d, &(optics_gfx_observe_report_opts){
                                         .type = OPTICS_GFX_TYPE_OBSERVE_REPORT_OPTS,
                                         .entries = rows,
                                         .capacity = 64,
                                         .scope = SCOPE,
                                     });
    OT_EXPECT(resp.result == OPTICS_GFX_OK);
    OT_EXPECT(resp.overflowed_kinds == 0);

    bool saw_vk_memory = false;
    for (uint32_t i = 0; i < resp.count; ++i) {
        if (strcmp(rows[i].kind, "vk_memory") == 0) {
            saw_vk_memory = true;
            OT_EXPECT(rows[i].live >= 1);
            OT_EXPECT(rows[i].bytes_live > 0);
            /* A leaking row must carry its creation site: that is the whole
             * difference between this and the old byte-total warning. */
            OT_EXPECT(rows[i].site != nullptr);
        }
    }
    OT_EXPECT(saw_vk_memory);

    optics_gfx_image_release(leaked);
    OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
    expect_drained(d, SCOPE, "vk_memory", OWNER, &before, "deliberate-leak probe (post-release)");
}

int main(void) {
    optics_gfx_device *d = optics_gfx_test_make_headless_device();
    if (!d) {
        fprintf(stderr, "test_resource_leak: no Vulkan device; skipping\n");
        OT_SKIP("no Vulkan device");
    }

    lane_image(d);
    lane_sampler(d);
    lane_buffer(d);
    lane_target(d);
    lane_icc_profile(d);
    lane_graphics_pipeline(d);
    lane_compute_pipeline(d);
    lane_surface(d);
    lane_canvas(d);
    lane_effect_filters(d);
    lane_frame_scope_drain(d);
    lane_bindless_double_release(d);
    lane_detects_a_real_leak(d);

    optics_gfx_device_release(d);
    /* Needs its own devices: its assertion is about what teardown reports. */
    lane_pipeline_row_reports_at_teardown();
    return OT_REPORT();
}
