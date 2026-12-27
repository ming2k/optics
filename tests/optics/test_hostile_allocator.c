/* Exercise the caller's allocator across gfx, text and UI (ADR-0135).
 * Tag allocations, track live bytes and fail the Nth allocation to check
 * recovery and cleanup after an out-of-memory error.
 */
#include "gfx_test.h"
#include "icc_testkit.h"
#include "optics_test.h"

#include <optics/gfx.h>
#include <optics/gfx/observe.h>
#include <optics/text.h>
#include <optics/ui.h>

#include <stdalign.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC_LIVE UINT64_C(0x4f50544c49564531) /* "OPTLIVE1" */
#define MAGIC_DEAD UINT64_C(0x4f50544445414431) /* "OPTDEAD1" */

typedef struct block_hdr {
    alignas(max_align_t) uint64_t magic;
    size_t bytes;
    size_t offset; /* index into g_blocks for accounting */
} block_hdr;

#define MAX_BLOCKS 4096

static void *g_blocks[MAX_BLOCKS]; /* hdr pointers we handed out */
static size_t g_block_bytes[MAX_BLOCKS];
static int g_block_count;
static size_t g_live_bytes;
static size_t g_peak_bytes;
static uint64_t g_allocs, g_frees;
static uint64_t g_fail_at; /* fail the Nth allocation; 0 = never */
static uint64_t g_alloc_seq;
static int g_violations;

static void note_violation(const char *what) {
    fprintf(stderr, "FAIL %s: %s\n", __FILE__, what);
    g_violations++;
}

static void *hostile_alloc(size_t bytes, void *user) {
    (void)user;
    g_alloc_seq++;
    if (g_fail_at && g_alloc_seq == g_fail_at)
        return nullptr;
    if (g_block_count >= MAX_BLOCKS)
        return nullptr;
    /* Deliberately NOT zeroed: the contract says optics_gfx_device_alloc zeroes it,
     * so a caller relying on that must be caught if it is not done. */
    block_hdr *h = malloc(sizeof(*h) + bytes);
    if (!h)
        return nullptr;
    memset(h + 1, 0xa5, bytes);
    h->magic = MAGIC_LIVE;
    h->bytes = bytes;
    h->offset = (size_t)g_block_count;
    g_blocks[g_block_count] = h;
    g_block_bytes[g_block_count] = bytes;
    g_block_count++;
    g_live_bytes += bytes;
    if (g_live_bytes > g_peak_bytes)
        g_peak_bytes = g_live_bytes;
    g_allocs++;
    return (void *)(h + 1);
}

static void hostile_free(void *ptr, void *user) {
    (void)user;
    if (!ptr)
        return;
    block_hdr *h = ((block_hdr *)ptr) - 1;
    if (h->magic != MAGIC_LIVE) {
        note_violation("free() of a pointer the hostile allocator did not produce");
        return;
    }
    if (h->offset >= (size_t)g_block_count || g_blocks[h->offset] != h) {
        note_violation("double free or stale pointer in hostile allocator");
        return;
    }
    h->magic = MAGIC_DEAD;
    g_live_bytes -= h->bytes;
    g_blocks[h->offset] = nullptr;
    g_frees++;
    free(h);
}

static const optics_gfx_allocator HOSTILE = {
    .alloc = hostile_alloc,
    .free = hostile_free,
    .user = nullptr,
};

static bool text_error_logged;

static void capture_log(optics_gfx_log_level level, const char *category, int line, const char *fmt,
                        const char *msg, void *user) {
    if (level == OPTICS_GFX_LOG_ERROR && category && strcmp(category, "text") == 0)
        text_error_logged = true;
    optics_gfx_console_logger(level, category, line, fmt, msg, user);
}

static optics_gfx_device *make_hostile_device(void) {
    optics_gfx_device_desc dd = OPTICS_GFX_DEVICE_DESC_INIT;
    dd.headless = true;
    dd.allocator = HOSTILE;
    dd.log = capture_log;
    optics_gfx_device *d = nullptr;
    if (optics_gfx_device_create(&dd, &d) != OPTICS_GFX_OK)
        return nullptr;
    return d;
}

/* --- 1. the entry point itself ---------------------------------------- */

static void lane_funnel_contract(optics_gfx_device *d) {
    size_t before = g_live_bytes;

    void *p = nullptr;
    optics_gfx_result r = optics_gfx_device_alloc(d,
                                                  &(optics_gfx_device_alloc_opts){
                                                      .type = OPTICS_GFX_TYPE_DEVICE_ALLOC_OPTS,
                                                      .bytes = 128,
                                                      .owner = "tests/hostile",
                                                      .kind = "probe",
                                                      .scope = OPTICS_GFX_SCOPE_DEVICE,
                                                  },
                                                  &p);
    OT_EXPECT(r == OPTICS_GFX_OK);
    OT_REQUIRE(p != nullptr);
    /* It must be OUR memory, not libc's. */
    OT_EXPECT(g_live_bytes == before + 128);

    /* Contract: returned memory is zeroed, even though our allocator does not
     * zero it. */
    bool all_zero = true;
    for (size_t i = 0; i < 128; ++i)
        if (((unsigned char *)p)[i] != 0)
            all_zero = false;
    OT_EXPECT(all_zero);

    /* The ledger must show the row under the caller's owner, not gfx's. */
    optics_gfx_observe_counters c = {};
    OT_EXPECT(optics_gfx_observe_read_counters(
                  d, &(optics_gfx_observe_read_counters_opts){.scope = OPTICS_GFX_SCOPE_DEVICE,
                                                              .kind = "probe",
                                                              .owner = "tests/hostile",
                                                              .out = &c}) == OPTICS_GFX_OK);
    OT_EXPECT(c.live == 1);

    optics_gfx_device_free(d, &(optics_gfx_device_free_opts){
                                  .type = OPTICS_GFX_TYPE_DEVICE_FREE_OPTS,
                                  .ptr = p,
                                  .owner = "tests/hostile",
                                  .kind = "probe",
                                  .scope = OPTICS_GFX_SCOPE_DEVICE,
                              });
    OT_EXPECT(g_live_bytes == before);
    OT_EXPECT(optics_gfx_observe_read_counters(
                  d, &(optics_gfx_observe_read_counters_opts){.scope = OPTICS_GFX_SCOPE_DEVICE,
                                                              .kind = "probe",
                                                              .owner = "tests/hostile",
                                                              .out = &c}) == OPTICS_GFX_OK &&
              c.live == 0);
}

/* Missing owner/kind is rejected, not defaulted: an unattributable allocation
 * is the defect this contract exists to remove. */
static void lane_funnel_rejects_unattributed(optics_gfx_device *d) {
    void *p = (void *)0x1;
    OT_EXPECT(optics_gfx_device_alloc(d,
                                      &(optics_gfx_device_alloc_opts){
                                          .type = OPTICS_GFX_TYPE_DEVICE_ALLOC_OPTS,
                                          .bytes = 16,
                                      },
                                      &p) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    OT_EXPECT(p == nullptr);

    OT_EXPECT(optics_gfx_device_alloc(d, nullptr, &p) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    OT_EXPECT(optics_gfx_device_alloc(d,
                                      &(optics_gfx_device_alloc_opts){
                                          .type = OPTICS_GFX_TYPE_DEVICE_ALLOC_OPTS,
                                          .bytes = 0,
                                          .owner = "x",
                                          .kind = "y",
                                      },
                                      &p) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
}

/* OOM is reported, not papered over. */
static void lane_funnel_oom(optics_gfx_device *d) {
    size_t before = g_live_bytes;
    g_fail_at = g_alloc_seq + 1; /* fail the very next allocation */
    void *p = nullptr;
    optics_gfx_result r = optics_gfx_device_alloc(d,
                                                  &(optics_gfx_device_alloc_opts){
                                                      .type = OPTICS_GFX_TYPE_DEVICE_ALLOC_OPTS,
                                                      .bytes = 64,
                                                      .owner = "tests/hostile",
                                                      .kind = "oom",
                                                      .scope = OPTICS_GFX_SCOPE_DEVICE,
                                                  },
                                                  &p);
    g_fail_at = 0;
    OT_EXPECT(r == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
    OT_EXPECT(p == nullptr);
    /* A failed allocation must not leave a ledger row behind. */
    OT_EXPECT(g_live_bytes == before);
    optics_gfx_observe_counters c = {};
    OT_EXPECT(optics_gfx_observe_read_counters(
                  d, &(optics_gfx_observe_read_counters_opts){.scope = OPTICS_GFX_SCOPE_DEVICE,
                                                              .kind = "oom",
                                                              .owner = "tests/hostile",
                                                              .out = &c}) != OPTICS_GFX_OK ||
              c.live == 0);
}

/* --- 2. peer libraries must route through it -------------------------- */

/* A failed font allocation falls back to a working measure-only context.
 * The device must count that context until its last reference is released. */
static void lane_text_fallback(optics_gfx_device *d) {
    const size_t before = g_live_bytes;
    const optics_text_desc desc = {.device = d};
    optics_text_ctx *text = nullptr;
    g_fail_at = g_alloc_seq + 1;
    OT_EXPECT(optics_text_create(&desc, &text) == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
    OT_REQUIRE(text == nullptr);
    OT_EXPECT(g_live_bytes == before);

    text_error_logged = false;
    g_fail_at = g_alloc_seq + 2;
    optics_gfx_result result = optics_text_create(&desc, &text);
    g_fail_at = 0;
    OT_REQUIRE(result == OPTICS_GFX_OK && text != nullptr);
    OT_EXPECT(g_live_bytes > before);
    OT_EXPECT(text_error_logged);
    optics_text_stats stats = {};
    optics_text_get_stats(text, &stats);
    OT_EXPECT(stats.glyph_cap == 0);
    optics_text_metrics metrics =
        optics_text_measure(text, &(optics_text_measure_opts){.utf8 = "A", .len = 1});
    OT_EXPECT(metrics.width > 0);

    optics_gfx_observe_counters counters = {};
    const optics_gfx_observe_read_counters_opts query = {
        .scope = OPTICS_GFX_SCOPE_CONTEXT,
        .kind = "context",
        .owner = "text/core",
        .out = &counters,
    };
    OT_EXPECT(optics_gfx_observe_read_counters(d, &query) == OPTICS_GFX_OK);
    OT_EXPECT(counters.live == 1);
    optics_text_ctx *retained = optics_text_retain(text);
    OT_REQUIRE(retained == text);
    optics_text_release(text);
    OT_EXPECT(optics_gfx_observe_read_counters(d, &query) == OPTICS_GFX_OK);
    OT_EXPECT(counters.live == 1);
    optics_text_release(retained);
    OT_EXPECT(optics_gfx_observe_read_counters(d, &query) == OPTICS_GFX_OK);
    OT_EXPECT(counters.live == 0);
    OT_EXPECT(g_live_bytes == before);

    /* A successful atlas upload warms the device staging buffer and transient
     * command pool. Include both in the baseline for the UI lifetime test. */
    OT_REQUIRE(optics_text_create(&desc, &text) == OPTICS_GFX_OK && text != nullptr);
    OT_EXPECT(optics_gfx_observe_read_counters(d, &query) == OPTICS_GFX_OK);
    OT_EXPECT(counters.live == 1);
    optics_text_release(text);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_observe_read_counters(d, &query) == OPTICS_GFX_OK);
    OT_EXPECT(counters.live == 0);
}

static void lane_ui_uses_funnel(optics_gfx_device *d) {
    const size_t baseline = g_live_bytes;
    const optics_ui_desc desc = {.device = d};
    optics_ui *ui = nullptr;
    /* Fail the context, frame arena and initial node store in turn. */
    for (uint64_t offset = 1; offset <= 3; ++offset) {
        g_fail_at = g_alloc_seq + offset;
        OT_EXPECT(optics_ui_create(&desc, &ui) == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
        g_fail_at = 0;
        OT_REQUIRE(ui == nullptr);
        OT_EXPECT(g_live_bytes == baseline);
    }
    OT_REQUIRE(optics_ui_create(&desc, &ui) == OPTICS_GFX_OK && ui != nullptr);
    optics_gfx_observe_counters context = {};
    const optics_gfx_observe_read_counters_opts query = {
        .scope = OPTICS_GFX_SCOPE_CONTEXT,
        .kind = "context",
        .owner = "ui/core",
        .out = &context,
    };
    OT_EXPECT(optics_gfx_observe_read_counters(d, &query) == OPTICS_GFX_OK);
    OT_EXPECT(context.live == 1);
    size_t before = g_live_bytes;
    OT_EXPECT(before > baseline);
    /* Registering and unregistering a runtime vector icon must also route
     * through the device allocator funnel and drain completely on unregister. */
    const optics_ui_icon_cmd ic_cmds[] = {
        {.kind = OPTICS_UI_ICON_CMD_CIRCLE, .params = {12.0f, 12.0f, 8.0f}},
    };
    const optics_ui_icon_run ic_runs[] = {
        {.first_cmd = 0u,
         .count = 1u,
         .color = optics_gfx_color_rgba(255, 255, 255, 255),
         .paint = OPTICS_UI_ICON_PAINT_FILL},
    };
    optics_ui_icon_id ic = optics_ui_icon_register(ui, &(optics_ui_icon_desc){
                                                           .cmds = ic_cmds,
                                                           .count = 1u,
                                                           .runs = ic_runs,
                                                           .run_count = 1u,
                                                       });
    OT_EXPECT(ic != OPTICS_UI_ICON_NONE);
    OT_EXPECT(g_live_bytes > before);

    /* A frame build allocates from the ui funnel. */
    optics_ui_begin(ui, nullptr);
    optics_ui_icon(ui, &(optics_ui_icon_opts){.id = ic, .size = 24.0f});
    optics_ui_end(ui);

    optics_ui_icon_unregister(ui, ic);
    optics_ui_release(ui);
    OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

    OT_EXPECT(optics_gfx_observe_read_counters(d, &query) == OPTICS_GFX_OK);
    OT_EXPECT(context.live == 0);
    OT_EXPECT(g_live_bytes == baseline);
}

static void lane_image_snapshot_oom(optics_gfx_device *d) {
    optics_gfx_image_desc idesc = OPTICS_GFX_IMAGE_DESC_INIT;
    idesc.width = 2;
    idesc.height = 2;
    idesc.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
    optics_gfx_image *image = nullptr;
    OT_EXPECT(optics_gfx_image_create(d, &idesc, &image) == OPTICS_GFX_OK);

    size_t before = g_live_bytes;
    optics_gfx_image *snapshot = nullptr;
    g_fail_at = g_alloc_seq + 1;
    OT_EXPECT(optics_gfx_image_snapshot(image, &snapshot) == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
    OT_EXPECT(snapshot == nullptr);
    g_fail_at = 0;

    /* The failed snapshot must not poison the source image. */
    OT_EXPECT(optics_gfx_image_snapshot(image, &snapshot) == OPTICS_GFX_OK);
    OT_EXPECT(snapshot != nullptr);
    optics_gfx_image_release(snapshot);
    optics_gfx_image_release(image);
    OT_EXPECT(g_live_bytes <= before);
}

static void lane_image_lut_oom(optics_gfx_device *d) {
    uint8_t pdata[8192];
    icc_tag_def defs[8];
    size_t len = icc_build_mft1_constant_white(pdata, &defs[0]);
    uint8_t profile[16384];
    size_t size = icc_build_profile(profile, "mntr", "XYZ ", pdata, len, defs, 1);
    optics_gfx_icc_profile *icc = nullptr;
    OT_EXPECT(optics_gfx_icc_profile_create(profile, size, &icc) == OPTICS_GFX_OK);

    optics_gfx_image_color_space_desc csd = OPTICS_GFX_IMAGE_COLOR_SPACE_DESC_INIT;
    csd.icc = icc;
    uint32_t pixels[4] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
    optics_gfx_image_desc idesc = OPTICS_GFX_IMAGE_DESC_INIT;
    idesc.next = &csd;
    idesc.width = 2;
    idesc.height = 2;
    idesc.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
    idesc.initial_data = pixels;

    /* Warm the one-time construction caches before taking the baseline. The
     * first successful LUT upload allocates a staging buffer that later
     * attempts reuse; without this warm-up the OOM sweep below attributes that
     * one-time cache growth to the lane and reports a phantom leak. */
    optics_gfx_image *warm = nullptr;
    OT_EXPECT(optics_gfx_image_create(d, &idesc, &warm) == OPTICS_GFX_OK);
    if (warm)
        optics_gfx_image_release(warm);
    OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);

    size_t before = g_live_bytes;
    bool published = false;
    /* Fail each successive allocation until the LUT image, binds, and params
     * buffer have all been exercised once. Every failure must unwind cleanly;
     * the eventual success proves the loop reached the whole construction. */
    for (uint64_t offset = 1; offset <= 64 && !published; ++offset) {
        optics_gfx_image *image = nullptr;
        g_fail_at = g_alloc_seq + offset;
        optics_gfx_result r = optics_gfx_image_create(d, &idesc, &image);
        g_fail_at = 0;
        if (r == OPTICS_GFX_OK) {
            OT_EXPECT(image != nullptr);
            published = true;
            optics_gfx_image_release(image);
        } else {
            OT_EXPECT(image == nullptr);
            OT_EXPECT(r == OPTICS_GFX_ERROR_OUT_OF_MEMORY || r == OPTICS_GFX_ERROR_BACKEND_FAILURE);
        }
    }
    OT_EXPECT(published);
    optics_gfx_icc_profile_release(icc);
    OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
    OT_EXPECT(g_live_bytes <= before);
}

static void lane_sampler_buffer_oom(optics_gfx_device *d) {
    size_t before = g_live_bytes;
    bool sampler_ok = false;
    for (uint64_t offset = 1; offset <= 16 && !sampler_ok; ++offset) {
        optics_gfx_sampler *sampler = nullptr;
        g_fail_at = g_alloc_seq + offset;
        optics_gfx_result r = optics_gfx_sampler_create(
            d, &(optics_gfx_sampler_desc)OPTICS_GFX_SAMPLER_DESC_INIT, &sampler);
        g_fail_at = 0;
        if (r == OPTICS_GFX_OK) {
            OT_EXPECT(sampler != nullptr);
            sampler_ok = true;
            optics_gfx_sampler_release(sampler);
        } else {
            OT_EXPECT(sampler == nullptr);
            OT_EXPECT(r == OPTICS_GFX_ERROR_OUT_OF_MEMORY);
        }
    }
    OT_EXPECT(sampler_ok);

    bool buffer_ok = false;
    for (uint64_t offset = 1; offset <= 16 && !buffer_ok; ++offset) {
        optics_gfx_buffer *buffer = nullptr;
        optics_gfx_buffer_desc bd = OPTICS_GFX_BUFFER_DESC_INIT;
        bd.size = 256;
        bd.usage = OPTICS_GFX_BUFFER_USAGE_STORAGE;
        bd.location = OPTICS_GFX_BUFFER_HOST_VISIBLE;
        g_fail_at = g_alloc_seq + offset;
        optics_gfx_result r = optics_gfx_buffer_create(d, &bd, &buffer);
        g_fail_at = 0;
        if (r == OPTICS_GFX_OK) {
            OT_EXPECT(buffer != nullptr);
            buffer_ok = true;
            optics_gfx_buffer_release(buffer);
        } else {
            OT_EXPECT(buffer == nullptr);
            OT_EXPECT(r == OPTICS_GFX_ERROR_OUT_OF_MEMORY || r == OPTICS_GFX_ERROR_BACKEND_FAILURE);
        }
    }
    OT_EXPECT(buffer_ok);
    OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
    OT_EXPECT(g_live_bytes <= before);
}

int main(void) {
    optics_gfx_device_desc desc = OPTICS_GFX_DEVICE_DESC_INIT;
    desc.headless = true;
    optics_gfx_device *invalid = nullptr;
    desc.allocator = (optics_gfx_allocator){.alloc = hostile_alloc};
    OT_REQUIRE(optics_gfx_device_create(&desc, &invalid) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    OT_EXPECT(invalid == nullptr);
    desc.allocator = (optics_gfx_allocator){.free = hostile_free};
    OT_REQUIRE(optics_gfx_device_create(&desc, &invalid) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    OT_EXPECT(invalid == nullptr);

    optics_gfx_device *d = make_hostile_device();
    if (!d) {
        fprintf(stderr, "test_hostile_allocator: no Vulkan device; skipping\n");
        OT_SKIP("no Vulkan device");
    }

    lane_funnel_contract(d);
    lane_funnel_rejects_unattributed(d);
    lane_funnel_oom(d);
    lane_text_fallback(d);
    lane_ui_uses_funnel(d);
    lane_image_snapshot_oom(d);
    lane_image_lut_oom(d);
    lane_sampler_buffer_oom(d);

    optics_gfx_device_release(d);
    OT_EXPECT(optics_gfx_device_wait_idle(nullptr) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);

    /* The whole point: after full teardown nothing this allocator handed out is
     * still live. A library that bypassed the funnel would not show up here —
     * which is why the per-library lanes above assert positive traffic too. */
    if (g_live_bytes != 0 || g_allocs != g_frees) {
        fprintf(stderr,
                "FAIL %s: %zu bytes still live at teardown (peak %zu, "
                "%llu allocs / %llu frees)\n",
                __FILE__, g_live_bytes, g_peak_bytes, (unsigned long long)g_allocs,
                (unsigned long long)g_frees);
        OT_MANUAL_FAIL();
    }
    OT_MANUAL_CHECK();
    OT_EXPECT(g_violations == 0);

    return OT_REPORT();
}
