/* Resource lifetimes (ADR-0130). Warm caches once, then require the live
 * object and byte counts to return to the baseline after the GPU drains. */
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

#define SCOPE OPTICS_GFX_SCOPE_DEVICE
#define OWNER "gfx/core"

static optics_gfx_observe_counters row_of(optics_gfx_device *d, const char *kind) {
    optics_gfx_observe_counters counters = {};
    optics_gfx_result result = optics_gfx_observe_read_counters(
        d, &(optics_gfx_observe_read_counters_opts){
               .scope = SCOPE, .kind = kind, .owner = OWNER, .out = &counters});
    /* Rows are interned on first use. */
    OT_REQUIRE(result == OPTICS_GFX_OK || result == OPTICS_GFX_ERROR_OUT_OF_RANGE);
    return counters;
}

static void expect_drained(optics_gfx_device *d, const char *kind,
                           optics_gfx_observe_counters before, const char *what) {
    optics_gfx_observe_counters after = row_of(d, kind);
    if (after.live != before.live || after.bytes_live != before.bytes_live)
        fprintf(stderr, "%s (%s): live %llu -> %llu, bytes %llu -> %llu\n", what, kind,
                (unsigned long long)before.live, (unsigned long long)after.live,
                (unsigned long long)before.bytes_live, (unsigned long long)after.bytes_live);
    OT_EXPECT(after.live == before.live);
    OT_EXPECT(after.bytes_live == before.bytes_live);
}

static void make_image(optics_gfx_device *d, uint32_t w, uint32_t h, optics_gfx_image **out) {
    uint32_t px[64 * 64];
    memset(px, 0x5a, sizeof px);
    optics_gfx_image_desc id = OPTICS_GFX_IMAGE_DESC_INIT;
    id.width = w;
    id.height = h;
    id.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
    id.initial_data = px;
    *out = nullptr;
    OT_REQUIRE(optics_gfx_image_create(d, &id, out) == OPTICS_GFX_OK);
}

static void drop_image(optics_gfx_device *d, optics_gfx_image *im) {
    optics_gfx_image_release(im);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
}

/* Observe the image while it is live. Cached allocations may already exist. */
static void expect_image_report(optics_gfx_device *d, uint64_t images, uint64_t bytes) {
    optics_gfx_observe_entry rows[64] = {};
    optics_gfx_observe_response report =
        optics_gfx_observe_report(d, &(optics_gfx_observe_report_opts){
                                         .type = OPTICS_GFX_TYPE_OBSERVE_REPORT_OPTS,
                                         .entries = rows,
                                         .capacity = 64,
                                         .scope = SCOPE,
                                     });
    OT_REQUIRE(report.result == OPTICS_GFX_OK);
    OT_EXPECT(report.count == report.total);
    OT_EXPECT(report.overflowed_kinds == 0);
    bool found_image = false;
    bool found_memory = false;
    for (uint32_t i = 0; i < report.count; ++i) {
        if (strcmp(rows[i].owner, OWNER) != 0)
            continue;
        if (strcmp(rows[i].kind, "vk_image") == 0) {
            found_image = true;
            OT_EXPECT(rows[i].live == images + 1);
            OT_EXPECT(rows[i].site != nullptr);
        }
        if (strcmp(rows[i].kind, "vk_memory") == 0) {
            found_memory = true;
            OT_EXPECT(rows[i].bytes_live > bytes);
            OT_EXPECT(rows[i].site != nullptr);
        }
    }
    OT_EXPECT(found_image && found_memory);
}

static void lane_image(optics_gfx_device *d) {
    optics_gfx_image *warm = nullptr;
    make_image(d, 8, 8, &warm);
    drop_image(d, warm); /* warm-up: absorb pool/staging one-time growth */

    optics_gfx_observe_counters before = row_of(d, "vk_image");
    optics_gfx_observe_counters bindless_before = row_of(d, "bindless");
    optics_gfx_observe_counters mem_before = row_of(d, "vk_memory");

    optics_gfx_image *img = nullptr;
    make_image(d, 8, 8, &img);
    expect_image_report(d, before.live, mem_before.bytes_live);
    drop_image(d, img);
    expect_drained(d, "vk_image", before, "optics_gfx_image");
    expect_drained(d, "bindless", bindless_before, "optics_gfx_image bindless slot");
    expect_drained(d, "vk_memory", mem_before, "optics_gfx_image device memory");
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
    OT_REQUIRE(optics_gfx_sampler_create(d, &sd, &warm) == OPTICS_GFX_OK);
    optics_gfx_sampler_release(warm);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

    optics_gfx_observe_counters before = row_of(d, "vk_sampler");
    optics_gfx_sampler *s = nullptr;
    OT_REQUIRE(optics_gfx_sampler_create(d, &sd, &s) == OPTICS_GFX_OK);
    OT_EXPECT(row_of(d, "vk_sampler").live > before.live);
    optics_gfx_sampler_release(s);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
    expect_drained(d, "vk_sampler", before, "optics_gfx_sampler");
}

static void lane_buffer(optics_gfx_device *d) {
    optics_gfx_buffer_desc bd = OPTICS_GFX_BUFFER_DESC_INIT;
    bd.size = 4096;
    bd.usage = OPTICS_GFX_BUFFER_USAGE_STORAGE;
    bd.location = OPTICS_GFX_BUFFER_HOST_VISIBLE;
    bd.device_address = true;

    optics_gfx_buffer *warm = nullptr;
    OT_REQUIRE(optics_gfx_buffer_create(d, &bd, &warm) == OPTICS_GFX_OK);
    optics_gfx_buffer_release(warm);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

    optics_gfx_observe_counters before = row_of(d, "vk_buffer");
    optics_gfx_observe_counters mem_before = row_of(d, "vk_memory");
    optics_gfx_buffer *b = nullptr;
    OT_REQUIRE(optics_gfx_buffer_create(d, &bd, &b) == OPTICS_GFX_OK);
    OT_EXPECT(row_of(d, "vk_buffer").live > before.live);
    optics_gfx_buffer_release(b);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
    expect_drained(d, "vk_buffer", before, "optics_gfx_buffer");
    expect_drained(d, "vk_memory", mem_before, "optics_gfx_buffer device memory");
}

static void lane_target(optics_gfx_device *d) {
    optics_gfx_target_desc td = OPTICS_GFX_TARGET_DESC_INIT;
    td.usage = OPTICS_GFX_TARGET_COLOR;
    td.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
    td.width = 32;
    td.height = 32;

    optics_gfx_target *warm = nullptr;
    OT_REQUIRE(optics_gfx_target_create(d, &td, &warm) == OPTICS_GFX_OK);
    optics_gfx_target_release(warm);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

    optics_gfx_observe_counters before = row_of(d, "vk_target");
    optics_gfx_target *t = nullptr;
    OT_REQUIRE(optics_gfx_target_create(d, &td, &t) == OPTICS_GFX_OK);
    OT_EXPECT(row_of(d, "vk_target").live > before.live);
    optics_gfx_target_release(t);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
    expect_drained(d, "vk_target", before, "optics_gfx_target");
}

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
    OT_REQUIRE(optics_gfx_graphics_pipeline_create(d, &pd, &warm) == OPTICS_GFX_OK);
    optics_gfx_graphics_pipeline_release(warm);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

    optics_gfx_observe_counters before = row_of(d, "vk_pipeline");
    optics_gfx_graphics_pipeline *gp = nullptr;
    OT_REQUIRE(optics_gfx_graphics_pipeline_create(d, &pd, &gp) == OPTICS_GFX_OK);
    OT_EXPECT(row_of(d, "vk_pipeline").live > before.live);

    optics_gfx_graphics_pipeline_release(gp);
    optics_gfx_observe_counters parked = row_of(d, "vk_pipeline");
    OT_EXPECT(parked.live == before.live + 1u);
    if (parked.live != before.live + 1u)
        fprintf(stderr,
                "  wrapper release drained the object row: the VkPipeline was not "
                "deferred (live %llu, expected %llu)\n",
                (unsigned long long)parked.live, (unsigned long long)(before.live + 1u));

    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
    expect_drained(d, "vk_pipeline", before, "optics_gfx_graphics_pipeline");
}

static void lane_compute_pipeline(optics_gfx_device *d) {
    optics_gfx_compute_pipeline_desc pd = OPTICS_GFX_COMPUTE_PIPELINE_DESC_INIT;
    pd.spirv = (const uint32_t *)fill_pattern_comp_spv;
    pd.spirv_word_count = sizeof(fill_pattern_comp_spv) / sizeof(uint32_t);
    pd.push_constant_bytes = 16;
    optics_gfx_compute_pipeline *warm = nullptr;
    OT_REQUIRE(optics_gfx_compute_pipeline_create(d, &pd, &warm) == OPTICS_GFX_OK);
    optics_gfx_compute_pipeline_release(warm);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

    optics_gfx_observe_counters before = row_of(d, "vk_pipeline");
    optics_gfx_compute_pipeline *cp = nullptr;
    OT_REQUIRE(optics_gfx_compute_pipeline_create(d, &pd, &cp) == OPTICS_GFX_OK);
    OT_EXPECT(row_of(d, "vk_pipeline").live > before.live);

    optics_gfx_compute_pipeline_release(cp);
    optics_gfx_observe_counters parked = row_of(d, "vk_pipeline");
    OT_EXPECT(parked.live == before.live + 1u);

    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
    expect_drained(d, "vk_pipeline", before, "optics_gfx_compute_pipeline");
}

/* ------------------------------------------------------------------ */
/*  Pipeline objects cannot outlive the device                        */
/* ------------------------------------------------------------------ */

/* The canvas cache owns pipelines until device teardown. Check the actual
 * report, including a positive control while a compute pipeline is live. */
typedef struct leak_report {
    unsigned total;
    bool pipeline;
    bool layout;
    bool factory_site;
    bool teardown_probe;
} leak_report;

static void capture_leak(optics_gfx_log_level level, const char *file, int line, const char *fmt,
                         const char *msg, void *user) {
    if (level < OPTICS_GFX_LOG_WARN || !file || strcmp(file, "observe") != 0)
        return;
    leak_report *report = user;
    report->total++;
    OT_REQUIRE(msg != nullptr);
    if (level >= OPTICS_GFX_LOG_ERROR)
        fprintf(stderr, "%s\n", msg);
    if (strstr(msg, "kind=teardown_probe "))
        report->teardown_probe = true;
    if (strstr(msg, "kind=vk_layout "))
        report->layout = true;
    if (strstr(msg, "kind=vk_pipeline ")) {
        report->pipeline = true;
        report->factory_site =
            strstr(msg, "site=vulkan/objects.c:optics_gfx_vk_create_") != nullptr;
    }
}

static optics_gfx_device *reporting_device(leak_report *report) {
    optics_gfx_observe_opts observe = {
        .type = OPTICS_GFX_TYPE_OBSERVE_OPTS, .log = capture_leak, .log_user = report};
    optics_gfx_device_desc dd = OPTICS_GFX_DEVICE_DESC_INIT;
    dd.headless = true;
    dd.next = &observe;
    optics_gfx_device *d = nullptr;
    OT_REQUIRE(optics_gfx_device_create(&dd, &d) == OPTICS_GFX_OK);
    return d;
}

static void test_cache_teardown(void) {
    leak_report report = {};
    optics_gfx_device *d = reporting_device(&report);
    optics_gfx_surface *s = nullptr;
    optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
    sd.width = 32;
    sd.height = 32;
    OT_REQUIRE(optics_gfx_surface_create(d, &sd, &s) == OPTICS_GFX_OK);
    OT_EXPECT(row_of(d, "vk_fence").live > 0);
    OT_EXPECT(row_of(d, "vk_cmd").live > 0);

    optics_gfx_canvas *canvas = nullptr;
    optics_gfx_canvas_desc cd = OPTICS_GFX_CANVAS_DESC_INIT;
    cd.surface = s;
    OT_REQUIRE(optics_gfx_canvas_create(&cd, &canvas) == OPTICS_GFX_OK);
    optics_gfx_frame *frame = nullptr;
    optics_gfx_color clear = optics_gfx_color_rgba(0, 0, 0, 255);
    OT_REQUIRE(optics_gfx_surface_begin_frame(s, nullptr, &frame) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_canvas_begin(
                   canvas, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                          .frame = frame,
                                                          .clear_color = &clear}) == OPTICS_GFX_OK);
    optics_gfx_canvas_fill_rect_color(canvas, (optics_gfx_rect){0, 0, 16, 16},
                                      optics_gfx_color_rgba(255, 0, 0, 255));
    OT_REQUIRE(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
    OT_EXPECT(row_of(d, "vk_pipeline").live > 0);
    optics_gfx_canvas_release(canvas);
    const uint64_t pools = row_of(d, "vk_cmd").live;
    optics_gfx_surface_release(s);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
    OT_EXPECT(row_of(d, "vk_fence").live == 0);
    /* Transient command pools can stay cached until device teardown. */
    OT_EXPECT(row_of(d, "vk_cmd").live < pools);
    OT_EXPECT(row_of(d, "vk_query").live == 0);

    /* A synthetic row proves that the final release actually emitted the
     * report. No real handle or allocation is left outstanding. */
    OT_REQUIRE(OPTICS_GFX_OBSERVE_ACQUIRE(d, SCOPE, OPTICS_GFX_LIFETIME_CONTEXT, "teardown_probe",
                                          "tests/observe", 0, OPTICS_GFX_SITE_NONE));
    optics_gfx_device_release(d);
    OT_EXPECT(report.teardown_probe && report.total == 1);
}

static void test_live_pipeline_report(void) {
    leak_report report = {};
    optics_gfx_device *d = reporting_device(&report);
    optics_gfx_compute_pipeline *live = nullptr;
    optics_gfx_compute_pipeline_desc pd = OPTICS_GFX_COMPUTE_PIPELINE_DESC_INIT;
    pd.spirv = (const uint32_t *)fill_pattern_comp_spv;
    pd.spirv_word_count = sizeof(fill_pattern_comp_spv) / sizeof(uint32_t);
    pd.push_constant_bytes = 16;
    OT_REQUIRE(optics_gfx_compute_pipeline_create(d, &pd, &live) == OPTICS_GFX_OK);
    optics_gfx_observe_report_emit(d, SCOPE);
    OT_EXPECT(report.pipeline && report.layout && report.factory_site);

    optics_gfx_compute_pipeline_release(live);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
    report = (leak_report){};
    optics_gfx_observe_report_emit(d, SCOPE);
    OT_EXPECT(!report.pipeline && !report.layout);
    report = (leak_report){};
    optics_gfx_device_release(d);
    OT_EXPECT(report.total == 0);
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
 * test_cache_teardown, which draws on a surface. */
static void lane_surface(optics_gfx_device *d) {
    optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
    sd.width = 32;
    sd.height = 32;

    optics_gfx_surface *warm = nullptr;
    OT_REQUIRE(optics_gfx_surface_create(d, &sd, &warm) == OPTICS_GFX_OK);
    optics_gfx_surface_release(warm);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

    optics_gfx_observe_counters before = row_of(d, "host");
    optics_gfx_surface *s = nullptr;
    OT_REQUIRE(optics_gfx_surface_create(d, &sd, &s) == OPTICS_GFX_OK);
    OT_EXPECT(row_of(d, "host").live > before.live);
    optics_gfx_surface_release(s);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
    expect_drained(d, "host", before, "optics_gfx_surface");
}

/* The canvas owns its wrapper. test_cache_teardown checks the device pipelines. */
static void lane_canvas(optics_gfx_device *d) {
    optics_gfx_surface *s = nullptr;
    optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
    sd.width = 32;
    sd.height = 32;
    OT_REQUIRE(optics_gfx_surface_create(d, &sd, &s) == OPTICS_GFX_OK);
    const optics_gfx_canvas_desc cd = {
        .type = OPTICS_GFX_TYPE_CANVAS_DESC, .surface = s, .scale = 1.0f};

    optics_gfx_canvas *warm = nullptr;
    OT_REQUIRE(optics_gfx_canvas_create(&cd, &warm) == OPTICS_GFX_OK);
    optics_gfx_canvas_release(warm);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

    optics_gfx_observe_counters before = row_of(d, "host");
    optics_gfx_canvas *c = nullptr;
    OT_REQUIRE(optics_gfx_canvas_create(&cd, &c) == OPTICS_GFX_OK);
    OT_EXPECT(row_of(d, "host").live > before.live);
    optics_gfx_canvas_release(c);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
    expect_drained(d, "host", before, "optics_gfx_canvas");
    optics_gfx_surface_release(s);
}

/* The two filter handles are device-owned registrations: creating one may
 * allocate its working space lazily, and releasing it must leave the host row
 * where the warm-up left it. */
static void lane_effect_filters(optics_gfx_device *d) {
    optics_gfx_blur_filter *warm_blur = nullptr;
    optics_gfx_shadow_filter *warm_shadow = nullptr;
    OT_REQUIRE(optics_gfx_blur_filter_create(d, &warm_blur) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_shadow_filter_create(d, &warm_shadow) == OPTICS_GFX_OK);
    optics_gfx_blur_filter_release(warm_blur);
    optics_gfx_shadow_filter_release(warm_shadow);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

    optics_gfx_observe_counters before = row_of(d, "host");
    optics_gfx_blur_filter *blur = nullptr;
    optics_gfx_shadow_filter *shadow = nullptr;
    OT_REQUIRE(optics_gfx_blur_filter_create(d, &blur) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_shadow_filter_create(d, &shadow) == OPTICS_GFX_OK);
    OT_EXPECT(row_of(d, "host").live == before.live + 2);
    optics_gfx_blur_filter_release(blur);
    optics_gfx_shadow_filter_release(shadow);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
    expect_drained(d, "host", before, "optics_gfx_blur_filter / optics_gfx_shadow_filter");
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
        OT_REQUIRE(optics_gfx_image_create(d, &id, &imgs[i]) == OPTICS_GFX_OK);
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
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

    /* A fourth image must still land on a valid, previously-free slot and not
     * collide with the two live images' slots. */
    optics_gfx_image *fourth = nullptr;
    optics_gfx_image_desc id = OPTICS_GFX_IMAGE_DESC_INIT;
    id.width = 2;
    id.height = 2;
    id.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
    id.initial_data = px;
    OT_REQUIRE(optics_gfx_image_create(d, &id, &fourth) == OPTICS_GFX_OK);
    optics_gfx_bindless_handle h4 = optics_gfx_image_bindless_handle(fourth);
    OT_EXPECT(h4 != handles[0]);
    OT_EXPECT(h4 != handles[2]);

    optics_gfx_image_release(fourth);
    optics_gfx_image_release(imgs[0]);
    optics_gfx_image_release(imgs[2]);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
}

int main(void) {
    optics_gfx_device *d = optics_gfx_test_make_headless_device();
    if (!d)
        OT_SKIP("no Vulkan device");

    lane_image(d);
    lane_sampler(d);
    lane_buffer(d);
    lane_target(d);
    lane_graphics_pipeline(d);
    lane_compute_pipeline(d);
    lane_surface(d);
    lane_canvas(d);
    lane_effect_filters(d);
    lane_frame_scope_drain(d);
    lane_bindless_double_release(d);

    optics_gfx_device_release(d);
    /* Needs its own devices: its assertion is about what teardown reports. */
    test_cache_teardown();
    test_live_pipeline_report();
    return OT_REPORT();
}
