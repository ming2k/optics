/* frame_mailbox.c — wait-free triple-buffered snapshot exchange (ADR-0124).
 *
 * Implements the wait-free atomic handoff channel between UI thread and
 * Compositor thread. See frame_mailbox.h for interface contracts. */

#include "frame/frame_mailbox.h"
#include "ui_host.h"
#include <math.h>
#include <optics/gfx/profile.h>
#include <string.h>

/* Convert a UI-logical damage set into device pixels, clipped to the surface.
 *
 * Every rectangle survives: this is the boundary where units change, not where
 * a set becomes a box. A rectangle that scales to nothing, or that lies entirely
 * outside the surface, is dropped — an out-of-bounds area makes a backend reject
 * the whole pass, which loses the frame's content rather than just its scissor.
 *
 * An incomplete, empty or fully clipped list requires a full repaint. */
static optics_window_frame_damage optics_window_damage_from(const optics_gfx_rect *rects,
                                                            uint32_t count, float scale,
                                                            int32_t width, int32_t height) {
    optics_window_frame_damage out = {};
    /* A host may report the size it needed instead of the number written.
     * The available prefix alone cannot describe the entire repaint. */
    if (!rects || count == 0 || count > OPTICS_WINDOW_DAMAGE_RECTS_CAPACITY || width <= 0 ||
        height <= 0) {
        out.full = true;
        return out;
    }
    const float s = scale > 0.0f ? scale : 1.0f;
    uint32_t kept = 0;
    for (uint32_t i = 0; i < count; i++) {
        const optics_gfx_rect d = rects[i];
        if (!(d.w > 0.0f) || !(d.h > 0.0f))
            continue;
        float x0 = floorf(d.x * s);
        float y0 = floorf(d.y * s);
        float x1 = ceilf((d.x + d.w) * s);
        float y1 = ceilf((d.y + d.h) * s);
        if (x0 < 0.0f)
            x0 = 0.0f;
        if (y0 < 0.0f)
            y0 = 0.0f;
        if (x1 > (float)width)
            x1 = (float)width;
        if (y1 > (float)height)
            y1 = (float)height;
        if (x1 <= x0 || y1 <= y0)
            continue;
        out.rects[kept++] = (optics_gfx_rect){x0, y0, x1 - x0, y1 - y0};
    }
    if (kept == 0) {
        /* Every named region fell outside the surface. The frame still needs to
         * paint — a caller that passes a set covering nothing observable is
         * asking for a repaint, not for a no-op. */
        out.full = true;
        return out;
    }
    if (kept == 1 && out.rects[0].x <= 0.0f && out.rects[0].y <= 0.0f &&
        out.rects[0].w >= (float)width && out.rects[0].h >= (float)height) {
        /* A single region that already covers the whole surface is equivalent
         * to `full`, letting the canvas pass use its whole-extent clear path. */
        out.full = true;
        return out;
    }
    out.count = kept;
    return out;
}

optics_window_frame_damage
optics_window_frame_packet_damage(const optics_window_frame_packet *pkt) {
    /* The UI cannot localise a host display list's drawing. */
    if (!pkt || pkt->force_paint || pkt->host_list)
        return (optics_window_frame_damage){.full = true};
    /* The packet carries logical extents plus the scale; the rects are logical
     * too. Deriving the device extent here (rather than trusting a caller to
     * pass one convention) is what stops the clip from being applied in the
     * wrong units — the two callers previously disagreed about it. */
    const float s = pkt->scale > 0.0f ? pkt->scale : 1.0f;
    const int32_t dev_w = (int32_t)ceilf((float)pkt->width * s);
    const int32_t dev_h = (int32_t)ceilf((float)pkt->height * s);
    return optics_window_damage_from(pkt->damage, pkt->damage_count, s, dev_w, dev_h);
}

optics_window_frame_damage optics_window_frame_ui_damage(const optics_window_ui_host *ui,
                                                         float scale, int32_t width, int32_t height,
                                                         bool force_full) {
    if (force_full)
        return (optics_window_frame_damage){.full = true};
    optics_gfx_rect rects[OPTICS_WINDOW_DAMAGE_RECTS_CAPACITY];
    const uint32_t count =
        optics_window__ui_damage_rects(ui, rects, OPTICS_WINDOW_DAMAGE_RECTS_CAPACITY);
    return optics_window_damage_from(rects, count, scale, width, height);
}

optics_window_frame_damage optics_window_present_damage(const optics_window_present_state *state,
                                                        const optics_window_frame_packet *pkt) {
    if (optics_window_present_needs_full(state, pkt))
        return (optics_window_frame_damage){.full = true};
    return optics_window_frame_packet_damage(pkt);
}

optics_window_frame_damage
optics_window_present_buffer_damage(const optics_window_present_state *state,
                                    const optics_window_frame_packet *pkt,
                                    const optics_gfx_surface_info *info) {
    if (optics_window_present_needs_full(state, pkt) || pkt->force_paint || pkt->host_list)
        return (optics_window_frame_damage){.full = true};
    const bool swapped = info->rotation == OPTICS_GFX_SURFACE_ROTATION_90 ||
                         info->rotation == OPTICS_GFX_SURFACE_ROTATION_270;
    const int32_t width = (int32_t)(swapped ? info->height : info->width);
    const int32_t height = (int32_t)(swapped ? info->width : info->height);
    optics_window_frame_damage damage =
        optics_window_damage_from(pkt->damage, pkt->damage_count, pkt->scale, width, height);
    const optics_gfx_mat3x2 m = optics_gfx_surface_transform(info, 1.0f);
    for (uint32_t i = 0; i < damage.count; ++i)
        damage.rects[i] = optics_gfx_mat3x2_transform_rect(m, damage.rects[i]);
    return damage;
}

optics_gfx_result optics_window_frame_acquire(optics_gfx_surface *surface,
                                              const optics_window_frame_damage *dmg,
                                              uint64_t timeout_ns, optics_gfx_frame **out_frame) {
    optics_gfx_frame_begin_desc desc = optics_window_frame_begin_desc(dmg);
    desc.timeout_ns = timeout_ns;
    return optics_gfx_surface_begin_frame(surface, &desc, out_frame);
}

optics_window_pass_scope optics_window_frame_pass_scope(const optics_gfx_frame *frame) {
    optics_window_pass_scope scope = {};
    const optics_gfx_result r =
        optics_gfx_frame_repaint_scope(frame, &(optics_gfx_frame_repaint_scope_opts){
                                                  .out_rects = scope.rects,
                                                  .capacity = OPTICS_GFX_DAMAGE_CAPACITY,
                                                  .out_count = &scope.count,
                                                  .out_full = &scope.full,
                                              });
    /* An unanswerable scope, and a scope naming no pixel, repaint everything:
     * a pass must never be scoped narrower than what the ledger recorded. */
    if (r != OPTICS_GFX_OK || scope.full || scope.count == 0)
        return (optics_window_pass_scope){.full = true};
    return scope;
}

#define OPTICS_WINDOW_MAILBOX_FRESH 0x80000000u
#define OPTICS_WINDOW_MAILBOX_INDEX 0x3u

/* Drop the references a packet holds and reset every field so a recycled slot
 * can never leak stale metadata into the next frame. Runs on whichever thread
 * owns the packet at the time; in practice the UI thread (acquire) or teardown. */
static void packet_clear(optics_window_frame_mailbox *mb, optics_window_frame_packet *pkt) {
    optics_window__ui_snapshot_release(mb->ui, pkt->snapshot);
    if (pkt->host_list)
        optics_gfx_display_list_release(pkt->host_list);
    *pkt = (optics_window_frame_packet){};
}

void optics_window_mailbox_init(optics_window_frame_mailbox *mb, const optics_window_ui_host *ui) {
    if (!mb)
        return;
    memset(mb, 0, sizeof *mb);
    mb->ui = ui;
    mb->back = 0;
    mb->front = 2;
    atomic_init(&mb->middle, 1u);
    atomic_init(&mb->sequence, 0);
}

void optics_window_mailbox_destroy(optics_window_frame_mailbox *mb) {
    if (!mb)
        return;
    for (int i = 0; i < 3; i++)
        packet_clear(mb, &mb->pool[i]);
}

optics_window_frame_packet *optics_window_mailbox_acquire(optics_window_frame_mailbox *mb) {
    if (!mb)
        return nullptr;
    optics_window_frame_packet *pkt = &mb->pool[mb->back];
    packet_clear(mb, pkt);
    return pkt;
}

optics_window_frame_packet *
optics_window_mailbox_prepare(optics_window_frame_mailbox *mb,
                              const optics_window_frame_packet_desc *desc) {
    optics_window_frame_packet *pkt = optics_window_mailbox_acquire(mb);
    if (!pkt)
        return nullptr;
    pkt->snapshot = desc->snapshot;
    pkt->host_list = desc->host_list;
    pkt->width = desc->width;
    pkt->height = desc->height;
    pkt->scale = desc->scale;
    pkt->has_clear = desc->has_clear;
    pkt->clear_color = desc->clear_color;
    /* A host callback owns opaque content even if it produced no list on
     * this frame. UI damage alone cannot localise its changes (ADR-0178). */
    pkt->force_paint = desc->surface_forced || desc->has_host_content;
    if (!pkt->force_paint)
        pkt->damage_count = optics_window__ui_damage_rects(mb->ui, pkt->damage,
                                                           OPTICS_WINDOW_DAMAGE_RECTS_CAPACITY);
    return pkt;
}

void optics_window_mailbox_publish(optics_window_frame_mailbox *mb,
                                   optics_window_frame_packet *pkt) {
    if (!mb || pkt != &mb->pool[mb->back])
        return;

    OPTICS_GFX_PROFILE_ZONE(z, "window.mailbox_publish");
    pkt->sequence = atomic_fetch_add_explicit(&mb->sequence, 1, memory_order_relaxed) + 1;
    OPTICS_GFX_PROFILE_PLOT_INT("window.mailbox_seq", (int64_t)pkt->sequence);
    optics_window__ui_snapshot_retain(mb->ui, pkt->snapshot);
    if (pkt->host_list)
        pkt->host_list = optics_gfx_display_list_retain(pkt->host_list);

    /* Hand the filled packet over and take whatever was in the shared slot:
     * a spare, or a frame the presenter never got to (superseded). */
    const uint32_t old = atomic_exchange_explicit(
        &mb->middle, mb->back | OPTICS_WINDOW_MAILBOX_FRESH, memory_order_acq_rel);
    mb->back = old & OPTICS_WINDOW_MAILBOX_INDEX;
    OPTICS_GFX_PROFILE_ZONE_END(z);
}

optics_window_frame_packet *optics_window_mailbox_claim(optics_window_frame_mailbox *mb) {
    if (!mb)
        return nullptr;
    /* Only this thread ever clears FRESH, so once it is observed set the
     * exchange below is guaranteed to take a fresh packet — possibly a newer
     * one than the load saw, which is exactly what a claim should return. */
    if (!(atomic_load_explicit(&mb->middle, memory_order_acquire) & OPTICS_WINDOW_MAILBOX_FRESH))
        return nullptr;
    OPTICS_GFX_PROFILE_ZONE(z, "window.mailbox_claim");
    const uint32_t old = atomic_exchange_explicit(&mb->middle, mb->front, memory_order_acq_rel);
    mb->front = old & OPTICS_WINDOW_MAILBOX_INDEX;
    OPTICS_GFX_PROFILE_ZONE_END(z);
    return &mb->pool[mb->front];
}

bool optics_window_mailbox_pending(const optics_window_frame_mailbox *mb) {
    return mb &&
           (atomic_load_explicit(&mb->middle, memory_order_acquire) & OPTICS_WINDOW_MAILBOX_FRESH);
}
