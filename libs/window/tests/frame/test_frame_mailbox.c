/* test_frame_mailbox.c — lockless triple-buffered snapshot exchange (ADR-0124).
 *
 * Verifies the wait-free atomic handover channel between the UI event thread
 * (Thread 0) and the Compositor presentation thread (Thread 1):
 *   - INV-THREAD-01: Non-blocking UI event loop (acquire/publish never block).
 *   - INV-THREAD-02: Lockless immutable snapshot exchange (atomic pointer exchange).
 *   - Monotonic sequence ordering and superseding under producer burst.
 *   - Multithreaded concurrent producer/consumer stress test.
 */

#include "frame/frame_mailbox.h"
#include "optics_test.h"

#include <pthread.h>
#include <unistd.h>

static void test_init_destroy_clean(void) {
    optics_window_frame_mailbox mb;
    optics_window_mailbox_init(&mb, nullptr);
    OT_EXPECT(optics_window_mailbox_claim(&mb) == nullptr);
    optics_window_mailbox_destroy(&mb);
}

static void test_sequential_handshake(void) {
    optics_window_frame_mailbox mb;
    optics_window_mailbox_init(&mb, nullptr);

    /* UI thread acquires and publishes packet 1 */
    optics_window_frame_packet *p1 = optics_window_mailbox_acquire(&mb);
    OT_EXPECT(p1 != nullptr);
    p1->damage[0] = (optics_gfx_rect){10, 20, 100, 200};
    p1->damage[1] = (optics_gfx_rect){300, 400, 50, 60};
    p1->damage_count = 2;
    p1->scale = 2.0f;
    p1->width = 500;
    p1->height = 500;
    p1->force_paint = true;
    optics_window_mailbox_publish(&mb, p1);

    /* Compositor claims packet 1 */
    optics_window_frame_packet *c1 = optics_window_mailbox_claim(&mb);
    OT_EXPECT(c1 != nullptr);
    OT_EXPECT(c1->sequence == 1);
    OT_EXPECT(c1->scale == 2.0f);
    OT_EXPECT(c1->force_paint == true);
    /* The damage set travels with the snapshot: the presentation thread must
     * never re-query the UI layer. */
    OT_EXPECT(c1->damage_count == 2);
    OT_EXPECT(c1->damage[0].x == 10 && c1->damage[0].y == 20);
    OT_EXPECT(c1->damage[1].x == 300 && c1->damage[1].y == 400);

    /* The damage set survives conversion as a set: two disjoint regions stay two
     * regions, scaled to device pixels and clipped to the surface. This is the
     * property ADR-0143 exists to protect — a collapse here would merge a HUD
     * chip and a dock spring into one near-full-output box. */
    optics_window_frame_damage set = optics_window_frame_packet_damage(c1);
    /* p1->force_paint is set, so this packet asks for everything. */
    OT_EXPECT(set.full);
    OT_EXPECT(set.count == 0);

    /* Without the force flag the two rectangles survive individually. The packet
     * declares 500x500 logical at scale 2, so the device extent is 1000x1000 and
     * both rects fit unclipped. */
    c1->force_paint = false;
    set = optics_window_frame_packet_damage(c1);
    OT_EXPECT(!set.full);
    OT_EXPECT(set.count == 2);
    OT_EXPECT(set.rects[0].x == 20.0f && set.rects[0].y == 40.0f);
    OT_EXPECT(set.rects[0].w == 200.0f && set.rects[0].h == 400.0f);
    OT_EXPECT(set.rects[1].x == 600.0f && set.rects[1].y == 800.0f);
    OT_EXPECT(set.rects[1].w == 100.0f && set.rects[1].h == 120.0f);
    /* The union of the two would be (20,40)-(700,920); the set is strictly
     * smaller than its own bounding box, which is the whole point. */
    OT_EXPECT(set.rects[0].x + set.rects[0].w < set.rects[1].x);

    /* A single damage rect covering the entire surface promotes to `full` so
     * the canvas pass can use its whole-extent clear path. */
    c1->damage[0] = (optics_gfx_rect){0, 0, 500, 500};
    c1->damage_count = 1;
    set = optics_window_frame_packet_damage(c1);
    OT_EXPECT(set.full);
    OT_EXPECT(set.count == 0);

    /* No damage means "paint everything", never "nothing changed". */
    c1->damage_count = 0;
    set = optics_window_frame_packet_damage(c1);
    OT_EXPECT(set.full);
    OT_EXPECT(set.count == 0);

    /* Second claim before next publish must return NULL */
    OT_EXPECT(optics_window_mailbox_claim(&mb) == nullptr);

    /* UI thread acquires again: should get a valid packet */
    optics_window_frame_packet *p2 = optics_window_mailbox_acquire(&mb);
    OT_EXPECT(p2 != nullptr);
    p2->scale = 1.0f;
    optics_window_mailbox_publish(&mb, p2);

    optics_window_frame_packet *c2 = optics_window_mailbox_claim(&mb);
    OT_EXPECT(c2 != nullptr);
    OT_EXPECT(c2->sequence == 2);

    optics_window_mailbox_destroy(&mb);
}

static void test_fast_producer_supersede(void) {
    optics_window_frame_mailbox mb;
    optics_window_mailbox_init(&mb, nullptr);

    /* UI thread publishes three frames in a burst before compositor wakes */
    optics_window_frame_packet *p1 = optics_window_mailbox_acquire(&mb);
    OT_EXPECT(p1 != nullptr);
    p1->damage[0] = (optics_gfx_rect){1, 2, 3, 4};
    p1->damage_count = 1;
    p1->force_paint = true;
    p1->has_clear = true;
    p1->scale = 1.0f;
    p1->width = 640;
    p1->height = 480;
    p1->fractional_viewport = true;
    p1->pulse_token = 42;
    p1->host_record_ns = 3000;
    optics_window_mailbox_publish(&mb, p1);

    optics_window_frame_packet *p2 = optics_window_mailbox_acquire(&mb);
    OT_EXPECT(p2 != nullptr);
    p2->scale = 2.0f;
    p2->host_record_ns = 2000;
    optics_window_mailbox_publish(&mb, p2);

    optics_window_frame_packet *p3 = optics_window_mailbox_acquire(&mb);
    OT_EXPECT(p3 != nullptr);
    /* Recycled packet slots must be completely clean — no stale fields from
     * superseded frames (p1 returned to back when p2 superseded it). */
    OT_EXPECT(p3->snapshot == nullptr);
    OT_EXPECT(p3->host_list == nullptr);
    OT_EXPECT(p3->sequence == 0);
    OT_EXPECT(p3->damage_count == 0);
    OT_EXPECT(!p3->force_paint);
    OT_EXPECT(!p3->has_clear);
    OT_EXPECT(p3->scale == 0.0f);
    OT_EXPECT(p3->width == 0 && p3->height == 0);
    OT_EXPECT(!p3->fractional_viewport);
    OT_EXPECT(p3->pulse_token == 0);
    OT_EXPECT(p3->host_record_ns == 0);
    p3->scale = 3.0f;
    p3->host_record_ns = 1000;
    optics_window_mailbox_publish(&mb, p3);

    /* Compositor claims: must get the newest frame (p3) */
    optics_window_frame_packet *claimed = optics_window_mailbox_claim(&mb);
    OT_EXPECT(claimed != nullptr);
    OT_EXPECT(claimed->sequence == 3);
    OT_EXPECT(claimed->scale == 3.0f);
    OT_EXPECT(claimed->host_record_ns == 1000);
    optics_window_mailbox_destroy(&mb);
}

typedef struct stress_context {
    optics_window_frame_mailbox mb;
    _Atomic(bool) done;
    _Atomic(uint64_t) total_published;
    _Atomic(uint64_t) total_claimed;
} stress_context;

static void *stress_producer_thread(void *arg) {
    stress_context *ctx = arg;
    for (uint64_t i = 0; i < 5000; i++) {
        optics_window_frame_packet *p = optics_window_mailbox_acquire(&ctx->mb);
        p->scale = (float)(i + 1);
        p->damage[0] = (optics_gfx_rect){0, 0, (float)(i % 100), (float)(i % 100)};
        p->damage_count = 1;
        optics_window_mailbox_publish(&ctx->mb, p);
        atomic_fetch_add_explicit(&ctx->total_published, 1, memory_order_relaxed);
        if ((i % 64) == 0)
            usleep(10);
    }
    atomic_store_explicit(&ctx->done, true, memory_order_release);
    return nullptr;
}

static void *stress_consumer_thread(void *arg) {
    stress_context *ctx = arg;
    uint64_t last_seq = 0;
    while (!atomic_load_explicit(&ctx->done, memory_order_acquire) ||
           optics_window_mailbox_pending(&ctx->mb)) {
        optics_window_frame_packet *p = optics_window_mailbox_claim(&ctx->mb);
        if (p) {
            /* Monotonic sequence ordering verification */
            OT_EXPECT(p->sequence > last_seq);
            last_seq = p->sequence;
            atomic_fetch_add_explicit(&ctx->total_claimed, 1, memory_order_relaxed);
        } else {
            usleep(20);
        }
    }
    return nullptr;
}

static void test_multithreaded_stress(void) {
    stress_context ctx;
    optics_window_mailbox_init(&ctx.mb, nullptr);
    atomic_init(&ctx.done, false);
    atomic_init(&ctx.total_published, 0);
    atomic_init(&ctx.total_claimed, 0);

    pthread_t prod, cons;
    OT_EXPECT(pthread_create(&prod, nullptr, stress_producer_thread, &ctx) == 0);
    OT_EXPECT(pthread_create(&cons, nullptr, stress_consumer_thread, &ctx) == 0);

    pthread_join(prod, nullptr);
    pthread_join(cons, nullptr);

    OT_EXPECT(atomic_load(&ctx.total_published) == 5000);
    OT_EXPECT(atomic_load(&ctx.total_claimed) > 0);

    optics_window_mailbox_destroy(&ctx.mb);
}

/* A stand-in UI layer: one refcounted snapshot type and nothing else. The
 * mailbox must retain and release packet snapshots through the host table —
 * it has no other way to know what a snapshot is. */
struct optics_window_ui_snapshot {
    int refs;
};

static optics_window_ui_snapshot *fake_retain(optics_window_ui_snapshot *s) {
    s->refs++;
    return s;
}
static void fake_release(optics_window_ui_snapshot *s) {
    s->refs--;
}

static void test_snapshot_handoff_lifecycle(void) {
    const optics_window_ui_host host = {.snapshot_retain = fake_retain,
                                        .snapshot_release = fake_release};
    optics_window_frame_mailbox mb;
    optics_window_mailbox_init(&mb, &host);

    optics_window_ui_snapshot snap = {.refs = 1}; /* the UI thread's creation reference */

    optics_gfx_encoder *enc = nullptr;
    optics_gfx_display_list *host_list = nullptr;
    OT_EXPECT(optics_gfx_encoder_create(&(optics_gfx_encoder_desc){}, &enc) == OPTICS_GFX_OK);
    optics_gfx_encoder_save(enc);
    optics_gfx_encoder_clip_rect(enc, (optics_gfx_rect){0, 0, 400, 240});
    optics_gfx_encoder_restore(enc);
    OT_EXPECT(optics_gfx_encoder_finish(enc, &host_list) == OPTICS_GFX_OK);
    OT_EXPECT(host_list != nullptr);
    optics_gfx_encoder_destroy(enc);

    optics_window_frame_packet *pkt = optics_window_mailbox_acquire(&mb);
    OT_EXPECT(pkt != nullptr);
    pkt->snapshot = &snap;
    pkt->host_list = host_list;
    pkt->clear_color = optics_gfx_color_rgba(20, 30, 40, 255);
    pkt->has_clear = true;
    pkt->scale = 1.5f;
    pkt->damage[0] = (optics_gfx_rect){0, 0, 100, 50};
    pkt->damage_count = 1;
    optics_window_mailbox_publish(&mb, pkt);
    /* Publishing takes the mailbox's own reference. */
    OT_EXPECT(snap.refs == 2);

    /* UI thread drops its creation handles; the packet keeps both alive. */
    fake_release(&snap);
    optics_gfx_display_list_release(host_list);
    OT_EXPECT(snap.refs == 1);

    /* Presenter thread claims published frame packet */
    optics_window_frame_packet *claimed = optics_window_mailbox_claim(&mb);
    OT_EXPECT(claimed != nullptr);
    OT_EXPECT(claimed->snapshot == &snap);
    OT_EXPECT(claimed->host_list != nullptr);
    OT_EXPECT(claimed->has_clear == true);
    OT_EXPECT(claimed->scale == 1.5f);
    OT_EXPECT(claimed->clear_color == optics_gfx_color_rgba(20, 30, 40, 255));

    /* The presented packet keeps its references until it travels back to the
     * UI thread: two publishes later it is the UI's back buffer again, and
     * acquire releases what it held — on the UI thread, exactly once. */
    optics_window_frame_packet *next_pkt = nullptr;
    for (int i = 0; i < 2; i++) {
        next_pkt = optics_window_mailbox_acquire(&mb);
        OT_EXPECT(next_pkt != nullptr);
        optics_window_mailbox_publish(&mb, next_pkt);
        OT_EXPECT(optics_window_mailbox_claim(&mb) == next_pkt);
    }
    OT_EXPECT(snap.refs == 1);
    next_pkt = optics_window_mailbox_acquire(&mb);
    OT_EXPECT(next_pkt != nullptr);
    OT_EXPECT(next_pkt->snapshot == nullptr);
    OT_EXPECT(next_pkt->host_list == nullptr);
    OT_EXPECT(snap.refs == 0);

    /* A snapshot still parked in the mailbox at destroy is released too. */
    optics_window_ui_snapshot parked = {.refs = 1};
    next_pkt->snapshot = &parked;
    optics_window_mailbox_publish(&mb, next_pkt);
    fake_release(&parked);
    OT_EXPECT(parked.refs == 1);
    optics_window_mailbox_destroy(&mb);
    OT_EXPECT(parked.refs == 0);
}

/* Regression: the previous design had a fourth "recycle" slot, and returning a
 * packet while that slot was occupied dropped a packet from circulation — the
 * buffer degraded to two packets and the UI thread could spin waiting for one.
 * A triple buffer has no such state: after any interleaving the three packets
 * are still three distinct packets, one per role. */
static void test_no_packet_is_ever_lost(void) {
    optics_window_frame_mailbox mb;
    optics_window_mailbox_init(&mb, nullptr);
    uint32_t state = 12345u;
    for (int step = 0; step < 100000; step++) {
        state = state * 1664525u + 1013904223u;
        if ((state >> 16) & 1) {
            optics_window_frame_packet *p = optics_window_mailbox_acquire(&mb);
            OT_REQUIRE(p != nullptr);
            optics_window_mailbox_publish(&mb, p);
        } else {
            (void)optics_window_mailbox_claim(&mb);
        }
        const uint32_t mid = atomic_load(&mb.middle) & 0x3u;
        OT_REQUIRE(mb.back < 3 && mb.front < 3 && mid < 3);
        OT_REQUIRE(mb.back != mb.front && mb.back != mid && mb.front != mid);
    }
    optics_window_mailbox_destroy(&mb);
}

static uint32_t report_damage(void *user, optics_gfx_rect *rects, uint32_t capacity) {
    uint32_t *queries = user;
    ++*queries;
    OT_EXPECT(capacity == OPTICS_WINDOW_DAMAGE_RECTS_CAPACITY);
    rects[0] = (optics_gfx_rect){1, 2, 3, 4};
    return 1;
}

static uint32_t report_incomplete_damage(void *user, optics_gfx_rect *rects, uint32_t capacity) {
    (void)user;
    for (uint32_t i = 0; i < capacity; ++i)
        rects[i] = (optics_gfx_rect){1, 1, 1, 1};
    return capacity + 1;
}

static void test_incomplete_damage_repaints_everything(void) {
    const optics_window_ui_host ui = {.damage_rects = report_incomplete_damage};
    OT_EXPECT(optics_window_frame_ui_damage(&ui, 1.0f, 100, 50, false).full);
    optics_window_frame_mailbox mb;
    optics_window_mailbox_init(&mb, &ui);
    const optics_window_frame_packet *pkt = optics_window_mailbox_prepare(
        &mb, &(optics_window_frame_packet_desc){.width = 100, .height = 50, .scale = 1.0f});
    OT_REQUIRE(pkt != nullptr);
    OT_EXPECT(optics_window_frame_packet_damage(pkt).full);
    optics_window_mailbox_destroy(&mb);
}

static void test_prepare_packet(void) {
    uint32_t queries = 0;
    const optics_window_ui_host ui = {.user = &queries, .damage_rects = report_damage};
    optics_window_frame_mailbox mb;
    optics_window_mailbox_init(&mb, &ui);
    optics_window_frame_packet_desc desc = {
        .width = 100,
        .height = 50,
        .scale = 1.5f,
        .has_clear = true,
        .clear_color = optics_gfx_color_rgba(1, 2, 3, 255),
    };
    optics_window_frame_packet *pkt = optics_window_mailbox_prepare(&mb, &desc);
    OT_REQUIRE(pkt != nullptr);
    OT_EXPECT(pkt->width == 100 && pkt->height == 50 && pkt->scale == 1.5f);
    OT_EXPECT(pkt->has_clear && pkt->clear_color == desc.clear_color);
    OT_EXPECT(!pkt->force_paint && pkt->damage_count == 1 && pkt->damage[0].x == 1);
    OT_EXPECT(queries == 1);
    OT_EXPECT(optics_window_frame_ui_damage(&ui, 1.5f, 150, 75, true).full);
    OT_EXPECT(queries == 1);

    /* A host that recorded nothing this time can still erase prior pixels. */
    desc.has_host_content = true;
    pkt = optics_window_mailbox_prepare(&mb, &desc);
    OT_REQUIRE(pkt != nullptr);
    OT_EXPECT(pkt->force_paint && pkt->damage_count == 0 && queries == 1);
    desc.has_host_content = false;
    desc.surface_forced = true;
    pkt = optics_window_mailbox_prepare(&mb, &desc);
    OT_REQUIRE(pkt != nullptr);
    OT_EXPECT(pkt->force_paint && pkt->damage_count == 0 && queries == 1);
    optics_window_mailbox_destroy(&mb);
}

/* Regression: a frame packet carrying an opaque host display list must NEVER
 * be scissored to ui's localized damage rects (e.g. a status-bar word count
 * update clipping out the host's custom editor canvas). */
static void test_host_list_forces_full_damage(void) {
    optics_window_frame_mailbox mb;
    optics_window_mailbox_init(&mb, nullptr);

    optics_gfx_encoder *enc = nullptr;
    optics_gfx_display_list *host_list = nullptr;
    OT_REQUIRE(optics_gfx_encoder_create(&(optics_gfx_encoder_desc){}, &enc) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_encoder_finish(enc, &host_list) == OPTICS_GFX_OK);
    optics_gfx_encoder_destroy(enc);

    optics_window_frame_packet *pkt = optics_window_mailbox_acquire(&mb);
    OT_REQUIRE(pkt != nullptr);
    pkt->host_list = host_list;
    pkt->force_paint = false;
    pkt->damage[0] = (optics_gfx_rect){0, 690, 1080, 30}; /* tiny status bar */
    pkt->damage_count = 1;
    pkt->scale = 1.0f;
    pkt->width = 1080;
    pkt->height = 720;
    optics_window_mailbox_publish(&mb, pkt);
    optics_gfx_display_list_release(host_list);

    optics_window_frame_packet *claimed = optics_window_mailbox_claim(&mb);
    OT_REQUIRE(claimed != nullptr);
    optics_window_frame_damage dmg = optics_window_frame_packet_damage(claimed);
    OT_EXPECT(dmg.full);
    OT_EXPECT(dmg.count == 0);

    optics_window_mailbox_destroy(&mb);
}

/* ADR-0178: a failed present cancels only the display grant it stranded. */
static void test_pulse_abort_targets_only_the_stranded_grant(void) {
    /* Packet carrying grant 3 failed; the loop still waits on 3; nothing newer
     * committed it → cancel, or the loop waits for a pulse that never comes. */
    OT_EXPECT(optics_window_pulse_abort_applies(true, 3, 3, 2));
    /* A later packet carrying the same grant already committed it: the grant is
     * live at the compositor, cancelling would stall the cadence. */
    OT_EXPECT(!optics_window_pulse_abort_applies(true, 3, 3, 3));
    /* The loop has already moved on to a newer grant. */
    OT_EXPECT(!optics_window_pulse_abort_applies(true, 4, 3, 2));
    /* Nothing pending (fired or cancelled since). */
    OT_EXPECT(!optics_window_pulse_abort_applies(false, 3, 3, 2));
    /* A packet that carried no grant never cancels anything. */
    OT_EXPECT(!optics_window_pulse_abort_applies(true, 3, 0, 0));
}

/* Presenter-side continuity: a superseded packet (sequence gap) or a clear
 * colour flip must upgrade regional damage to a full-extent pass. */
static void test_present_continuity_guards_supersede_and_clear_flip(void) {
    optics_window_present_state st = {};
    const optics_gfx_color dark = optics_gfx_color_rgba(14, 14, 17, 255);
    const optics_gfx_color light = optics_gfx_color_rgba(250, 250, 251, 255);

    optics_window_frame_packet p1 = {.sequence = 1, .has_clear = true, .clear_color = dark};
    OT_EXPECT(optics_window_present_needs_full(&st, &p1)); /* first frame */
    optics_window_present_record(&st, &p1);

    /* Consecutive frame with the same clear colour stays localized. */
    optics_window_frame_packet p2 = {.sequence = 2, .has_clear = true, .clear_color = dark};
    OT_EXPECT(!optics_window_present_needs_full(&st, &p2));
    optics_window_present_record(&st, &p2);

    /* Clear colour flips on a consecutive frame → must clear full extent. */
    optics_window_frame_packet p3 = {.sequence = 3, .has_clear = true, .clear_color = light};
    OT_EXPECT(optics_window_present_needs_full(&st, &p3));
    optics_window_present_record(&st, &p3);

    /* Packet 4 was superseded in the mailbox (or failed to present); packet 5
     * arrives with only the delta from 4→5 → must clear full extent. */
    optics_window_frame_packet p5 = {.sequence = 5, .has_clear = true, .clear_color = light};
    OT_EXPECT(optics_window_present_needs_full(&st, &p5));
    optics_window_present_record(&st, &p5);

    /* Next consecutive frame resumes localized updates. */
    optics_window_frame_packet p6 = {.sequence = 6, .has_clear = true, .clear_color = light};
    OT_EXPECT(!optics_window_present_needs_full(&st, &p6));
}

/* ADR-0205: the presenter's damage is what the surface's ledger records. The
 * descriptor carries the set, never a box and never "nothing"; a superseded
 * baseline records the full extent. */
static void test_present_damage_reaches_the_ledger_descriptor(void) {
    optics_window_frame_packet pkt = {
        .sequence = 2,
        .scale = 2.0f,
        .width = 500,
        .height = 500,
        .damage = {{10, 20, 100, 200}, {300, 400, 50, 60}},
        .damage_count = 2,
    };
    optics_window_present_state state = {.last_sequence = 1, .has_presented = true};

    optics_window_frame_damage dmg = optics_window_present_damage(&state, &pkt);
    OT_EXPECT(!dmg.full);
    OT_EXPECT(dmg.count == 2);
    optics_gfx_frame_begin_desc desc = optics_window_frame_begin_desc(&dmg);
    OT_EXPECT(desc.type == OPTICS_GFX_TYPE_FRAME_BEGIN_DESC);
    OT_EXPECT(!desc.damage_full);
    OT_EXPECT(desc.damage.count == 2);
    OT_EXPECT(desc.damage.rects == dmg.rects);
    OT_EXPECT(desc.damage.rects[0].x == 20.0f && desc.damage.rects[0].w == 200.0f);
    OT_EXPECT(desc.damage.rects[1].x == 600.0f && desc.damage.rects[1].h == 120.0f);

    /* A skipped packet breaks the baseline: the whole extent is recorded. */
    pkt.sequence = 3;
    dmg = optics_window_present_damage(&state, &pkt);
    OT_EXPECT(dmg.full);
    desc = optics_window_frame_begin_desc(&dmg);
    OT_EXPECT(desc.damage_full);
    OT_EXPECT(desc.damage.count == 0);

    /* Never-presented surface: full. */
    pkt.sequence = 2;
    state = (optics_window_present_state){};
    OT_EXPECT(optics_window_present_damage(&state, &pkt).full);

    /* A set naming no rectangle is recorded as full, never as "no change". */
    const optics_window_frame_damage empty = {};
    desc = optics_window_frame_begin_desc(&empty);
    OT_EXPECT(desc.damage_full);
    OT_EXPECT(desc.damage.count == 0);
    desc = optics_window_frame_begin_desc(nullptr);
    OT_EXPECT(desc.damage_full);
}

static void test_prerotated_buffer_damage(void) {
    /* 403x213 upright pixels. The final logical pixel is fractional at
     * scale 2.5. Both disjoint rectangles must land exactly on the buffer. */
    optics_window_present_state state = {.last_sequence = 1, .has_presented = true};
    optics_window_frame_packet packet = {
        .sequence = 2,
        .scale = 2.5f,
        .width = 162,
        .height = 86,
        .damage = {{4, 2, 10, 4}, {160, 84, 2, 2}},
        .damage_count = 2,
    };
    const optics_gfx_rect expected[][2] = {
        {{10, 5, 25, 10}, {400, 210, 3, 3}},
        {{198, 10, 10, 25}, {0, 400, 3, 3}},
        {{368, 198, 25, 10}, {0, 0, 3, 3}},
        {{5, 368, 10, 25}, {210, 0, 3, 3}},
    };
    for (int i = 0; i < 4; ++i) {
        const optics_gfx_surface_info info = {
            .width = i % 2 ? 213 : 403,
            .height = i % 2 ? 403 : 213,
            .rotation = (optics_gfx_surface_rotation)i,
        };
        const optics_window_frame_damage d =
            optics_window_present_buffer_damage(&state, &packet, &info);
        OT_EXPECT(!d.full && d.count == 2);
        for (size_t j = 0; j < 2; ++j) {
            OT_EXPECT(d.rects[j].x == expected[i][j].x && d.rects[j].y == expected[i][j].y);
            OT_EXPECT(d.rects[j].w == expected[i][j].w && d.rects[j].h == expected[i][j].h);
        }
        packet.sequence = 3;
        OT_EXPECT(optics_window_present_buffer_damage(&state, &packet, &info).full);
        packet.sequence = 2;
        packet.force_paint = true;
        OT_EXPECT(optics_window_present_buffer_damage(&state, &packet, &info).full);
        packet.force_paint = false;
    }
}

int main(void) {
    test_prerotated_buffer_damage();
    test_pulse_abort_targets_only_the_stranded_grant();
    test_present_continuity_guards_supersede_and_clear_flip();
    test_init_destroy_clean();
    test_sequential_handshake();
    test_fast_producer_supersede();
    test_snapshot_handoff_lifecycle();
    test_host_list_forces_full_damage();
    test_prepare_packet();
    test_incomplete_damage_repaints_everything();
    test_present_damage_reaches_the_ledger_descriptor();
    test_no_packet_is_ever_lost();
    test_multithreaded_stress();
    return OT_REPORT();
}
