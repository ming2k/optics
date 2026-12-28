#include "android/presenter.h"
#include "ui_host.h"

#include <android/log.h>
#include <errno.h>

static optics_gfx_result present(android_presenter *p, const optics_window_frame_packet *pkt) {
    optics_gfx_frame *frame = nullptr;
    const optics_window_frame_damage damage =
        optics_window_present_buffer_damage(&p->state, pkt, &p->info);
    /* NativeActivity cannot acknowledge window destruction until this
     * worker exits. Bound each fence/acquire wait even on a sleeping display. */
    constexpr uint64_t acquire_timeout_ns = 32000000;
    optics_gfx_result r =
        optics_window_frame_acquire(p->surface, &damage, acquire_timeout_ns, &frame);
    if (r != OPTICS_GFX_OK)
        return r;
    if (p->opts->prepare)
        p->opts->prepare(frame, p->canvas, p->device, pkt->scale, p->opts->user);

    const optics_window_pass_scope scope = optics_window_frame_pass_scope(frame);
    const optics_gfx_canvas_pass_desc pass = {
        .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
        .frame = frame,
        .clear_color = pkt->has_clear ? &pkt->clear_color : nullptr,
        .damage = scope.full ? (optics_gfx_damage){}
                             : (optics_gfx_damage){.rects = scope.rects, .count = scope.count},
    };
    r = optics_gfx_canvas_begin(p->canvas, &pass);
    if (r == OPTICS_GFX_OK) {
        if (pkt->host_list)
            r = optics_gfx_canvas_submit_display_list(
                p->canvas, &(optics_gfx_canvas_submit_display_list_opts){.list = pkt->host_list});
        if (r == OPTICS_GFX_OK && pkt->snapshot)
            r = optics_window__ui_snapshot_submit(p->opts->ui, pkt->snapshot, p->canvas);
        const optics_gfx_result end = optics_gfx_canvas_end(p->canvas);
        if (r == OPTICS_GFX_OK)
            r = end;
    }
    const optics_gfx_result submitted = optics_gfx_frame_submit(frame);
    if (submitted != OPTICS_GFX_OK)
        return submitted;
    if (r != OPTICS_GFX_OK) {
        optics_gfx_frame_abandon(frame);
        return r;
    }
    r = optics_gfx_frame_present(frame);
    if (r == OPTICS_GFX_OK && !p->state.has_presented) {
        atomic_store(&p->presented, true);
        __android_log_print(ANDROID_LOG_INFO, "Optics", "first present generation=%u",
                            p->generation);
    }
    if (r == OPTICS_GFX_OK)
        optics_window_present_record(&p->state, pkt);
    return r;
}

static void *present_loop(void *arg) {
    android_presenter *p = arg;
    while (!atomic_load(&p->stopping)) {
        optics_gfx_result r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
        if (sem_wait(&p->ready) == 0) {
            if (atomic_load(&p->stopping))
                break;
            /* A publish after this point must post again, even when it
             * races the claim. Older superseded packets need no wakeups. */
            atomic_store(&p->notified, false);
            const optics_window_frame_packet *pkt = optics_window_mailbox_claim(&p->mailbox);
            if (!pkt)
                continue;
            r = present(p, pkt);
            if (r == OPTICS_GFX_ERROR_TIMEOUT) {
                /* No image was acquired. Ask for a fresh packet without
                 * throwing away the current swapchain or polling the GPU. */
                atomic_store(&p->retry, true);
                ALooper_wake(p->looper);
                continue;
            }
        } else if (errno == EINTR) {
            continue;
        }
        if (r != OPTICS_GFX_OK) {
            android_log_failure("present", r);
            atomic_store(&p->error, r);
            ALooper_wake(p->looper);
            break;
        }
    }
    return nullptr;
}

void android_presenter_start(android_presenter *p) {
    atomic_store(&p->error, OPTICS_GFX_OK);
    atomic_store(&p->retry, false);
    p->state = (optics_window_present_state){};
    atomic_store(&p->stopping, false);
    atomic_store(&p->notified, false);
    optics_window_mailbox_init(&p->mailbox, p->opts->ui);
    /* A prepare callback must run on the event thread. Also keep custom
     * hosts without snapshot retention on the synchronous path. */
    const optics_window_ui_host *ui = p->opts->ui;
    if (p->opts->prepare || (ui && !ui->snapshot_retain))
        return;
    if (sem_init(&p->ready, 0, 0) != 0)
        return;
    p->threaded = pthread_create(&p->thread, nullptr, present_loop, p) == 0;
    if (!p->threaded)
        sem_destroy(&p->ready);
}

void android_presenter_stop(android_presenter *p) {
    if (p->threaded) {
        atomic_store(&p->stopping, true);
        sem_post(&p->ready);
        pthread_join(p->thread, nullptr);
        sem_destroy(&p->ready);
        p->threaded = false;
    }
    optics_window_mailbox_destroy(&p->mailbox);
}

optics_gfx_result android_presenter_publish(android_presenter *p,
                                            const optics_window_frame_packet_desc *desc) {
    if (!p->threaded) {
        const optics_window_frame_packet pkt = {
            .snapshot = desc->snapshot,
            .host_list = desc->host_list,
            .force_paint = true,
            .scale = desc->scale,
            .clear_color = desc->clear_color,
            .has_clear = desc->has_clear,
        };
        return present(p, &pkt);
    }
    optics_window_frame_packet *pkt = optics_window_mailbox_prepare(&p->mailbox, desc);
    optics_window_mailbox_publish(&p->mailbox, pkt);
    if (!atomic_exchange(&p->notified, true))
        sem_post(&p->ready);
    return OPTICS_GFX_OK;
}
