/* wayland/run.c — native Wayland window + gfx + optics_window_input.
 *
 * Replaces the GLFW glue the examples used to share. Pure Wayland:
 * xdg-shell for the toplevel, xdg-decoration for a server-side title bar
 * when available, xkbcommon for the keymap, and optics_gfx_surface_native_desc
 * (OPTICS_GFX_NATIVE_SURFACE_WAYLAND) to hand gfx core the native
 * wl_display/wl_surface (ADR-0212). Pointer and keyboard events are folded
 * into one optics_window_input per frame (ADR-0029).
 */

#include "wayland/internal.h"

#include "frame/frame_capture.h"
#include <time.h>

/* optics_window_set_cursor is a public, context-free API; it reaches the active
 * app's platform through this single static pointer. Set at the top of
 * optics_window_run_wayland, cleared at exit. Documented as thread-affine:
 * callers must drive it from the same thread that runs optics_window_run. */
thread_local wp_platform *g_active_pl = nullptr;

/* Theme watcher callback: invoked on the window main thread (delivered
 * through the wakeup seam) when the portal emits a SettingChanged for
 * org.freedesktop.appearance.color-scheme. */
static void wp_on_color_scheme_changed(optics_window_color_scheme scheme, void *user) {
    wp_platform *pl = user;
    if (!pl || !pl->ui)
        return;
    optics_window__ui_set_color_scheme(pl->ui, scheme);
    pl->animation_frame_requested = true;
}

/* Accessibility-preference watcher callback (ADR-0075): same delivery path
 * as the theme watcher. Applies the three OS accessibility preferences to
 * ui directly — this is the "last mile" that ui cannot own: ui is
 * headless and policy-free, window is the layer that can see the OS. */
static void wp_on_a11y_prefs(const optics_window_a11y_prefs *prefs, void *user) {
    wp_platform *pl = user;
    if (!pl || !pl->ui)
        return;
    optics_window__ui_set_a11y_prefs(pl->ui, prefs);
    pl->animation_frame_requested = true;
}

/* Main thread: fractional presentation through wp_viewporter is active once
 * the compositor sent a fractional preferred scale and a viewport exists. */
static bool wp_fractional_viewport(const wp_platform *pl) {
    return pl->viewport && pl->has_fractional_scale;
}

/* Main thread: the geometry of a buffer rendered for the current logical size
 * and scale. Its buffer_w/h are the swapchain extent to render at. */
static optics_window_surface_geometry wp_current_geometry(const wp_platform *pl) {
    return optics_window_surface_geometry_for(pl->width, pl->height, pl->scale,
                                              wp_fractional_viewport(pl));
}

/* Diagnostics go to stderr, never stdout: a consumer's stdout may be an
 * IPC wire (see optics_gfx_console_logger). */
static void log_raw(const optics_window_input *in) {
    static const char *names[OPTICS_WINDOW_BUTTON_COUNT] = {"left", "right", "middle"};
    for (int b = 0; b < OPTICS_WINDOW_BUTTON_COUNT; b++) {
        if (in->mouse_pressed[b])
            fprintf(stderr, "[raw] mouse press   %s\n", names[b]);
        if (in->mouse_released[b])
            fprintf(stderr, "[raw] mouse release %s\n", names[b]);
    }
    if (in->scroll_x != 0.0f || in->scroll_y != 0.0f || in->scroll_pixels_x != 0.0f ||
        in->scroll_pixels_y != 0.0f)
        fprintf(stderr, "[raw] scroll dx=%.2f dy=%.2f px dx=%.2f dy=%.2f\n", in->scroll_x,
                in->scroll_y, in->scroll_pixels_x, in->scroll_pixels_y);
    for (uint32_t k = 0; k < in->key_count; k++)
        fprintf(stderr, "[raw] key %d %s%s\n", in->keys[k].key,
                in->keys[k].pressed ? "down" : "up  ", in->keys[k].repeat ? " (repeat)" : "");
}

static void wp_trace_decision(wp_pace_trace *trace, uint64_t token,
                              const optics_window_pace_inputs *in,
                              const optics_window_pace_decision *d, int64_t build_ns) {
    wp_pace_trace_add(
        trace, (wp_pace_trace_sample){.event = WP_PACE_TRACE_DECISION,
                                      .now_ns = optics_window_now_ns(),
                                      .pulse_token = token,
                                      .decision = {.action = d->action,
                                                   .request = d->request_pulse,
                                                   .pending = in->pulse_pending,
                                                   .fired = in->pulse_fired,
                                                   .damaged = in->chrome_damaged,
                                                   .forced = in->surface_needs_paint,
                                                   .host_animation = in->host_animating,
                                                   .ui_animation = in->ui_animating,
                                                   .host_skip = in->host_skip_render,
                                                   .host_static = in->host_static,
                                                   .has_content = in->has_host_content,
                                                   .input = in->input_active,
                                                   .caret = in->caret_ticking,
                                                   .pulse_without_buffer = in->pulse_without_buffer,
                                                   .build_ns = build_ns}});
}

static optics_gfx_display_list *wp_record_host(const optics_window_opts *cfg, float scale,
                                               bool trace, int64_t *elapsed_ns) {
    const bool measure = trace && cfg->record;
    const int64_t start = measure ? optics_window_now_ns() : 0;
    optics_gfx_display_list *list = optics_window_record_host_canvas(cfg, scale);
    *elapsed_ns = measure ? optics_window_now_ns() - start : 0;
    return list;
}

/* ------------------------------------------------------------------ */
/*  Run                                                                */
/* ------------------------------------------------------------------ */

int optics_window_run_wayland(const optics_window_opts *cfg) {
    /* All resources declared up front and NULL/VK_NULL_HANDLE-initialized so
     * a single `fail:` cleanup block can run on every exit path (error or
     * success) without referencing out-of-scope or indeterminate pointers. */
    optics_gfx_device *device = nullptr;
    optics_gfx_surface *surface = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    const optics_window_ui_host *ui = nullptr; /* set once the UI host started */
    bool ui_started = false;
    bool host_started = false;
    wp_pace_trace *present_trace = nullptr;
    const char *trace_path = nullptr;
    int trace_fd = -1;
    int rc = 1; /* pessimistic; set to 0 only on success */

    wp_platform pl = {
        .running = true,
        .width = cfg->width > 0 ? cfg->width : 960,
        .height = cfg->height > 0 ? cfg->height : 720,
        .scale = 1.0f,
        .pending_scale = 1.0f,
        .a11y_running = false,
        .a11y_fd = -1, /* so the cleanup guards are correct even if
                        * we fail before the bridge is started */
        .wakeup_fd = -1,
        .presentation_clock_id = -1,
        .repeat_fd = -1,
        .repeat_rate = 25,
        .repeat_delay = 250,
    };

    /* Publish `pl` as the active app instance so the context-free
     * optics_window_set_cursor() can reach it. Cleared on the way out (success
     * or fail). */
    g_active_pl = &pl;

    /* --- Wayland connection + globals ---------------------------- */
    pl.display = wl_display_connect(nullptr);
    if (pl.display)
        optics_window_fd_open_record(wl_display_get_fd(pl.display), "fd_display");
    if (!pl.display) {
        fprintf(stderr, "no Wayland display (is a compositor running?)\n");
        /* Unpublish before the stack frame dies: the globals must never
         * outlive `pl` (an optics_window_set_cursor after a failed start would
         * otherwise read freed stack). Same invariant as the fail path. */
        g_active_pl = nullptr;
        return 1;
    }

    wp_cursor_begin();

    /* Cross-thread wakeup seam: an eventfd in wp_pump_events' poll set, plus
     * a kick that writes to it. Must exist before the theme watcher starts
     * (its pump thread posts through this seam). Created only after the
     * early return above so that path cannot leak the fd or leave a kick
     * registered against stack memory. */
    pl.wakeup_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (pl.wakeup_fd >= 0) {
        optics_window_fd_open_record(pl.wakeup_fd, "fd_wakeup");
        optics_window_platform_wakeup_set_kick(wp_wakeup_kick, &pl);
    }

    if (!wp_init_keyboard(&pl) || !wp_bind_globals(&pl))
        goto fail;

    /* --- Native gfx device (Wayland presentation) ---------------- */
    optics_gfx_device_desc ddesc = {
        .type = OPTICS_GFX_TYPE_DEVICE_DESC,
        .log = optics_gfx_console_logger,
        .validation = OPTICS_GFX_VALIDATION_AUTO,
        .frames_in_flight = 2,
        .presentation = OPTICS_GFX_NATIVE_SURFACE_WAYLAND,
    };
    if (optics_gfx_device_create(&ddesc, &device) != OPTICS_GFX_OK) {
        fprintf(stderr, "optics_gfx_device_create failed\n");
        goto fail;
    }

    if (!wp_create_window(&pl, cfg))
        goto fail;

    /* If no output reported yet (rare), keep the default scale = 1; the
     * frame loop will pick up changes via pl.pending_scale. */
    if (pl.pending_scale > 0.0f) {
        pl.scale = pl.pending_scale;
        optics_window_emit_scale(pl.scale);
    }

    /* --- Native surface + gfx surface/canvas ------------------- */
    /* Swapchain is sized in *device* pixels while layout and
     * optics_window_input stay in logical units. No surface geometry is
     * staged here: buffer scale, viewport destination and opaque region are
     * committed with the first buffer that has them (wp_present_frame). */
    const optics_window_surface_geometry init_geometry = wp_current_geometry(&pl);
    optics_gfx_surface_native_desc native_desc = {
        .type = OPTICS_GFX_TYPE_SURFACE_NATIVE_DESC,
        .kind = OPTICS_GFX_NATIVE_SURFACE_WAYLAND,
        .handle_a = pl.display,
        .handle_b = pl.surface,
    };
    optics_gfx_surface_desc sdesc = {
        .type = OPTICS_GFX_TYPE_SURFACE_DESC,
        .next = &native_desc,
        .width = init_geometry.buffer_w,
        .height = init_geometry.buffer_h,
        /* Non-blocking present (MAILBOX, or IMMEDIATE as fallback — see
         * pick_present_mode in gfx). A FIFO/vsync present blocks the main
         * thread in acquire until the compositor releases an image,
         * freezing input handling and time-based UI between frames;
         * the frame loop paces itself instead (see below). */
        .vsync = false,
    };
    if (optics_gfx_surface_create(device, &sdesc, &surface) != OPTICS_GFX_OK) {
        fprintf(stderr, "optics_gfx_surface_create failed\n");
        goto fail;
    }

    if (optics_gfx_canvas_create(
            &(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC, .surface = surface},
            &canvas) != OPTICS_GFX_OK) {
        fprintf(stderr, "optics_gfx_canvas_create failed\n");
        goto fail;
    }

    if (!optics_window__ui_start(cfg->ui,
                                 &(optics_window_ui_start_info){
                                     .device = device,
                                     .scale = pl.scale,
                                     .dark = cfg->dark || optics_window_system_prefers_dark(),
                                     .services = {.clipboard_set_text = wp_clip_set_text,
                                                  .clipboard_request_text = wp_clip_request_text,
                                                  .start_drag = wp_start_drag,
                                                  .user = &pl},
                                 })) {
        fprintf(stderr, "window UI host start failed\n");
        goto fail;
    }
    ui = cfg->ui;
    ui_started = true;

    if (cfg->start && !cfg->start(device, cfg->user)) {
        fprintf(stderr, "window host start callback failed\n");
        goto fail;
    }
    host_started = true;

    const char *trace_env = getenv("OPTICS_TRACE_PACE");
    if (trace_env && strcmp(trace_env, "1") == 0) {
        trace_path = getenv("OPTICS_TRACE_PACE_FILE");
        pl.pace_trace = calloc(1, sizeof *pl.pace_trace);
        if (!cfg->prepare)
            present_trace = calloc(1, sizeof *present_trace);
        trace_fd = wp_pace_trace_connect(getenv("OPTICS_TRACE_PACE_FD"), pl.presentation_clock_id);
        if (pl.pace_trace) {
            pl.pace_trace->stream_fd_plus_one = trace_fd + 1;
            pl.pace_trace->stream_name = "main";
        }
        if (present_trace) {
            present_trace->stream_fd_plus_one = trace_fd + 1;
            present_trace->stream_name = "presenter";
        }
    }
    wp_present_context pctx = {
        .pl = &pl,
        .device = device,
        .surface = surface,
        .canvas = canvas,
        .cfg = cfg,
        .trace = present_trace,
    };

    wp_presenter_start(&pctx);

    /* --- Frame loop --------------------------------------------------
     * Presentation is paced by the display, not by this loop (ADR-0122).
     *
     * The surface still presents non-blocking (Mailbox, see optics_gfx_surface_desc
     * above) so that acquiring an image can never freeze input handling — but
     * the loop no longer *times* anything itself. It subscribes to the
     * compositor's frame grant (wl_surface.frame, armed in wp_request_pulse
     * before each commit) and draws when that grant arrives. The display's
     * refresh is the cadence: 120/144 Hz panels are followed rather than
     * clamped to an assumed 60 Hz, and the client clock can no longer beat
     * against the compositor's latch (the old micro-stutter).
     *
     * optics_window_pacer (display_pacer.h) is the single authority for the cadence and
     * owns the whole decision: paint, skip, or quiesce — plus the poll budget.
     * Two properties are structural, not incidental:
     *
     *   - A zero-render skip (optics_window_request_frame_skip_render) advances the
     *     cadence exactly like a paint. The pulse train, not an arithmetic
     *     deadline derived from the last *paint*, is the schedule, so the
     *     deadline can never land in the past and spin a core.
     *   - Animations are evaluated against the compositor's pulse timestamp
     *     (`sim_ns`), not against the wall clock when the frame was built.
     *
     * A ui-only host reaches full quiescence (no pending frame at all, the
     * loop blocking in poll()); a host with cfg->record keeps at least the low
     * idle tick so its cfg->build can observe state it owns. */
    optics_window_pacer pacer;
    optics_window_pacer_init(&pacer);

    int frame_no = 0;
    /* Hosts with a canvas callback own opaque content: only they can say
     * whether it moved, so they never reach full quiescence (the pacer keeps
     * at least the low idle tick running cfg->build). Constant for the run. */
    const bool has_host_content = (cfg->prepare != nullptr || cfg->record != nullptr);
    /* Sticky until a frame containing the latest ui build is actually
     * presented. Layout/draw hashes compare consecutive builds; without this
     * host-side latch an acquire timeout could let the next identical build
     * look clean and permanently skip content that never reached screen. */
    bool surface_needs_paint = true;
    bool has_presented_clear = false;
    optics_gfx_color last_presented_clear = {};
    /* No frame pending: block in poll() until something external happens.
     * Seeded false so the first iteration always runs the build. */
    bool quiesced = false;
    /* Poll budget for the next iteration (ns). 0 = "no deadline, use the cap".
     * optics_window_pacer_tick guarantees this is `>= 1` whenever it is not quiescing,
     * which is what makes a 0 ms poll — and the 100% CPU spin it caused —
     * unreachable. */
    long long wait_ns = 0;
    long long last_sim_ns = 0;
    double prev_cx = pl.acc.cx, prev_cy = pl.acc.cy;

    pl.ui = ui;

    /* Live colour-scheme watching: only when not forcing dark. The watcher
     * pumps the portal on its own thread and posts through the wakeup seam;
     * the callback runs on this thread (via optics_window_platform_wakeup_drain in
     * wp_pump_events) and updates the ui theme in place — the next frame
     * renders with the new palette. -1 means the feature is unavailable
     * (no libsystemd at build time, or portal unreachable) — silently
     * degrade to the startup-only query. The backend uses its reserved
     * internal slot (theme_watch_internal.h), never the host's public
     * optics_window_color_scheme_watch registration. */
    pl.theme_watching = false;
    pl.a11y_prefs_watching = false;
    pl.a11y_fd = -1;
    if (!cfg->dark)
        pl.theme_watching =
            (optics_window_theme__watch_backend(wp_on_color_scheme_changed, &pl) == 0);

    /* Accessibility preferences (ADR-0075): apply the OS's
     * reduced-motion / high-contrast / text-scale preferences to ui at
     * startup, then watch for live changes through the same shared portal
     * pump as the theme (backend slot, a11y_prefs_internal.h). Applied
     * unconditionally — accessibility is not opt-in. */
    {
        optics_window_a11y_prefs prefs = optics_window_a11y_prefs_query();
        optics_window__ui_set_a11y_prefs(ui, &prefs);
    }
    pl.a11y_prefs_watching = (optics_window_a11y_prefs__watch_backend(wp_on_a11y_prefs, &pl) == 0);

    /* Accessibility bridge: connect to the host a11y subsystem. Fail-soft:
     * if the bridge is unavailable we silently skip — the app still runs.
     * The bus fd (Linux) joins the wp_pump_events poll set (internal integration
     * point, src/a11y/a11y_internal.h), so method calls are answered on this thread. */
    pl.a11y_running = (optics_window_a11y_init() == 0);
    if (pl.a11y_running)
        pl.a11y_fd = optics_window_a11y__fd();

    const bool trace_pace = pl.pace_trace != nullptr;
    uint32_t coalesced_motions = 0;
    bool pulse_from_paint = false;

    while (pl.running) {
        /* --- 1. Sleep until the display grants a frame, or something -----
         * external needs us (input, a wakeup-seam callback, an a11y event).
         * The budget comes straight from the pacer; it is never re-derived
         * here from render timestamps, and never 0 while a frame is pending.
         * The cap keeps the sd-bus fd's poll mask fresh while we wait on a
         * pulse that arrives on the display fd anyway. */
        /* Quiescent polling refreshes the sd-bus mask. Host timers and the
         * outstanding grant have independent deadlines. A host timer or an
         * interrupted poll cannot expire a grant early. */
        int64_t budget_ns = quiesced ? pacer.poll_cap_ns : wait_ns;
        if (pl.frame_cb_deadline_ns > 0 || pl.wake_deadline_ns > 0) {
            const int64_t poll_start = optics_window_now_ns();
            budget_ns = optics_window_wake_clamp(pl.frame_cb_deadline_ns, poll_start, budget_ns);
            budget_ns = optics_window_wake_clamp(pl.wake_deadline_ns, poll_start, budget_ns);
        }
        const int timeout_ms = (int)optics_window_wake_ns_to_ms_ceil(budget_ns);
        bool woke_on_event = wp_pump_events(&pl, timeout_ms);
        if (wl_display_get_error(pl.display) != 0 ||
            (pl.has_presenter_thread &&
             atomic_load_explicit(&pl.presenter_error, memory_order_acquire) != OPTICS_GFX_OK))
            goto fail;
        if (!pl.running)
            break;
        if (pl.has_presenter_thread &&
            atomic_exchange_explicit(&pl.presenter_retry, false, memory_order_acquire)) {
            wp_presenter_on_present_aborted(&pl);
            surface_needs_paint = true;
            quiesced = false;
            if (!pl.frame_cb_pending)
                pulse_from_paint = false;
        }
        /* --- 2. Classify what woke us ---------------------------------- */
        bool pulse_fired = pl.frame_cb_fired;
        long long pulse_time = pl.frame_cb_time_ns;
        pl.frame_cb_fired = false;
        if (pulse_fired)
            pulse_from_paint = false;

        long long now = optics_window_now_ns();
        const bool host_wake_due = optics_window_wake_take_due(&pl.wake_deadline_ns, now);

        /* An unacknowledged request can survive early wakes. Cancel only
         * when this request's own watchdog expires. */
        if (optics_window_wake_take_due(&pl.frame_cb_deadline_ns, now)) {
            if (trace_pace)
                wp_pace_trace_add(pl.pace_trace, (wp_pace_trace_sample){
                                                     .event = WP_PACE_TRACE_TIMEOUT,
                                                     .now_ns = now,
                                                     .pulse_token = pl.pulse_token,
                                                     .timeout_ms = WP_FRAME_CALLBACK_TIMEOUT_MS,
                                                 });
            wp_cancel_pulse(&pl);
            pulse_from_paint = false;
        }

        /* Coalesce continuous pointer motion (including during drags) while a
         * compositor pulse is already in flight: keep the latest coordinates in
         * pl.acc and wait for the vsync pulse instead of burning 500-1000 Hz
         * mid-frame UI rebuilds that the pacer would immediately skip. */
        const bool geometry_changed = pl.resized ||
                                      (pl.pending_scale > 0.0f && pl.pending_scale != pl.scale) ||
                                      pl.configure_needs_build;
        if (optics_window_pace_coalesce_motion(pl.frame_cb_pending, pulse_fired, woke_on_event,
                                               optics_window_input_discrete(&pl.acc),
                                               geometry_changed, host_wake_due,
                                               pl.animation_frame_requested)) {
            if (trace_pace)
                coalesced_motions++;
            continue;
        }

        bool input_active = optics_window_input_active(&pl.acc, &prev_cx, &prev_cy);

        /* --- 3. Anything to do this iteration? -------------------------
         * Fully quiesced with no wake reason: no build, no GPU, straight back
         * to poll(). A non-input event (theme change, a11y, configure/scale)
         * or a due host deadline runs one build so ui/host see the new state. */
        if (quiesced && !input_active && !pulse_fired && !woke_on_event && !host_wake_due &&
            !pl.animation_frame_requested && !pl.configure_needs_build) {
            if (pl.hints.suspended)
                continue;
            optics_window_pace_inputs idle_in = {
                .now_ns = now,
                .refresh_ns = pl.refresh_ns,
                .have_pulse_source = true,
                .time_source = OPTICS_WINDOW_TIME_COMPOSITOR,
                .has_host_content = has_host_content,
                .pulse_pending = pl.frame_cb_pending,
                .pulse_without_buffer = pl.frame_cb_pending && !pulse_from_paint,
            };
            optics_window_pace_decision idle_d = optics_window_pacer_tick(&pacer, &idle_in);
            if (trace_pace)
                wp_trace_decision(pl.pace_trace, pl.pulse_token, &idle_in, &idle_d, 0);
            quiesced = idle_d.action == OPTICS_WINDOW_PACE_QUIESCE;
            wait_ns = idle_d.wait_timeout_ns;
            if (quiesced)
                wp_cancel_pulse(&pl);
            continue;
        }

        /* --- 4. Sample the host's per-frame declarations --------------- */
        bool host_animating = pl.animation_frame_requested;
        pl.animation_frame_requested = false;

        /* Scale change (e.g. surface dragged to a HiDPI output): apply
         * the new buffer scale, resize the swapchain in device pixels,
         * and tell ui so its replay transform matches. The first frame
         * after a resize/scale must always paint (the swapchain contents
         * were discarded), so remember it for the skip decision below. */
        bool resized_this_frame = false;
        /* Only the loop's own state changes here. The surface's buffer scale,
         * viewport destination and opaque region are NOT touched: they are
         * double-buffered state the next commit applies to whatever buffer it
         * carries, and the buffer on screen (or in flight on the presenter)
         * was rendered at the old size and scale. Staging early showed that
         * buffer stretched for a frame and, with an integer scale it is not a
         * multiple of, is a fatal wl_surface `invalid_size` error. The new
         * geometry travels with the first frame rendered for it. */
        if (pl.pending_scale > 0.0f && pl.pending_scale != pl.scale) {
            pl.scale = pl.pending_scale;
            wp_cursor_rescale(&pl);
            optics_window_emit_scale(pl.scale);
            optics_window__ui_set_scale(ui, pl.scale);
            pl.resized = true;
        }
        if (pl.resized) {
            /* In decoupled presenter mode (ADR-0124), swapchain recreation belongs
             * strictly to the presentation worker thread (INV-THREAD-03). In single-thread
             * fallback, resize synchronously on the main thread. */
            if (!pl.has_presenter_thread) {
                const optics_window_surface_geometry g = wp_current_geometry(&pl);
                if (optics_gfx_surface_resize(surface, g.buffer_w, g.buffer_h) != OPTICS_GFX_OK)
                    goto fail;
            }
            pl.resized = false;
            resized_this_frame = true;
        }

        /* Bind this build to one configure before callbacks can enter a
         * nested event loop (for example, a portal dialog). */
        const optics_window_frame_configure configure = pl.configure;
        /* Consume only the state this frame observed. A nested dispatch
         * during build can request another full paint, even at this size. */
        if (resized_this_frame || pl.configure_needs_paint)
            surface_needs_paint = true;
        pl.configure_needs_paint = false;
        pl.configure_needs_build = false;
        const bool surface_forced = surface_needs_paint;
        const optics_window_surface_geometry frame_geometry = wp_current_geometry(&pl);
        /* --- 5. Simulation clock (INV-PACE-04) -------------------------
         * Time-based UI advances on the compositor's pulse timestamp when a
         * grant was delivered, not on the wall clock at build time. That is
         * what makes an eased value land where the display will actually show
         * it, instead of one frame early or late depending on how long the
         * build happened to take. */
        long long sim_ns = pulse_fired ? pulse_time : now;
        if (sim_ns <= 0)
            sim_ns = now;
        /* Fallback step for the first frame and for a pulse that did not
         * advance: one display period, so an animation started at startup is
         * not implicitly assumed to run at 60 Hz on a 120 Hz panel
         * (INV-PACE-02). */
        float dt = (float)((double)(pl.refresh_ns > 0 ? pl.refresh_ns
                                                      : OPTICS_WINDOW_PACE_DEFAULT_REFRESH_NS) *
                           1e-9);
        if (last_sim_ns > 0 && sim_ns > last_sim_ns) {
            dt = (float)((double)(sim_ns - last_sim_ns) * 1e-9);
            /* A long stall (window hidden, compositor pause) must not fast
             * -forward an animation in one jump; clamp like the old loop. */
            if (dt > 0.25f)
                dt = 0.25f;
        }
        last_sim_ns = sim_ns;

        optics_window_input in;

        optics_window_input_drain(&pl.acc, &in,
                                  (optics_gfx_point){(float)pl.width, (float)pl.height}, dt);
        wp_ime_drain(&pl, &in);
        optics_window_wayland__tablet_fill_input(&in);
        if (cfg->log_raw)
            log_raw(&in);

        const int64_t build_t0 = trace_pace ? optics_window_now_ns() : 0;
        optics_window__ui_frame(ui, &in, &pl.ui_frame);
        const int64_t build_ns = trace_pace ? (optics_window_now_ns() - build_t0) : 0;

        /* Push the live semantic tree to the accessibility bridge only when the
         * UI tree actually changed (ADR-0103). No-op when inactive. */
        if (pl.a11y_running && ui && (pl.ui_frame.damaged || resized_this_frame))
            (void)optics_window_a11y_update(ui);

        optics_window_cursor_follow(pl.ui_frame.cursor);

        /* IM: per-widget enable/disable, surrounding-text reports, and the
         * IME candidate-window rectangle (owns every text-input-v3 request;
         * see wp_ime_update). */
        wp_ime_update(&pl);

        /* --- 6. Pace ---------------------------------------------------
         * The pacer decides paint / skip / quiesce and the next budget. The
         * paint/skip precedence is unchanged from the previous loop; only the
         * schedule moved into the pacer. Note that optics_window_request_frame_skip_render
         * is the more specific promise and outranks a stale animation request,
         * while chrome damage, a resize, and the not-yet-presented latch still
         * force a real paint because they change what is on screen. */
        bool chrome_damaged = pl.ui_frame.damaged;
        /* A caret asks for a frame only when its phase flipped, and ui is
         * the single authority for that comparison (ADR-0151): it is the only
         * component that knows which phase reached the display. The host
         * never models a blink. */
        const bool caret_ticking = pl.ui_frame.caret_ticking;

        /* Include any request_animation_frame() raised inside build() so the
         * pacer never quiesces on the very frame the host asked to stay active. */
        if (pl.animation_frame_requested && pl.configure.generation == configure.generation) {
            host_animating = true;
            pl.animation_frame_requested = false;
        }

        optics_window_pace_inputs pace_in = {
            .now_ns = now,
            .pulse_time_ns = pulse_time,
            .refresh_ns = pl.refresh_ns,
            .pulse_fired = pulse_fired,
            .pulse_pending = pl.frame_cb_pending,
            .pulse_without_buffer = pl.frame_cb_pending && !pulse_from_paint,
            .have_pulse_source = true,
            .time_source = OPTICS_WINDOW_TIME_COMPOSITOR,
            .input_active = input_active,
            .host_animating = host_animating,
            .host_skip_render = pl.frame_skip_render,
            .host_static = pl.record_static,
            .has_host_content = has_host_content,
            .chrome_damaged = chrome_damaged,
            .caret_ticking = caret_ticking,
            .surface_needs_paint = surface_forced,
            .ui_animating = pl.ui_frame.animating,
        };
        /* The declarations are consumed here and must be re-issued every
         * frame, so a stale flag can never skip a frame the host wanted
         * painted. */
        pl.frame_skip_render = false;
        pl.record_static = false;

        /* Keep servicing explicit host wakes and input while hidden. Map
         * the initial buffer and honour resizes, but park animation pulses
         * until a resume configure forces a fresh presentation. */
        if (pl.hints.suspended && !surface_forced) {
            wp_cancel_pulse(&pl);
            pulse_from_paint = false;
            quiesced = true;
            continue;
        }
        optics_window_pace_decision d = optics_window_pacer_tick(&pacer, &pace_in);
        if (trace_pace)
            wp_trace_decision(pl.pace_trace, pl.pulse_token, &pace_in, &d, build_ns);
        quiesced = d.action == OPTICS_WINDOW_PACE_QUIESCE;
        wait_ns = d.wait_timeout_ns;

        /* --- 7. Act ---------------------------------------------------- */
        if (d.action == OPTICS_WINDOW_PACE_PAINT) {
            if (trace_pace) {
                wp_pace_trace_add(pl.pace_trace, (wp_pace_trace_sample){
                                                     .event = WP_PACE_TRACE_PAINT,
                                                     .now_ns = optics_window_now_ns(),
                                                     .pulse_token = pl.pulse_token,
                                                     .paint =
                                                         {
                                                             .build_ns = build_ns,
                                                             .refresh_ns = pl.refresh_ns,
                                                             .coalesced = coalesced_motions,
                                                             .callback = pulse_fired,
                                                         },
                                                 });
                coalesced_motions = 0;
            }
            surface_needs_paint = true;

            if (pl.has_presenter_thread) {
                /* Decoupled Presentation Engine (ADR-0124 & ADR-0127): hand off immutable snapshot
                 * and optional host recorded display list to dedicated presentation worker thread.
                 */
                int64_t host_record_ns;
                optics_gfx_display_list *host_list =
                    wp_record_host(cfg, pl.scale, trace_pace, &host_record_ns);

                optics_window_ui_snapshot *snapshot = nullptr;
                if (optics_window__ui_snapshot_create(ui, &snapshot) == OPTICS_GFX_OK ||
                    host_list != nullptr) {
                    const optics_window_frame_packet_desc packet = {
                        .snapshot = snapshot,
                        .host_list = host_list,
                        .width = frame_geometry.logical_w,
                        .height = frame_geometry.logical_h,
                        .scale = pl.scale,
                        .clear_color = pl.ui_frame.clear_color,
                        .has_clear = !cfg->no_clear,
                        .surface_forced = surface_forced,
                        .has_host_content = has_host_content,
                    };
                    optics_window_frame_packet *pkt =
                        optics_window_mailbox_prepare(&pl.mailbox, &packet);
                    if (pkt) {
                        pkt->host_record_ns = host_record_ns;
                        pkt->configure = configure;
                        pkt->fractional_viewport = frame_geometry.viewport;
                        /* Arm the next frame callback on the UI thread BEFORE
                         * waking the presenter so wl_callback_add_listener
                         * stays strictly on the event-loop thread, and DO NOT
                         * call wl_surface_commit here: the presenter's
                         * optics_gfx_frame_present commits buffer + damage +
                         * frame callback atomically in one compositor commit. */
                        pthread_mutex_lock(&pl.surface_mutex);
                        if (configure.generation > pl.required_paint_generation)
                            pl.required_paint_generation = configure.generation;
                        if (d.request_pulse)
                            wp_arm_paint_pulse(&pl, &pulse_from_paint);
                        /* The commit of this packet delivers whichever grant is
                         * outstanding, including one an earlier, coalesced or
                         * failed packet requested. */
                        pkt->pulse_token = pl.frame_cb_pending ? pl.pulse_token : 0;
                        pthread_mutex_unlock(&pl.surface_mutex);
                        optics_window_mailbox_publish(&pl.mailbox, pkt);
                        sem_post(&pl.present_sem);
                        /* Without a UI layer there is nothing to activate: the
                         * published host content is the whole frame. */
                        if (!ui ||
                            optics_window__ui_snapshot_activate(ui, snapshot) == OPTICS_GFX_OK) {
                            surface_needs_paint = false;
                        }
                        if (++frame_no == 1) {
                            const optics_window_surface_geometry g = wp_current_geometry(&pl);
                            fprintf(
                                stderr,
                                "first frame presented: %dx%d logical, %ux%u device (scale=%.2f)\n",
                                pl.width, pl.height, g.buffer_w, g.buffer_h, pl.scale);
                        }
                    }
                    optics_window__ui_snapshot_release(ui, snapshot);
                    if (host_list) {
                        optics_gfx_display_list_release(host_list);
                    }
                }

                continue;
            }

            /* Unified Single Surface Pass: all content (custom canvas & UI) rendered
             * atomically */

            /* Single Surface Pass (for pure UI applications or fallback) */
            optics_gfx_surface_info info;
            optics_gfx_surface_get_info(surface, &info);

            /* Clear to the current theme's body background so empty areas
             * (e.g. short content in a tall window) don't show a hard-coded
             * dark color in light mode. */
            optics_gfx_color clear = pl.ui_frame.clear_color;
            optics_gfx_color *pass_clear = cfg->no_clear ? nullptr : &clear;

            /* Damage for this frame, recorded in the surface's ledger at begin
             * (ADR-0205). A host with opaque canvas content (or a forced
             * repaint) records the full extent, because its own content is not
             * something ui can localise. */
            optics_window_frame_damage dmg = {.full = true};
            const bool clear_changed =
                !cfg->no_clear && (!has_presented_clear || clear != last_presented_clear);
            if (!surface_forced && !has_host_content && !clear_changed)
                dmg = optics_window_frame_ui_damage(ui, pl.scale, (int32_t)info.width,
                                                    (int32_t)info.height, /*force_full=*/false);

            const int64_t pt0 = trace_pace ? optics_window_now_ns() : 0;
            if (trace_pace)
                wp_pace_trace_add(pl.pace_trace,
                                  (wp_pace_trace_sample){.event = WP_PACE_TRACE_ACQUIRE,
                                                         .now_ns = pt0,
                                                         .pulse_token = pl.pulse_token});
            optics_gfx_frame *frame = nullptr;
            optics_gfx_result r = optics_window_frame_begin(surface, &dmg, &frame);
            if (trace_pace && r != OPTICS_GFX_OK) {
                const int64_t finished = optics_window_now_ns();
                wp_trace_present(pl.pace_trace, pl.pulse_token, pt0, finished, finished, finished,
                                 r, 0, (wp_present_times){});
            }
            if (r == OPTICS_GFX_ERROR_SURFACE_LOST) {
                const optics_window_surface_geometry g = wp_current_geometry(&pl);
                if (optics_gfx_surface_resize(surface, g.buffer_w, g.buffer_h) != OPTICS_GFX_OK)
                    goto fail;
                continue;
            }
            if (r == OPTICS_GFX_ERROR_INVALID_STATE && (info.width == 0 || info.height == 0))
                continue;
            /* Acquire timeout (display asleep or surface occluded): not an
             * error — no swapchain image was consumed, so skip this frame and
             * retry on the next deadline instead of exiting the loop. */
            if (r == OPTICS_GFX_ERROR_TIMEOUT)
                continue;
            if (r != OPTICS_GFX_OK)
                goto fail;

            const int64_t pt_begin = trace_pace ? optics_window_now_ns() : 0;
            if (cfg->prepare)
                cfg->prepare(frame, canvas, device, pl.scale, cfg->user);

            /* Recorded host content draws *under* ui's chrome: the display list
             * is submitted before snapshot publication so the host's document
             * surface lands first and ui's widget layer composites on top. */
            bool drew = false;
            optics_window_ui_snapshot *snapshot = nullptr;
            int64_t host_record_ns;
            optics_gfx_display_list *host_list =
                wp_record_host(cfg, pl.scale, trace_pace, &host_record_ns);

            /* The set travels to the pass as a set (ADR-0149). */
            const optics_window_pass_scope scope = optics_window_frame_pass_scope(frame);
            optics_gfx_canvas_pass_desc pass_desc = {
                .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                .frame = frame,
                .clear_color = pass_clear,
                .damage = {.rects = scope.rects, .count = scope.count},
                .clear_extent = scope.full,
            };

            if (optics_gfx_canvas_begin(canvas, &pass_desc) == OPTICS_GFX_OK) {
                if (host_list) {
                    drew = optics_gfx_canvas_submit_display_list(
                               canvas, &(optics_gfx_canvas_submit_display_list_opts){
                                           .list = host_list}) == OPTICS_GFX_OK;
                }
                if (!ui) {
                    /* Canvas-only host: the cleared pass plus whatever the host
                     * recorded is the frame. */
                    drew = true;
                } else if (optics_window__ui_snapshot_create(ui, &snapshot) == OPTICS_GFX_OK) {
                    drew = (optics_window__ui_snapshot_submit(ui, snapshot, canvas) ==
                            OPTICS_GFX_OK) ||
                           drew;
                }
                if (optics_gfx_canvas_end(canvas) != OPTICS_GFX_OK)
                    drew = false;
            }
            optics_gfx_display_list_release(host_list);

            if (!drew) {
                optics_window__ui_snapshot_release(ui, snapshot);
                goto fail;
            }
            optics_window__capture_job capture_job = {};
            optics_window__capture_arm(surface, frame, &capture_job);
            const int64_t pt_draw = trace_pace ? optics_window_now_ns() : 0;
            if (optics_gfx_frame_submit(frame) != OPTICS_GFX_OK) {
                optics_window__ui_snapshot_release(ui, snapshot);
                goto fail;
            }
            /* Arm the grant before the commit it is meant to pace: the
             * compositor only answers wl_surface.frame once the surface has
             * been committed, and gfx commits inside optics_gfx_frame_present.
             * By this point every abort path above is behind us, so a
             * subscription can never be stranded without its commit. */
            if (d.request_pulse)
                wp_arm_paint_pulse(&pl, &pulse_from_paint);
            /* Buffer, its surface geometry, and the damage the WSI derives
             * from the frame's ledger land in one commit. */
            const int64_t pt_submit = trace_pace ? optics_window_now_ns() : 0;
            wp_present_times times = {};
            r = wp_present_frame(&pl, surface, frame, frame_geometry, configure,
                                 trace_pace ? &times : nullptr);
            if (trace_pace)
                wp_trace_present(pl.pace_trace, pl.frame_cb_pending ? pl.pulse_token : 0, pt0,
                                 pt_begin, pt_draw, pt_submit, r, host_record_ns, times);
            if (r == OPTICS_GFX_OK)
                optics_window__capture_write(surface, &capture_job);
            if (r == OPTICS_GFX_ERROR_SURFACE_LOST) {
                /* No commit reached the compositor, so the grant armed above
                 * will never be answered: drop it or the loop would wait for
                 * a pulse forever. */
                wp_cancel_pulse(&pl);
                const optics_gfx_result resized = optics_gfx_surface_resize(
                    surface, frame_geometry.buffer_w, frame_geometry.buffer_h);
                if (resized != OPTICS_GFX_OK) {
                    optics_window__ui_snapshot_release(ui, snapshot);
                    goto fail;
                }
                has_presented_clear = false;
            } else if (r != OPTICS_GFX_OK) {
                optics_window__ui_snapshot_release(ui, snapshot);
                goto fail;
            } else if (drew) {
                if (ui && optics_window__ui_snapshot_activate(ui, snapshot) != OPTICS_GFX_OK) {
                    optics_window__ui_snapshot_release(ui, snapshot);
                    goto fail;
                }
                surface_needs_paint = false;
                if (!cfg->no_clear) {
                    last_presented_clear = clear;
                    has_presented_clear = true;
                } else {
                    has_presented_clear = false;
                }
            }
            optics_window__ui_snapshot_release(ui, snapshot);

            if (++frame_no == 1) {
                /* Re-read: begin may have recreated the swapchain. */
                optics_gfx_surface_get_info(surface, &info);
                fprintf(stderr, "first frame presented: %dx%d logical, %ux%u device (scale=%.2f)\n",
                        pl.width, pl.height, info.width, info.height, pl.scale);
            }
        } else {
            /* Render-less cycle (zero-render skip, static host, or quiescent
             * UI). Acknowledge a deferred same-size state/hint configure once
             * build confirmed nothing needed painting; combine with the
             * keepalive frame grant into one bufferless commit so no swapchain
             * image is acquired and no pixels are touched. */
            const bool want_pulse = d.request_pulse && !pl.frame_cb_pending;
            const bool can_ack = !d.paint_deferred && configure.generation > 0;
            if (want_pulse || can_ack) {
                if (pl.has_surface_mutex)
                    pthread_mutex_lock(&pl.surface_mutex);
                bool acked = false;
                if (can_ack && configure.generation > pl.acked_generation) {
                    if (wp_ack_compatible_locked(&pl, configure)) {
                        acked = true;
                    } else {
                        surface_needs_paint = true;
                        quiesced = false;
                        if (wait_ns <= 0)
                            wait_ns = OPTICS_WINDOW_WAKE_MIN_NS;
                    }
                }
                /* After a failed present a pending ack can only be committed
                 * with a real buffer. Do not strand a new pulse in that case. */
                if (pl.ack_pending_commit) {
                    if (want_pulse)
                        surface_needs_paint = true;
                } else if (acked || want_pulse) {
                    if (want_pulse) {
                        wp_request_pulse(&pl);
                        pulse_from_paint = false;
                    }
                    wp_commit_without_buffer(&pl);
                    wl_display_flush(pl.display);
                }
                if (pl.has_surface_mutex)
                    pthread_mutex_unlock(&pl.surface_mutex);
            }
        }
        if (d.action != OPTICS_WINDOW_PACE_PAINT)
            coalesced_motions = 0;

        /* Fully quiescent now: release the pulse subscription and let the
         * next iteration block in poll() until real input wakes it. The text
         * engine's high-water scratch from an earlier one-off huge paste can
         * also go home (ADR-0072 item 5) — cheap and null-safe; the next
         * shape reallocates what it needs. */
        if (quiesced) {
            wp_cancel_pulse(&pl);
            pulse_from_paint = false;
            optics_window__ui_quiesce(ui);
        }
    }

    rc = 0; /* success — fall through to the unified cleanup below */

    /* --- Cleanup (shared by the success path and every `goto fail`) --- */
fail:
    if (!wp_presenter_stop(&pl))
        rc = 1;

    /* Let the host release every resource created from window's borrowed
     * device before that device, the ui context, or the canvas disappears.
     * Keep the active platform published during the callback so thread-affine
     * window helpers remain valid through the host's teardown. */
    if (host_started && cfg->stop)
        cfg->stop(device, cfg->user);
    if (ui_started)
        optics_window__ui_stop(cfg->ui);

    /* Unpublish the active platform before destroying its resources. */
    wp_cursor_cleanup(&pl);
    g_active_pl = nullptr;

    /* GPU side first: let in-flight work finish before tearing down objects.
     * gfx/ui calls are guarded so an early failure (before a resource
     * existed) doesn't dereference NULL. */
    if (device)
        (void)optics_gfx_device_wait_idle(device);
    if (ui_started)
        optics_window__ui_destroy(cfg->ui);
    pl.ui = nullptr; /* after this, queued main-thread callbacks must not touch ui */
    if (pl.theme_watching)
        optics_window_theme__unwatch_backend();
    if (pl.a11y_prefs_watching)
        optics_window_a11y_prefs__unwatch_backend();
    if (pl.a11y_running) {
        optics_window_a11y_shutdown();
        pl.a11y_running = false;
        pl.a11y_fd = -1;
    }
    /* Wakeup seam teardown: unregister the kick FIRST so a detached
     * subsystem thread (async paste, theme watcher) posting late fails
     * cleanly instead of queueing a job nothing would drain; then drain
     * whatever was legitimately queued (deliveries see pl.ui == NULL and
     * no-op), and close the eventfd. */
    if (pl.wakeup_fd >= 0) {
        optics_window_platform_wakeup_set_kick(nullptr, nullptr);
        optics_window_platform_wakeup_drain();
        optics_window_fd_close_record(pl.wakeup_fd, "fd_wakeup");
        pl.wakeup_fd = -1;
    }
    /* Key-repeat timer: disarmed by the loop exit already (no key events
     * arrive anymore); just close the fd. */
    if (pl.repeat_fd >= 0) {
        optics_window_fd_close_record(pl.repeat_fd, "fd_repeat");
        pl.repeat_fd = -1;
    }
    if (canvas)
        optics_gfx_canvas_release(canvas);
    if (surface)
        optics_gfx_surface_release(surface);
    if (device)
        optics_gfx_device_release(device);

    wp_disconnect(&pl);

    /* Process-scope drain point (ADR-0129). Every fd and protocol object
     * this backend minted has been through the wrappers by now, so this
     * report is where an fd or wl_* leak becomes a named row instead of a
     * prose comment about "or it leaks". Emitted last: the device is already
     * gone, and the process ledger is the only ledger that survives it. */
    optics_gfx_observe_report_emit_process();
    wp_pace_trace_dump(trace_path, pl.pace_trace, present_trace, pl.presentation_clock_id);
    if (trace_fd >= 0)
        close(trace_fd);
    free(present_trace);
    free(pl.pace_trace);
    return rc;
}
