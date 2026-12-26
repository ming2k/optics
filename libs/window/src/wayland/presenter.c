/* Wayland frame grants, surface commits and presentation thread. */
#include "wayland/internal.h"

#include "frame/frame_capture.h"

static int64_t wp_thread_cpu_ns(void) {
    struct timespec t = {};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) != 0)
        return -1;
    return (int64_t)t.tv_sec * INT64_C(1000000000) + t.tv_nsec;
}

/* Stage `g` (buffer scale, viewport destination, opaque region) as pending
 * wl_surface state. Caller holds surface_mutex when one exists, and calls this
 * only immediately before the commit of a buffer `g` describes (or to restore
 * the attached buffer's geometry before a buffer-less commit). Re-staging an
 * unchanged geometry sends nothing. */
static void wp_stage_surface_geometry(wp_platform *pl, const optics_window_surface_geometry *g) {
    if (!pl->surface || (pl->has_geometry_pending &&
                         optics_window_surface_geometry_equal(&pl->geometry_pending, g)))
        return;
    wl_surface_set_buffer_scale(pl->surface, g->buffer_scale);
    if (pl->viewport) {
        /* -1, -1 unsets the destination: an integer-scaled buffer maps 1:1. */
        wp_viewport_set_destination(pl->viewport, g->viewport ? g->logical_w : -1,
                                    g->viewport ? g->logical_h : -1);
    }
    if (pl->compositor) {
        struct wl_region *region = wl_compositor_create_region(pl->compositor);
        if (region) {
            wl_region_add(region, 0, 0, g->logical_w, g->logical_h);
            wl_surface_set_opaque_region(pl->surface, region);
            wl_region_destroy(region);
        }
    }
    pl->geometry_pending = *g;
    pl->has_geometry_pending = true;
}

/* Present `frame` so that its buffer, the surface geometry that buffer has,
 * and the damage it wrote reach the compositor in ONE commit (the WSI commits
 * inside optics_gfx_frame_present). The geometry is reconciled against the
 * swapchain extent actually acquired, so a recreation that did not land at the
 * wanted size still commits legal state. Serialised against the other thread
 * through surface_mutex. Called by whichever thread presents.
 *
 * Damage is not sent here. The WSI owns the surface's buffer commits and
 * damages it from the present's `VkPresentRegionsKHR`, which gfx derives from
 * the frame's damage ledger (ADR-0205); without regions it damages the whole
 * buffer. A `wl_surface_damage_buffer` from this side can only add to that,
 * never narrow it. */
optics_gfx_result wp_present_frame(wp_platform *pl, optics_gfx_surface *surface,
                                   optics_gfx_frame *frame, optics_window_surface_geometry want,
                                   optics_window_frame_configure configure,
                                   wp_present_times *times) {
    const int64_t cpu = times ? wp_thread_cpu_ns() : -1;
    optics_gfx_present_trace trace = {.now_ns = optics_window_now_ns};
    optics_gfx_surface_info info = {};
    optics_gfx_surface_get_info(surface, &info);
    const optics_window_surface_geometry g =
        optics_window_surface_geometry_reconcile(want, info.width, info.height);

    if (pl->has_surface_mutex) {
        const int64_t start = times ? optics_window_now_ns() : 0;
        pthread_mutex_lock(&pl->surface_mutex);
        if (times)
            times->surface_lock_ns = optics_window_now_ns() - start;
    }
    wp_stage_surface_geometry(pl, &g);
    wp_ack_frame(pl, configure);
    if (times)
        optics_gfx_frame_set_present_trace(frame, &trace);
    const optics_gfx_result r = optics_gfx_frame_present(frame);
    if (r == OPTICS_GFX_OK) {
        pl->ack_pending_commit = false;
        pl->geometry_committed = g;
        pl->has_geometry_committed = true;
    }
    if (pl->has_surface_mutex)
        pthread_mutex_unlock(&pl->surface_mutex);
    if (times) {
        const int64_t end = wp_thread_cpu_ns();
        times->thread_cpu_ns = cpu >= 0 && end >= cpu ? end - cpu : -1;
        times->queue_lock_ns = trace.queue_lock_ns;
        times->wsi_ns = trace.wsi_ns;
    }
    return r;
}

/* A commit that carries no new buffer (keeping the pacing pulse alive).
 * Caller holds surface_mutex when one exists. Geometry staged for a present
 * that never reached the compositor must not be applied to the buffer that is
 * still attached, so the attached buffer's geometry is restored first. */
void wp_commit_without_buffer(wp_platform *pl) {
    if (pl->has_geometry_pending && pl->has_geometry_committed &&
        !optics_window_surface_geometry_equal(&pl->geometry_pending, &pl->geometry_committed))
        wp_stage_surface_geometry(pl, &pl->geometry_committed);
    wl_surface_commit(pl->surface);
}

/* ------------------------------------------------------------------ */
/*  Display pacing (ADR-0122)                                          */
/* ------------------------------------------------------------------ */

/* wl_surface.frame — the compositor granting us the next frame. This is the
 * clock the whole loop runs on: we do not decide when to draw, the display
 * does. Wayland leaves the callback timestamp's base unspecified. */
static void frame_cb_done(void *data, struct wl_callback *cb, uint32_t time) {
    wp_platform *pl = data;
    if (pl->pace_trace)
        wp_pace_trace_add(pl->pace_trace, (wp_pace_trace_sample){
                                              .event = WP_PACE_TRACE_CALLBACK,
                                              .now_ns = optics_window_now_ns(),
                                              .pulse_token = pl->pulse_token,
                                              .callback_ms = time,
                                          });
    pl->frame_cb_fired = true;
    pl->frame_cb_pending = false;
    pl->frame_cb_deadline_ns = 0;
    pl->frame_cb_time_ns = (int64_t)time * 1000000LL;
    if (pl->frame_cb == cb)
        pl->frame_cb = nullptr;
    wl_callback_destroy(cb);
}
static const struct wl_callback_listener frame_cb_listener = {.done = frame_cb_done};

static void wp_release_feedback(wp_platform *pl, struct wp_presentation_feedback *fb) {
    for (size_t i = 0; i < WP_MAX_PENDING_PRESENTATION_FEEDBACK; ++i) {
        if (pl->pending_feedback[i] == fb) {
            pl->pending_feedback[i] = nullptr;
            break;
        }
    }
    wp_presentation_feedback_destroy(fb);
}

/* The pacer learns the refresh interval from feedback. Diagnostics preserve
 * the raw compositor timestamp and the advertised clock ID. */
static void feedback_presented(void *data, struct wp_presentation_feedback *fb, uint32_t tv_sec_hi,
                               uint32_t tv_sec_lo, uint32_t tv_nsec, uint32_t refresh,
                               uint32_t seq_hi, uint32_t seq_lo, uint32_t flags) {
    wp_platform *pl = data;
    if (pl->pace_trace)
        wp_pace_trace_add(pl->pace_trace,
                          (wp_pace_trace_sample){
                              .event = WP_PACE_TRACE_PRESENTED,
                              .now_ns = optics_window_now_ns(),
                              .presented =
                                  {
                                      .id = wl_proxy_get_id((struct wl_proxy *)fb),
                                      .flags = flags,
                                      .refresh_ns = refresh,
                                      .nanoseconds = tv_nsec,
                                      .seconds = ((uint64_t)tv_sec_hi << 32) | tv_sec_lo,
                                      .sequence = ((uint64_t)seq_hi << 32) | seq_lo,
                                  },
                          });
    if (refresh > 0)
        pl->refresh_ns = (int64_t)refresh;
    wp_release_feedback(pl, fb);
}
static void feedback_discarded(void *data, struct wp_presentation_feedback *fb) {
    wp_platform *pl = data;
    if (pl->pace_trace)
        wp_pace_trace_add(pl->pace_trace, (wp_pace_trace_sample){
                                              .event = WP_PACE_TRACE_DISCARDED,
                                              .now_ns = optics_window_now_ns(),
                                              .feedback_id = wl_proxy_get_id((struct wl_proxy *)fb),
                                          });
    wp_release_feedback(pl, fb);
}
/* sync_output precedes presented/discarded for every feedback object, and the
 * compositor sends it unconditionally — even when the client never bound the
 * matching wl_output. libwayland aborts on the first event whose slot in the
 * listener table is NULL, so this stub is mandatory, not a refinement: without
 * it the client dies on its first presented frame. Which output presented is
 * not needed for pacing; the refresh interval rides on `presented` itself. */
static void feedback_sync_output(void *data, struct wp_presentation_feedback *fb,
                                 struct wl_output *output) {
    (void)data;
    (void)fb;
    (void)output;
}
static const struct wp_presentation_feedback_listener feedback_listener = {
    .sync_output = feedback_sync_output,
    .presented = feedback_presented,
    .discarded = feedback_discarded,
};

/* Subscribe to the next display grant. Must be called before the commit it
 * is meant to pace: the compositor answers a wl_surface.frame request only
 * once the surface has been committed, so a request with no following commit
 * would never fire and the pulse train would stall. */
void wp_request_pulse(wp_platform *pl) {
    if (pl->frame_cb_pending || !pl->surface)
        return;
    struct wl_callback *cb = wl_surface_frame(pl->surface);
    if (!cb)
        return;
    wl_callback_add_listener(cb, &frame_cb_listener, pl);
    pl->frame_cb = cb;
    pl->frame_cb_pending = true;
    pl->frame_cb_deadline_ns =
        optics_window_now_ns() + WP_FRAME_CALLBACK_TIMEOUT_MS * INT64_C(1000000);
    pl->pulse_token++;
    struct wp_presentation_feedback *fb =
        pl->presentation ? wp_presentation_feedback(pl->presentation, pl->surface) : nullptr;
    if (fb) {
        /* Diagnostic feedback may outlive the pulse that requested it. A
         * failed buffer commit can strand it until the window is destroyed. */
        const size_t slot = pl->next_feedback_slot++ % WP_MAX_PENDING_PRESENTATION_FEEDBACK;
        if (pl->pending_feedback[slot])
            wp_presentation_feedback_destroy(pl->pending_feedback[slot]);
        pl->pending_feedback[slot] = fb;
        wp_presentation_feedback_add_listener(fb, &feedback_listener, pl);
    }
    if (pl->pace_trace)
        wp_pace_trace_add(pl->pace_trace,
                          (wp_pace_trace_sample){
                              .event = WP_PACE_TRACE_REQUEST,
                              .now_ns = optics_window_now_ns(),
                              .pulse_token = pl->pulse_token,
                              .feedback_id = fb ? wl_proxy_get_id((struct wl_proxy *)fb) : 0,
                          });
}

/* Drop an outstanding grant (quiescence, teardown). The compositor will simply
 * never answer it; no protocol error. */
void wp_cancel_pulse(wp_platform *pl) {
    if (pl->frame_cb) {
        wl_callback_destroy(pl->frame_cb);
        pl->frame_cb = nullptr;
    }
    pl->frame_cb_pending = false;
    pl->frame_cb_deadline_ns = 0;
}

void wp_arm_paint_pulse(wp_platform *pl, bool *pulse_from_paint) {
    if (pl->frame_cb_pending && !*pulse_from_paint)
        wp_cancel_pulse(pl);
    wp_request_pulse(pl);
    *pulse_from_paint = pl->frame_cb_pending;
}

void wp_trace_present(wp_pace_trace *trace, uint64_t token, int64_t start, int64_t acquired,
                      int64_t recorded, int64_t submitted, optics_gfx_result result,
                      int64_t host_record_ns, wp_present_times times) {
    const int64_t now = optics_window_now_ns();
    wp_pace_trace_add(trace, (wp_pace_trace_sample){
                                 .event = WP_PACE_TRACE_PRESENT,
                                 .now_ns = now,
                                 .pulse_token = token,
                                 .present =
                                     {
                                         .acquire_ns = acquired - start,
                                         .record_ns = recorded - acquired,
                                         .submit_ns = submitted - recorded,
                                         .present_ns = now - submitted,
                                         .times = times,
                                         .result = result,
                                         .host_record_ns = host_record_ns,
                                     },
                             });
}

/* Main-thread handling of a retry signalled by the presenter when a present fails
 * (e.g. SURFACE_LOST) so the wl_surface.frame grant that commit carried is not
 * left stranded. Only that exact grant is dropped, and only if no later packet
 * has committed it meanwhile (optics_window_pulse_abort_applies). */
void wp_presenter_on_present_aborted(wp_platform *pl) {
    pthread_mutex_lock(&pl->surface_mutex);
    const uint64_t aborted = atomic_load_explicit(&pl->pulse_aborted_token, memory_order_acquire);
    const uint64_t committed =
        atomic_load_explicit(&pl->pulse_committed_token, memory_order_acquire);
    if (optics_window_pulse_abort_applies(pl->frame_cb_pending, pl->pulse_token, aborted,
                                          committed))
        wp_cancel_pulse(pl);
    pthread_mutex_unlock(&pl->surface_mutex);
}

static void retry_packet(wp_platform *pl, const optics_window_frame_packet *pkt) {
    if (pkt->pulse_token)
        atomic_store_explicit(&pl->pulse_aborted_token, pkt->pulse_token, memory_order_release);
    atomic_store_explicit(&pl->presenter_retry, true, memory_order_release);
    wp_wakeup_kick(pl);
}

static void *wp_presenter_thread_main(void *arg) {
    wp_present_context *ctx = arg;
    wp_platform *pl = ctx->pl;
    wp_pace_trace *trace = ctx->trace;

#if defined(__linux__)
    /* Linux allows 15 bytes plus the terminator. */
    (void)pthread_setname_np(pthread_self(), "optics-present");
    /* Elevate presentation worker to realtime or high priority so display pacing
     * is not starved by background compilation or user-space compute tasks. */
    struct sched_param sp = {.sched_priority = 10};
    if (pthread_setschedparam(pthread_self(), SCHED_RR, &sp) != 0) {
        (void)setpriority(PRIO_PROCESS, 0, -10);
    }
#endif

    optics_window_present_state present_state = {};

    while (atomic_load_explicit(&pl->presenter_running, memory_order_acquire)) {
        /* Publication and shutdown both post. The presenter never needs to
         * sample the event thread's refresh rate or wake on its own. */
        if (sem_wait(&pl->present_sem) != 0) {
            if (errno == EINTR)
                continue;
            atomic_store_explicit(&pl->presenter_error, OPTICS_GFX_ERROR_BACKEND_FAILURE,
                                  memory_order_release);
            wp_wakeup_kick(pl);
            return nullptr;
        }

        if (!atomic_load_explicit(&pl->presenter_running, memory_order_acquire))
            break;

        optics_window_frame_packet *pkt = optics_window_mailbox_claim(&pl->mailbox);
        if (!pkt)
            continue;

        /* Drop superseded work only before acquiring a swapchain image.
         * Already acquired frames must finish on their original configure. */
        if (wp_frame_obsolete(pl, pkt->configure)) {
            retry_packet(pl, pkt);
            continue;
        }
        if (pkt->snapshot || pkt->host_list) {
            optics_gfx_surface *target_surface = ctx->surface;
            optics_gfx_canvas *target_canvas = ctx->canvas;

            /* The geometry this packet's buffer is rendered at; it is staged
             * only with this buffer's present (wp_present_frame). */
            const optics_window_surface_geometry want = optics_window_surface_geometry_for(
                pkt->width, pkt->height, pkt->scale, pkt->fractional_viewport);
            const uint32_t target_w = want.buffer_w;
            const uint32_t target_h = want.buffer_h;
            optics_gfx_surface_info sinfo;
            optics_gfx_surface_get_info(target_surface, &sinfo);
            optics_gfx_result r = OPTICS_GFX_OK;
            if (target_w > 0 && target_h > 0 &&
                (sinfo.width != target_w || sinfo.height != target_h)) {
                r = optics_gfx_surface_resize(target_surface, target_w, target_h);
                present_state = (optics_window_present_state){};
            }

            const int64_t pt0 = trace ? optics_window_now_ns() : 0;
            if (trace)
                wp_pace_trace_add(trace, (wp_pace_trace_sample){.event = WP_PACE_TRACE_ACQUIRE,
                                                                .now_ns = pt0,
                                                                .pulse_token = pkt->pulse_token});
            /* The packet's damage is recorded in the surface's ledger at begin
             * (ADR-0205); the pass scope and the compositor damage both come
             * back out of it, so neither can disagree with what was drawn. */
            optics_window_frame_damage dmg = optics_window_present_damage(&present_state, pkt);
            optics_gfx_frame *frame = nullptr;
            if (r == OPTICS_GFX_OK)
                r = optics_window_frame_begin(target_surface, &dmg, &frame);
            if (r == OPTICS_GFX_ERROR_SURFACE_LOST && target_w > 0 && target_h > 0) {
                r = optics_gfx_surface_resize(target_surface, target_w, target_h);
                if (r == OPTICS_GFX_OK) {
                    present_state = (optics_window_present_state){};
                    dmg = optics_window_present_damage(&present_state, pkt);
                    r = optics_window_frame_begin(target_surface, &dmg, &frame);
                }
            }
            const int64_t pt_begin = trace ? optics_window_now_ns() : 0;
            if (trace && r != OPTICS_GFX_OK)
                wp_trace_present(trace, pkt->pulse_token, pt0, pt_begin, pt_begin, pt_begin, r,
                                 pkt->host_record_ns, (wp_present_times){});
            if (r == OPTICS_GFX_OK) {
                optics_gfx_color theme_clear = pkt->clear_color;
                optics_gfx_color *pass_clear = pkt->has_clear ? &theme_clear : nullptr;

                /* The set travels to the pass as a set (ADR-0149): the canvas
                 * scissors each rectangle, so a box would repaint every widget
                 * between two distant bands. */
                const optics_window_pass_scope scope = optics_window_frame_pass_scope(frame);
                optics_gfx_canvas_pass_desc pass_desc = {
                    .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                    .frame = frame,
                    .clear_color = pass_clear,
                    .damage = {.rects = scope.rects, .count = scope.count},
                    .clear_extent = scope.full,
                };

                r = optics_gfx_canvas_begin(target_canvas, &pass_desc);
                if (r == OPTICS_GFX_OK) {
                    if (pkt->host_list)
                        r = optics_gfx_canvas_submit_display_list(
                            target_canvas,
                            &(optics_gfx_canvas_submit_display_list_opts){.list = pkt->host_list});
                    if (r == OPTICS_GFX_OK && pkt->snapshot)
                        r = optics_window__ui_snapshot_submit(ctx->cfg->ui, pkt->snapshot,
                                                              target_canvas);
                    const optics_gfx_result end = optics_gfx_canvas_end(target_canvas);
                    if (r == OPTICS_GFX_OK)
                        r = end;
                }
                const int64_t pt_draw = trace ? optics_window_now_ns() : 0;

                optics_window__capture_job capture_job = {};
                if (r == OPTICS_GFX_OK) {
                    optics_window__capture_arm(target_surface, frame, &capture_job);
                    r = optics_gfx_frame_submit(frame);
                }
                if (r == OPTICS_GFX_OK) {
                    const int64_t pt_submit = trace ? optics_window_now_ns() : 0;
                    /* Buffer, its surface geometry, damage and the frame
                     * callback the UI thread armed land in one commit. */
                    wp_present_times times = {};
                    r = wp_present_frame(pl, target_surface, frame, want, pkt->configure,
                                         trace ? &times : nullptr);
                    if (trace)
                        wp_trace_present(trace, pkt->pulse_token, pt0, pt_begin, pt_draw, pt_submit,
                                         r, pkt->host_record_ns, times);
                    if (r == OPTICS_GFX_OK) {
                        optics_window__capture_write(target_surface, &capture_job);
                    } else if (r == OPTICS_GFX_ERROR_SURFACE_LOST && target_w > 0 && target_h > 0) {
                        const optics_gfx_result resized =
                            optics_gfx_surface_resize(target_surface, target_w, target_h);
                        if (resized != OPTICS_GFX_OK)
                            r = resized;
                        present_state = (optics_window_present_state){};
                    }
                }
            }
            if (r == OPTICS_GFX_OK) {
                optics_window_present_record(&present_state, pkt);
                if (pkt->pulse_token)
                    atomic_store_explicit(&pl->pulse_committed_token, pkt->pulse_token,
                                          memory_order_release);
            } else if (r == OPTICS_GFX_ERROR_TIMEOUT || r == OPTICS_GFX_ERROR_SURFACE_LOST) {
                retry_packet(pl, pkt);
            } else {
                atomic_store_explicit(&pl->presenter_error, r, memory_order_release);
                wp_wakeup_kick(pl);
                return nullptr;
            }
        }
    }
    return nullptr;
}

void wp_presenter_start(wp_present_context *ctx) {
    wp_platform *pl = ctx->pl;
    const optics_window_opts *cfg = ctx->cfg;
    /* Decoupled Presentation Engine (ADR-0124): launch the dedicated
     * presentation worker thread for every host that does not need a
     * main-thread prepare pass. Recorded host content travels through the
     * mailbox as an immutable display list. */
    if (!cfg->prepare) {
        optics_window_mailbox_init(&pl->mailbox, cfg->ui);
        if (pthread_mutex_init(&pl->surface_mutex, nullptr) == 0) {
            pl->has_surface_mutex = true;
            atomic_init(&pl->presenter_running, true);
            atomic_init(&pl->presenter_retry, false);
            atomic_init(&pl->presenter_error, OPTICS_GFX_OK);
            atomic_init(&pl->pulse_committed_token, 0);
            atomic_init(&pl->pulse_aborted_token, 0);
            if (sem_init(&pl->present_sem, 0, 0) == 0) {
                if (pthread_create(&pl->present_thread, nullptr, wp_presenter_thread_main, ctx) ==
                    0)
                    pl->has_presenter_thread = true;
                else
                    sem_destroy(&pl->present_sem);
            }
            if (!pl->has_presenter_thread) {
                pthread_mutex_destroy(&pl->surface_mutex);
                pl->has_surface_mutex = false;
                optics_window_mailbox_destroy(&pl->mailbox);
            }
        } else {
            optics_window_mailbox_destroy(&pl->mailbox);
        }
    }
}

bool wp_presenter_stop(wp_platform *pl) {
    bool ok = true;
    /* Finish using the host and wakeup fd before their owners tear down. */
    if (pl->has_presenter_thread) {
        atomic_store_explicit(&pl->presenter_running, false, memory_order_release);
        sem_post(&pl->present_sem);
        pthread_join(pl->present_thread, nullptr);
        if (atomic_load_explicit(&pl->presenter_error, memory_order_acquire) != OPTICS_GFX_OK)
            ok = false;
        sem_destroy(&pl->present_sem);
        optics_window_mailbox_destroy(&pl->mailbox);
        pl->has_presenter_thread = false;
    }
    if (pl->has_surface_mutex) {
        pthread_mutex_destroy(&pl->surface_mutex);
        pl->has_surface_mutex = false;
    }
    return ok;
}
