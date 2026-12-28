/* frame_mailbox.h — wait-free triple-buffered snapshot exchange (ADR-0124).
 *
 * Establishes the thread-safe handoff channel between the UI / Event thread
 * (Thread 0) and the Compositor / Presentation thread (Thread 1).
 *
 * Design constraints:
 *   - Pure: lockless atomic pointer exchange (stdatomic.h). No mutexes on the
 *     hot path, preventing priority inversion between 1000Hz input and
 *     display VSync (INV-THREAD-01, INV-THREAD-02).
 *   - Triple-buffered: UI thread can publish at any rate; compositor thread
 *     always gets the latest complete snapshot without blocking.
 *   - Reference-counted: snapshots are retained on publish and released on
 *     recycling or mailbox destruction.
 */
#ifndef OPTICS_WINDOW_FRAME_MAILBOX_H
#define OPTICS_WINDOW_FRAME_MAILBOX_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include <optics/gfx/core.h>
#include <optics/gfx/math.h>
#include <optics/window/host.h>

/* Opaque role configuration carried with the size it describes. Wire
 * serials may wrap (including through zero). Only generation is ordered. */
typedef struct optics_window_frame_configure {
    uint64_t generation;
    uint32_t serial;
} optics_window_frame_configure;

typedef struct optics_window_frame_packet {
    optics_window_frame_configure configure;
    optics_window_ui_snapshot *snapshot; /* retained reference */
    optics_gfx_display_list *host_list;  /* optional retained host recorded content (ADR-0127) */
    uint64_t sequence;
    /* Damage as a set, not a box: the UI thread resolves the frame's regions and
     * the presentation thread consumes them without a second query (ADR-0143).
     * `damage_count == 0` means "everything" — a packet that could not describe
     * its damage must never be mistaken for "nothing changed". */
    optics_gfx_rect damage[OPTICS_WINDOW_DAMAGE_RECTS_CAPACITY];
    uint32_t damage_count;
    bool force_paint;
    bool has_clear;
    optics_gfx_color clear_color;
    float scale;
    int32_t width;
    int32_t height;
    /* The buffer is mapped onto the surface through a viewport (Wayland
     * wp_viewporter, fractional scaling) rather than an integer buffer scale.
     * Captured with the size and scale the packet was rendered for, so the
     * presenter stages surface geometry that matches this buffer (ADR-0178). */
    bool fractional_viewport;
    /* Token of the display grant (e.g. Wayland wl_surface.frame) that this
     * packet's commit delivers to the compositor; 0 = none. Backend-defined
     * and monotonic, so the presenter can report which grant a failed present
     * stranded (see optics_window_pulse_abort_applies). */
    uint64_t pulse_token;
    /* Elapsed UI-thread host display-list recording for this packet (Wayland pace trace). */
    int64_t host_record_ns;
} optics_window_frame_packet;

/* Decide whether a present failure reported for display grant `aborted` must
 * cancel the grant the event loop is waiting on.
 *
 * A grant requested on the UI thread only reaches the compositor with the
 * presenter's next successful commit. When a present fails, the grant it
 * carried is stranded and the loop would wait for a pulse that never comes —
 * unless a *later* packet carrying the same grant has already committed it,
 * or the loop has since moved on to a newer grant. Cancelling in either of
 * those cases would drop a live grant and stall the cadence instead.
 *
 * `pending` / `pending_token`: the loop's outstanding grant; `committed`: the
 * newest token the presenter has successfully committed. Pure, so the race is
 * unit-testable without a compositor. */
[[nodiscard]] static inline bool optics_window_pulse_abort_applies(bool pending,
                                                                   uint64_t pending_token,
                                                                   uint64_t aborted,
                                                                   uint64_t committed) {
    return pending && aborted != 0 && pending_token == aborted && committed < aborted;
}

/* Presenter-side surface continuity tracker (presentation thread only).
 *
 * Regional damage in `pkt->damage` describes only the delta from `sequence - 1`
 * to `sequence` against the clear colour of `sequence - 1`. If an intermediate
 * packet was superseded in the triple-buffered mailbox, if the previous present
 * failed, if the surface resized, or if `clear_color` changed, the persistent
 * surface content no longer matches the baseline `pkt->damage` was computed
 * against — so the pass must cover the full extent. */
typedef struct optics_window_present_state {
    uint64_t last_sequence;
    optics_gfx_color last_clear_color;
    bool has_presented;
    bool has_clear;
} optics_window_present_state;

[[nodiscard]] static inline bool
optics_window_present_needs_full(const optics_window_present_state *state,
                                 const optics_window_frame_packet *pkt) {
    if (!state || !pkt || !state->has_presented)
        return true;
    if (pkt->sequence != state->last_sequence + 1u)
        return true;
    if (pkt->has_clear && (!state->has_clear || pkt->clear_color != state->last_clear_color))
        return true;
    return false;
}

static inline void optics_window_present_record(optics_window_present_state *state,
                                                const optics_window_frame_packet *pkt) {
    if (!state || !pkt)
        return;
    state->last_sequence = pkt->sequence;
    state->has_presented = true;
    if (pkt->has_clear) {
        state->last_clear_color = pkt->clear_color;
        state->has_clear = true;
    } else {
        state->has_clear = false;
    }
}

/* Device-pixel damage scope for one frame, ready to hand to
 * `optics_gfx_canvas_pass_desc.damage` (ADR-0149).
 *
 * The conversion from UI-logical to device pixels happens here, once, because
 * it is the boundary at which the producer's units stop mattering: a backend that
 * scissors each rectangle independently, one that hands the set to a per-plane
 * damage hint, and one whose API takes a single rectangle all start from the same
 * array. Collapsing to one rectangle before this point destroys the localisation
 * irrecoverably (ADR-0143), so no helper here does it.
 *
 * `force` means "the whole frame is new" (a resize, a scale change, the very
 * first frame): the resulting scope is empty *and* flagged, which the canvas
 * reads as the full destination. An empty scope with `force` false would be
 * indistinguishable from "nothing changed", which is why the flag travels
 * separately rather than being encoded as a zero rectangle. */
typedef struct optics_window_frame_damage {
    optics_gfx_rect rects[OPTICS_WINDOW_DAMAGE_RECTS_CAPACITY];
    uint32_t count;
    bool full; /* every pixel may have changed */
} optics_window_frame_damage;

/* Resolve the packet's damage set into device pixels. A packet whose
 * `force_paint` is set, that carries an opaque `host_list`, whose set is empty,
 * or whose regions all fall outside the surface, yields `full = true` — never
 * "nothing". The device extent is derived from the packet's logical size and
 * scale, so the caller never has to know which unit the clip uses. */
[[nodiscard]] optics_window_frame_damage
optics_window_frame_packet_damage(const optics_window_frame_packet *pkt);

/* The same resolution for a host that presents ui directly, without the
 * mailbox (the single-threaded path). `width`/`height` are the surface's *device*
 * pixel extent (as reported by `optics_gfx_surface_get_info`), because this path has no
 * packet to derive them from. `force_full` is the host's own "everything
 * changed" signal. */
[[nodiscard]] optics_window_frame_damage
optics_window_frame_ui_damage(const optics_window_ui_host *ui, float scale, int32_t width,
                              int32_t height, bool force_full);

/* The packet's damage as the presenter must record it: the packet's own set,
 * or the full extent when the surface no longer holds the baseline the delta
 * was computed against (`optics_window_present_needs_full`). */
[[nodiscard]] optics_window_frame_damage
optics_window_present_damage(const optics_window_present_state *state,
                             const optics_window_frame_packet *pkt);

/* A pre-rotated window needs each upright damage rectangle transformed
 * into the same physical buffer coordinates as its canvas. Clip to the
 * negotiated extent, including the fractional last logical pixel. */
[[nodiscard]] optics_window_frame_damage
optics_window_present_buffer_damage(const optics_window_present_state *state,
                                    const optics_window_frame_packet *pkt,
                                    const optics_gfx_surface_info *info);

/* The frame-begin descriptor that records `dmg` as the frame's damage in the
 * surface's ledger (ADR-0205). The ledger is the single damage authority: the
 * frame's repaint scope, the present-time content copy and the damage the
 * swapchain present hands the compositor (`VkPresentRegionsKHR`) are all
 * derived from it. A set that names no rectangle is recorded as full, never as
 * "nothing changed" (ADR-0149). `dmg` must outlive the begin call. */
[[nodiscard]] static inline optics_gfx_frame_begin_desc
optics_window_frame_begin_desc(const optics_window_frame_damage *dmg) {
    optics_gfx_frame_begin_desc desc = OPTICS_GFX_FRAME_BEGIN_DESC_INIT;
    if (dmg && !dmg->full && dmg->count > 0) {
        desc.damage = (optics_gfx_damage){.rects = dmg->rects, .count = dmg->count};
        desc.damage_full = false;
    }
    return desc;
}

/* Begin the next frame of `surface` with `dmg` recorded (see
 * `optics_window_frame_begin_desc`). Every window presenter begins its frames
 * here; `tools/check_library_purity.py` rejects any other
 * `optics_gfx_surface_begin_frame` call under `libs/window`. */
[[nodiscard]] optics_gfx_result optics_window_frame_acquire(optics_gfx_surface *surface,
                                                            const optics_window_frame_damage *dmg,
                                                            uint64_t timeout_ns,
                                                            optics_gfx_frame **out_frame);
[[nodiscard]] static inline optics_gfx_result
optics_window_frame_begin(optics_gfx_surface *surface, const optics_window_frame_damage *dmg,
                          optics_gfx_frame **out_frame) {
    return optics_window_frame_acquire(surface, dmg, OPTICS_GFX_DEFAULT_FRAME_TIMEOUT_NS,
                                       out_frame);
}

/* The rectangles a canvas pass on `frame` must write: the repaint scope gfx
 * resolved from the recorded damage and the history the acquired image missed.
 * `full` selects the whole destination (`count == 0`), to be passed as
 * `optics_gfx_canvas_pass_desc.clear_extent`. */
typedef struct optics_window_pass_scope {
    optics_gfx_rect rects[OPTICS_GFX_DAMAGE_CAPACITY];
    uint32_t count;
    bool full;
} optics_window_pass_scope;

[[nodiscard]] optics_window_pass_scope
optics_window_frame_pass_scope(const optics_gfx_frame *frame);

/* A classic triple buffer. Three packets, three roles, and one atomic word:
 *
 *   back    owned by the UI thread — the packet it is filling.
 *   middle  the shared slot — the newest published packet, or a spare.
 *   front   owned by the presentation thread — the packet it is drawing.
 *
 * Publishing swaps `back` with `middle`; claiming swaps `front` with `middle`.
 * Each side always owns exactly one packet and the third is always in the
 * shared slot, so no packet can be lost, neither side can ever wait for the
 * other, and a burst of publishes simply overwrites the middle (the newest
 * frame wins). There is no fourth state to get wrong. */
typedef struct optics_window_frame_mailbox {
    optics_window_frame_packet pool[3];
    _Atomic(uint32_t) middle; /* pool index, OR'd with OPTICS_WINDOW_MAILBOX_FRESH when unclaimed */
    uint32_t back;            /* UI thread only           */
    uint32_t front;           /* presentation thread only */
    _Atomic(uint64_t) sequence;
    const optics_window_ui_host *ui; /* releases packet snapshots; may be null */
} optics_window_frame_mailbox;

/* `ui` owns the snapshots travelling through the mailbox; it releases them. */
void optics_window_mailbox_init(optics_window_frame_mailbox *mb, const optics_window_ui_host *ui);

/* Release every reference still parked in the mailbox. Call after the
 * presentation thread has stopped. */
void optics_window_mailbox_destroy(optics_window_frame_mailbox *mb);

/* UI thread: the packet to fill for the next frame. Never blocks, never
 * fails. References left in it by a superseded or already-presented frame are
 * released here, on the UI thread. */
[[nodiscard]] optics_window_frame_packet *
optics_window_mailbox_acquire(optics_window_frame_mailbox *mb);

/* UI thread. Capture damage alongside the snapshot it describes, before
 * any platform-specific grant or viewport metadata is added. Snapshot and
 * list remain borrowed until publish takes its own references. */
typedef struct optics_window_frame_packet_desc {
    optics_window_ui_snapshot *snapshot;
    optics_gfx_display_list *host_list;
    int32_t width, height;
    float scale;
    optics_gfx_color clear_color;
    bool has_clear;
    bool surface_forced;
    bool has_host_content;
} optics_window_frame_packet_desc;

[[nodiscard]] optics_window_frame_packet *
optics_window_mailbox_prepare(optics_window_frame_mailbox *mb,
                              const optics_window_frame_packet_desc *desc);

/* UI thread: publish the packet returned by the last acquire. Takes its own
 * references on the packet's snapshot and host list. Never blocks. */
void optics_window_mailbox_publish(optics_window_frame_mailbox *mb,
                                   optics_window_frame_packet *pkt);

/* Presentation thread: the newest published packet, or nullptr when nothing
 * new was published since the last claim. The packet stays valid until the
 * next claim. Never blocks. */
[[nodiscard]] optics_window_frame_packet *
optics_window_mailbox_claim(optics_window_frame_mailbox *mb);

/* Any thread: true while a published packet is waiting to be claimed. */
[[nodiscard]] bool optics_window_mailbox_pending(const optics_window_frame_mailbox *mb);

#endif /* OPTICS_WINDOW_FRAME_MAILBOX_H */
