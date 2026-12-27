/* display_pacer.h — the frame-cadence state machine (ADR-0122).
 *
 * ============================================================================
 *  Why this exists
 * ============================================================================
 *
 * Optics used to pace presentation from the client side: each backend slept in
 * its own event loop for a hardcoded ~60 Hz period (`ACTIVE_PERIOD_NS`) and
 * re-derived the next wake-up from the timestamp of the *last real paint*.
 * That produced three structural failures (ADR-0122 §Context):
 *
 *   1. Phase drift. The client's monotonic clock and the display's VBlank
 *      never agree exactly, so a client that "counts to 16.6 ms on its own"
 *      beats against the compositor and drops/piles up frames. The user sees
 *      irregular micro-stutter, not a steady frame rate.
 *   2. High-refresh degradation. A hardcoded 60 Hz period caps a 120/144 Hz
 *      display and lands on non-integer frame multiples.
 *   3. A zero-render skip left the scheduling baseline frozen in the past,
 *      so `next_deadline = last_render_ns + period` fell before *now*, the
 *      poll budget went to 0, and the loop busy-spun a full CPU core.
 *
 * The pacer is the single authority for cadence. It is deliberately a *pure*
 * state machine: no platform headers, no clock, no allocation, no I/O. The
 * backend owns the platform VSync source and feeds pulses in; the pacer
 * answers "paint, skip, or sleep — and until when".
 *
 * ============================================================================
 *  Cadence model
 * ============================================================================
 *
 * Two driving modes, chosen per tick:
 *
 *   Pulse-driven (preferred). While input is warm, an animation is in flight,
 *   chrome is damaged, or the host is streaming, the backend subscribes to the
 *   compositor's VSync pulse (`wl_surface.frame` on Wayland, the display link
 *   on macOS, the waitable swapchain on Win32). The pacer paints *only* when a
 *   pulse has actually been delivered — lockstep with the display, which is
 *   what removes phase drift and unlocks high refresh rates for free
 *   (INV-PACE-01, INV-PACE-02).
 *
 *   Timer-driven (fallback). For the caret-blink idle tick, and for platform
 *   paths that cannot deliver a pulse, the pacer emits a display-aligned
 *   deadline: a whole number of refresh intervals, so the client never
 *   produces frames at a rate coprime with the display.
 *
 * ============================================================================
 *  Invariants (ADR-0122)
 * ============================================================================
 *
 * `[INV-PACE-03]`: every non-quiescent decision carries `wait_timeout_ns >= 1`.
 * That is a hard postcondition of `optics_window_pacer_tick` and the reason the old
 * 0 ms-poll spin is structurally impossible: the schedule can only move
 * forward (in whole display intervals), and it is never re-derived from a
 * render timestamp. A zero-render skip advances the cadence exactly like a
 * paint does.
 *
 * The simulation clock (`sim_time_ns`) is the compositor's pulse time when one
 * was delivered, else the wall clock. It is never derived from a previous
 * render timestamp either — animations are evaluated against the moment the
 * frame is projected to reach the display, not against when the last frame
 * finished (INV-PACE-04).
 */
#ifndef OPTICS_WINDOW_DISPLAY_PACER_H
#define OPTICS_WINDOW_DISPLAY_PACER_H

#include <stdbool.h>
#include <stdint.h>

/* What the caller should do with this iteration. */
typedef enum optics_window_pace_action : uint32_t {
    /* Render and present a frame. */
    OPTICS_WINDOW_PACE_PAINT = 0,
    /* Do not render; keep the schedule (or the pulse subscription) alive.
     * This is the zero-render skip: the cadence advances, the GPU sleeps. */
    OPTICS_WINDOW_PACE_SKIP = 1,
    /* Nothing is pending: drop the pulse subscription and block until an
     * external wake (input, wakeup seam, accessibility, a timeout cap). */
    OPTICS_WINDOW_PACE_QUIESCE = 2,
} optics_window_pace_action;

/* Which clock a presentation iteration is actually using (ADR-0187). The pacer
 * never claims a projected present time it does not have: PRESENT requires a
 * real presented timestamp, COMPOSITOR a compositor pulse, WALL the monotonic
 * clock. */
typedef enum optics_window_time_source : uint32_t {
    OPTICS_WINDOW_TIME_WALL = 0,
    OPTICS_WINDOW_TIME_COMPOSITOR = 1,
    OPTICS_WINDOW_TIME_PRESENT = 2,
} optics_window_time_source;

/* One iteration's worth of platform/application observations. */
typedef struct optics_window_pace_inputs {
    /* Monotonic clock (CLOCK_MONOTONIC on POSIX). Always required. */
    int64_t now_ns;

    /* Compositor pulse time for this iteration, in the same monotonic clock.
     * Zero when no pulse was delivered. On Wayland this is `wl_callback.done`;
     * on macOS the display-link timestamp; on Win32 the present time. */
    int64_t pulse_time_ns;

    /* Display refresh period. Zero or out of range keeps the last known value
     * (a backend that has not learned the refresh rate yet). */
    int64_t refresh_ns;

    /* Source of `pulse_time_ns` when a pulse fired. A backend with no pulse
     * source reports WALL; the pacer only consults it while `pulse_fired`. */
    optics_window_time_source time_source;

    /* A compositor pulse was consumed this iteration. */
    bool pulse_fired;

    /* A pulse subscription is outstanding (requested, not yet fired). A
     * subscription attached to real content keeps subsequent paints in lockstep. */
    bool pulse_pending;

    /* The outstanding subscription was committed with no new buffer. A host
     * redraw or UI damage can replace this idle grant with the first real frame. */
    bool pulse_without_buffer;

    /* This backend can deliver pulses. False makes the pacer substitute a
     * display-aligned timer, which preserves the no-spin invariant. */
    bool have_pulse_source;

    /* Genuine user input (pointer/keyboard/scroll/IME) since the last tick.
     * Frame-callback and buffer-release traffic must NOT set this. */
    bool input_active;

    /* The host asked for another frame (optics_window_request_animation_frame). */
    bool host_animating;

    /* An eased value / spring is still in flight inside ui
     * (optics_window_ui_frame.animating). Keeps the cadence warm; it does not by itself
     * force a paint — the chrome damage the build reports does. */
    bool ui_animating;

    /* The host declared this frame a zero-render skip
     * (optics_window_request_frame_skip_render): canvas unchanged, cadence continues. */
    bool host_skip_render;

    /* The host declared this frame's canvas static (optics_window_record_mark_static). */
    bool host_static;

    /* The host supplies canvas or frame content via cfg->record / cfg->prepare.
     * Hosts without one only ever paint on ui chrome damage. */
    bool has_host_content;

    /* optics_window_ui_frame.damaged: the UI chrome itself changed. This already
     * includes a caret blink *flip* (ADR-0151), because ui reports the
     * transition as damage — so a flip paints through `forced`, exactly like
     * any other chrome change. */
    bool chrome_damaged;

    /* A caret blink clock is live: some text widget holds focus and the blink
     * is enabled (optics_window_ui_frame.caret_ticking).
     *
     * This is a *level*, and it deliberately does not force a paint. Its only
     * job is to keep the low idle tick alive, because ui advances the blink
     * clock by `dt_seconds` — a contexthat stopped receiving frames could
     * never reach its next phase, and the caret would freeze mid-blink. The
     * paint itself is owed by `chrome_damaged` on the frame a flip lands.
     *
     * Reporting "a caret exists" as damage instead (the pre-ADR-0151
     * contract) made every focused text field a permanent animation. */
    bool caret_ticking;

    /* The swapchain contents were discarded (resize / scale change / first
     * frame). Forces a paint regardless of any skip declaration. */
    bool surface_needs_paint;
} optics_window_pace_inputs;

/* The pacer's verdict for this iteration. */
typedef struct optics_window_pace_decision {
    optics_window_pace_action action;

    /* Subscribe to the next compositor pulse. The backend requests
     * `wl_surface.frame` before the next commit when this is set. */
    bool request_pulse;

    /* Content wanted to paint (not skipped or static), but the pacer
     * deferred drawing until the next display pulse or timer tick. */
    bool paint_deferred;

    /* Animation clock for this iteration, in the monotonic clock domain. */
    int64_t sim_time_ns;
    /* Which clock `sim_time_ns` came from: COMPOSITOR/PRESENT when a pulse
     * fired, WALL otherwise (INV-PACE-04 restated truthfully). */
    optics_window_time_source time_source;

    /* Poll budget in nanoseconds. Guaranteed `>= 1` unless the action is
     * OPTICS_WINDOW_PACE_QUIESCE, in which case it is 0 and the caller blocks with its
     * own cap (INV-PACE-03). */
    int64_t wait_timeout_ns;
} optics_window_pace_decision;

/* Pacing tunables. Exposed for tests / hosts that need to retune; the
 * defaults are what the backends use. */
typedef struct optics_window_pacer {
    int64_t refresh_ns;     /* display period; always in [MIN, MAX]        */
    int64_t grace_ns;       /* stay active this long after input           */
    int64_t idle_target_ns; /* caret-tick target; rounded up to a multiple */
    int64_t poll_cap_ns;    /* max sleep while subscribed to pulses        */
    int64_t last_input_ns;  /* last genuine input                          */
    int64_t idle_next_ns;   /* next timer-driven tick (0 = unarmed)        */
    bool have_input;        /* input seen at least once (arms the grace)   */
    bool idle_armed;        /* idle_next_ns holds a valid deadline         */
    /* The host asked for another frame and has not been given one yet.
     * Latched rather than edge-triggered because the request normally comes
     * from cfg->record, which does not run on a skip iteration: without the
     * latch a single lockstep skip would look like "the host stopped
     * animating" and drop the cadence to the idle tick mid-animation. */
    bool animating;
} optics_window_pacer;

/* 60 Hz is the *fallback* period for a backend that has not yet learned the
 * real refresh rate — never a hardcoded target (INV-PACE-02). */
#define OPTICS_WINDOW_PACE_DEFAULT_REFRESH_NS 16666667LL
/* 1000 Hz..10 Hz bounds: below/above these a "refresh rate" is a bug, not a
 * display. Out-of-range values are clamped so the pacer can never be driven
 * into a spin by a garbage pulse. */
#define OPTICS_WINDOW_PACE_REFRESH_MIN_NS 1000000LL
#define OPTICS_WINDOW_PACE_REFRESH_MAX_NS 100000000LL

void optics_window_pacer_init(optics_window_pacer *p);
void optics_window_pacer_set_refresh(optics_window_pacer *p, int64_t refresh_ns);
int64_t optics_window_pacer_refresh_ns(const optics_window_pacer *p);

/* Advance one iteration. Called by the backend after it has drained platform
 * events (so `pulse_fired` / `input_active` reflect this iteration) and before
 * it decides whether to render. */
[[nodiscard]] optics_window_pace_decision
optics_window_pacer_tick(optics_window_pacer *p, const optics_window_pace_inputs *in);

/* ---- Host-scheduled wake deadlines (optics_window_schedule_wake_ms, ADR-0178) ----
 *
 * One deadline per loop, in the backend's monotonic nanoseconds; 0 = none.
 * Shared by every backend so the merge / clamp / consume rules cannot drift. */

/* Smallest delay a wake may request: a zero delay would turn the wait into a
 * non-blocking poll, which is the spin INV-PACE forbids. */
#define OPTICS_WINDOW_WAKE_MIN_NS 1000000LL

/* Fold a new request into the pending deadline: the earliest deadline wins. */
[[nodiscard]] static inline int64_t optics_window_wake_merge(int64_t deadline_ns, int64_t now_ns,
                                                             uint32_t delay_ms) {
    int64_t delay_ns = (int64_t)delay_ms * 1000000LL;
    if (delay_ns < OPTICS_WINDOW_WAKE_MIN_NS)
        delay_ns = OPTICS_WINDOW_WAKE_MIN_NS;
    const int64_t target = now_ns + delay_ns;
    return (deadline_ns == 0 || target < deadline_ns) ? target : deadline_ns;
}

/* Clamp the loop's wait so it wakes no later than the deadline. `wait_ns < 0`
 * means "wait indefinitely"; `wait_ns == 0` (a frame already due) stays 0. A
 * pending deadline never yields less than OPTICS_WINDOW_WAKE_MIN_NS, so an
 * overdue deadline is consumed by the next iteration instead of spinning. */
[[nodiscard]] static inline int64_t optics_window_wake_clamp(int64_t deadline_ns, int64_t now_ns,
                                                             int64_t wait_ns) {
    if (deadline_ns <= 0 || wait_ns == 0)
        return wait_ns;
    int64_t remaining = deadline_ns - now_ns;
    if (remaining < OPTICS_WINDOW_WAKE_MIN_NS)
        remaining = OPTICS_WINDOW_WAKE_MIN_NS;
    return (wait_ns < 0 || remaining < wait_ns) ? remaining : wait_ns;
}

/* Consume the deadline once reached: returns true (and clears it) when due. */
[[nodiscard]] static inline bool optics_window_wake_take_due(int64_t *deadline_ns, int64_t now_ns) {
    if (!deadline_ns || *deadline_ns <= 0 || now_ns < *deadline_ns)
        return false;
    *deadline_ns = 0;
    return true;
}

/* Milliseconds for a millisecond-granular wait API, rounded up so the loop
 * never wakes before the deadline it was clamped to. Negative stays negative. */
[[nodiscard]] static inline int64_t optics_window_wake_ns_to_ms_ceil(int64_t wait_ns) {
    if (wait_ns <= 0)
        return wait_ns < 0 ? -1 : 0;
    return (wait_ns + 999999LL) / 1000000LL;
}

/* ---- Pulse-aligned motion coalescing (ADR-0122) ----
 *
 * When a compositor display pulse (`wl_surface.frame`) is already in flight
 * and the loop woke solely from continuous pointer motion (no pulse fired, no
 * discrete button press/release, key, text, or scroll event, no geometry
 * change, no due wake or explicit animation request, and not a poll timeout),
 * defer rebuilding the UI frame until the pulse arrives. The latest pointer
 * position stays in the accumulator, eliminating wasted 500-1000 Hz mid-frame
 * UI/a11y rebuilds that contend with vsync delivery. */
[[nodiscard]] static inline bool
optics_window_pace_coalesce_motion(bool pulse_pending, bool pulse_fired, bool woke_on_event,
                                   bool discrete_input, bool geometry_changed, bool host_wake_due,
                                   bool animation_requested) {
    return pulse_pending && !pulse_fired && woke_on_event && !discrete_input && !geometry_changed &&
           !host_wake_due && !animation_requested;
}

#endif /* OPTICS_WINDOW_DISPLAY_PACER_H */
