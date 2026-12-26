/* Win32 presentation worker and DWM synchronisation. */
#include "win32/internal.h"

DWORD WINAPI win32_presenter_thread_main(LPVOID arg) {
    w32_present_context *ctx = (w32_present_context *)arg;
    w32_platform *pl = ctx->pl;

    /* Elevate presentation worker thread priority so display pacing
     * is not starved by background compilation or user-space compute tasks. */
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

    optics_window_present_state present_state = {};

    while (atomic_load_explicit(&pl->presenter_running, memory_order_acquire)) {
        DWORD wait_ms = (pl->refresh_ns > 0) ? (DWORD)((pl->refresh_ns * 15) / 10000000) : 40;
        if (wait_ms < 10)
            wait_ms = 10;
        if (wait_ms > 50)
            wait_ms = 50;

        (void)WaitForSingleObject(pl->present_event, wait_ms);

        if (!atomic_load_explicit(&pl->presenter_running, memory_order_acquire))
            break;

        optics_window_frame_packet *pkt = optics_window_mailbox_claim(&pl->mailbox);
        if (!pkt)
            continue;

        if (pkt->snapshot || pkt->host_list) {
            uint32_t target_w = (uint32_t)ceilf(pkt->width * pkt->scale);
            uint32_t target_h = (uint32_t)ceilf(pkt->height * pkt->scale);
            optics_gfx_surface_info sinfo;
            optics_gfx_surface_get_info(ctx->surface, &sinfo);
            if (target_w > 0 && target_h > 0 &&
                (sinfo.width != target_w || sinfo.height != target_h)) {
                (void)optics_gfx_surface_resize(ctx->surface, target_w, target_h);
                present_state = (optics_window_present_state){};
            }

            /* The packet's damage is recorded in the surface's ledger at begin
             * (ADR-0205). DWM composites from a fresh flip-chain buffer per
             * frame, so the whole buffer must reach the DWM even for a scoped
             * frame; gfx's present-time content copy does exactly that,
             * restricted to the history the acquired image missed. */
            optics_window_frame_damage dmg = optics_window_present_damage(&present_state, pkt);
            optics_gfx_frame *frame = nullptr;
            optics_gfx_result r = optics_window_frame_begin(ctx->surface, &dmg, &frame);
            if (r == OPTICS_GFX_ERROR_SURFACE_LOST && target_w > 0 && target_h > 0) {
                if (optics_gfx_surface_resize(ctx->surface, target_w, target_h) == OPTICS_GFX_OK) {
                    present_state = (optics_window_present_state){};
                    dmg = optics_window_present_damage(&present_state, pkt);
                    r = optics_window_frame_begin(ctx->surface, &dmg, &frame);
                }
            }
            if (r == OPTICS_GFX_OK) {
                optics_gfx_color theme_clear = pkt->clear_color;
                optics_gfx_color *pass_clear = pkt->has_clear ? &theme_clear : nullptr;

                /* The set travels to the pass as a set (ADR-0149). */
                const optics_window_pass_scope scope = optics_window_frame_pass_scope(frame);
                optics_gfx_canvas_pass_desc pass_desc = {
                    .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                    .frame = frame,
                    .clear_color = pass_clear,
                    .damage = {.rects = scope.rects, .count = scope.count},
                    .clear_extent = scope.full,
                };

                bool drew = false;
                if (optics_gfx_canvas_begin(ctx->canvas, &pass_desc) == OPTICS_GFX_OK) {
                    if (pkt->host_list) {
                        (void)optics_gfx_canvas_submit_display_list(
                            ctx->canvas,
                            &(optics_gfx_canvas_submit_display_list_opts){.list = pkt->host_list});
                        drew = true;
                    }
                    if (pkt->snapshot) {
                        drew = (optics_window__ui_snapshot_submit(ctx->cfg->ui, pkt->snapshot,
                                                                  ctx->canvas) == OPTICS_GFX_OK) ||
                               drew;
                    }
                    (void)optics_gfx_canvas_end(ctx->canvas);
                }

                optics_window__capture_job capture_job = {};
                if (drew)
                    optics_window__capture_arm(ctx->surface, frame, &capture_job);
                if (drew && optics_gfx_frame_submit(frame) == OPTICS_GFX_OK) {
                    optics_gfx_result pr = optics_gfx_frame_present(frame);
                    if (pr == OPTICS_GFX_ERROR_SURFACE_LOST && target_w > 0 && target_h > 0) {
                        (void)optics_gfx_surface_resize(ctx->surface, target_w, target_h);
                        present_state = (optics_window_present_state){};
                    } else if (pr == OPTICS_GFX_OK) {
                        optics_window__capture_write(ctx->surface, &capture_job);
                        optics_window_present_record(&present_state, pkt);
                        /* Synchronize with hardware DWM VBlank cycle */
                        (void)DwmFlush();
                    }
                }
            }
        }
    }
    return 0;
}
