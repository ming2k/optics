/* win32/run.c — native Win32 window + gfx + optics_window_input.
 *
 * The Windows backend for window, mirroring wayland/run.c's structure and
 * behaviour: one overlapped window, a MsgWaitForMultipleObjectsEx + PeekMessage
 * pump that carries the same frame-pacing state machine (active ~60 Hz after
 * input, ~4 Hz idle while a caret blinks, fully event-driven when static),
 * IMM32 for IME, CF_UNICODETEXT for the clipboard, and
 * optics_gfx_surface_native_desc (OPTICS_GFX_NATIVE_SURFACE_WIN32) to hand gfx
 * core the native HINSTANCE/HWND (ADR-0212). Pointer and keyboard events are
 * folded into one optics_window_input per frame (ADR-0029).
 *
 * Built and tested on native Windows CI (MSYS2 UCRT64); parts that still
 * need manual on-hardware validation:
 *   - IMM32 composition/candidate behaviour against real IMEs (MS Pinyin,
 *     Japanese IME, Korean IME): GCS_CURSORPOS units, ATTR target-clause
 *     runs, candidate-window placement via CFS_POINT / CFS_CANDIDATEPOS.
 *   - PerMonitorV2 DPI transitions (WM_DPICHANGED ordering vs WM_SIZE,
 *     drag across mixed-DPI monitors, non-integer scales like 150 %).
 *   - Smooth-wheel (high-resolution) mouse deltas: the steps/pixels split
 *     documented in on_mouse_wheel.
 *   - Fullscreen style/placement restore, and DWM interactions of
 *     vsync=false (MAILBOX) present on a borderless-ish swapchain.
 */

#include "win32/internal.h"

/* optics_window_set_cursor / optics_window_* are public, context-free APIs; they reach
 * the active app's platform through this single static pointer. Set at the
 * top of optics_window_run_win32, cleared before teardown. Documented as
 * thread-affine: callers must drive them from the optics_window_run thread. */
static w32_platform *g_active_pl = nullptr;

w32_platform *w32_active_platform(void) {
    return g_active_pl;
}

/* Theme watcher callback: invoked on the window main thread (from the WndProc
 * via win32/theme.c's notify hook) when the system colour scheme flips. */
static void w32_on_color_scheme_changed(optics_window_color_scheme scheme, void *user) {
    w32_platform *pl = user;
    if (!pl || !pl->ui)
        return;
    optics_window__ui_set_color_scheme(pl->ui, scheme);
    pl->animation_frame_requested = true;
}

/* Accessibility-preference watcher callback (ADR-0075): delivered from the
 * WndProc's WM_SETTINGCHANGE via win32/a11y_prefs.c's notify hook — already
 * on the window main thread. Applies the OS accessibility preferences to
 * ui directly (ui is headless and cannot see them itself). */
static void w32_on_a11y_prefs(const optics_window_a11y_prefs *prefs, void *user) {
    w32_platform *pl = user;
    if (!pl || !pl->ui)
        return;
    optics_window__ui_set_a11y_prefs(pl->ui, prefs);
    /* Force a frame so the new preferences reach the screen even while the
     * loop is idle-parked. */
    pl->animation_frame_requested = true;
}

/* UTF-8 -> freshly allocated NUL-terminated WCHAR (NULL on failure).
 * Caller frees with free(). */
static WCHAR *w32_wide_from_utf8(const char *utf8) {
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (n <= 0)
        return nullptr;
    WCHAR *w = malloc((size_t)n * sizeof *w);
    if (!w)
        return nullptr;
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, w, n);
    return w;
}

/* ------------------------------------------------------------------ */
/*  Clipboard (CF_UNICODETEXT) — bridges optics_ui_clipboard to Win32        */
/* ------------------------------------------------------------------ */

/* optics_ui_clipboard.set_text — publish `utf8` as the system clipboard text. */
static void clip_set_text(const char *utf8, size_t len, void *user) {
    w32_platform *pl = user;
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8, (int)len, nullptr, 0);
    if (wlen <= 0)
        return;
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, ((SIZE_T)wlen + 1) * sizeof(WCHAR));
    if (!hg)
        return;
    WCHAR *dst = GlobalLock(hg);
    if (!dst) {
        GlobalFree(hg);
        return;
    }
    MultiByteToWideChar(CP_UTF8, 0, utf8, (int)len, dst, wlen);
    dst[wlen] = L'\0';
    GlobalUnlock(hg);

    if (!OpenClipboard(pl->hwnd)) {
        GlobalFree(hg);
        return;
    }
    EmptyClipboard();
    /* On success the system owns the handle; on failure we still do. */
    if (!SetClipboardData(CF_UNICODETEXT, hg))
        GlobalFree(hg);
    CloseClipboard();
}

/* optics_ui_clipboard.request_text — the ui contract is asynchronous: the
 * answer must arrive later via optics_ui_paste, not synchronously inside the
 * request (Wayland's offer/read round-trip has the same shape). We read the
 * clipboard eagerly, then PostMessage the payload to ourselves; the pump
 * delivers it through optics_ui_paste on the next loop iteration, outside any
 * optics_ui_begin/end pair. */
static void clip_request_text(void *user) {
    w32_platform *pl = user;
    char *utf8 = nullptr;
    if (OpenClipboard(pl->hwnd)) {
        HANDLE h = GetClipboardData(CF_UNICODETEXT);
        if (h) {
            const WCHAR *w = GlobalLock(h);
            if (w) {
                int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
                if (n > 1) { /* > 1: ignore the empty string */
                    utf8 = malloc((size_t)n);
                    if (utf8)
                        WideCharToMultiByte(CP_UTF8, 0, w, -1, utf8, n, nullptr, nullptr);
                }
                GlobalUnlock(h);
            }
        }
        CloseClipboard();
    }
    if (utf8 && !PostMessageW(pl->hwnd, WM_WINDOW_PASTE_DELIVER, 0, (LPARAM)utf8))
        free(utf8);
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
    if (in->scroll_x != 0.0f || in->scroll_y != 0.0f)
        fprintf(stderr, "[raw] scroll dx=%.2f dy=%.2f\n", in->scroll_x, in->scroll_y);
    if (in->scroll_pixels_x != 0.0f || in->scroll_pixels_y != 0.0f)
        fprintf(stderr, "[raw] scroll pixels dx=%.2f dy=%.2f\n", in->scroll_pixels_x,
                in->scroll_pixels_y);
    for (uint32_t k = 0; k < in->key_count; k++)
        fprintf(stderr, "[raw] key %d %s%s\n", in->keys[k].key,
                in->keys[k].pressed ? "down" : "up  ", in->keys[k].repeat ? " (repeat)" : "");
}

/* ------------------------------------------------------------------ */
/*  Message pump + frame pacing                                        */
/* ------------------------------------------------------------------ */

/* Kick for the cross-thread wakeup seam (platform_wakeup.h): callable from
 * any thread, never blocks, and wakes a loop blocked in pump_events.
 * PostThreadMessage is thread-safe by design; coalescing in the queue is
 * fine because the drain empties the whole callback queue. */
static void w32_wakeup_kick(void *user) {
    w32_platform *pl = user;
    PostThreadMessageW(pl->loop_thread_id, WM_WINDOW_WAKEUP, 0, 0);
}

/* Block (up to timeout_ms) for thread/window messages, then drain the queue.
 * This is the Win32 form of wayland/display.c's wp_pump_events: MsgWaitForMultipleObjectsEx
 * plays poll(2), PeekMessage(PM_REMOVE) plays wl_display_dispatch_pending.
 * Returns true when any message was dispatched (an event wake, as opposed to
 * a deadline expiry), so the frame loop can tell the two apart. */
static bool pump_events(w32_platform *pl, DWORD timeout_ms) {
    (void)MsgWaitForMultipleObjectsEx(0, nullptr, timeout_ms, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    bool any = false;
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        any = true;
        if (msg.message == WM_QUIT) {
            pl->running = false;
            break;
        }
        /* Cross-thread wakeup: a subsystem posted a callback from its own
         * thread. Thread messages have no HWND and must not go through
         * DispatchMessage — drain the queue here, on the loop thread. */
        if (msg.message == WM_WINDOW_WAKEUP && msg.hwnd == nullptr) {
            optics_window_platform_wakeup_drain();
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return any;
}

/* Query display refresh rate via DWM composition timing and Win32 Monitor APIs (ADR-0122). */
int64_t w32_query_refresh_ns(HWND hwnd) {
    if (hwnd) {
        DWM_TIMING_INFO timing = {.cbSize = sizeof(DWM_TIMING_INFO)};
        if (SUCCEEDED(DwmGetCompositionTimingInfo(hwnd, &timing)) &&
            timing.rateRefresh.uiDenominator > 0 && timing.rateRefresh.uiNumerator > 0) {
            return (int64_t)(1000000000ULL * (uint64_t)timing.rateRefresh.uiDenominator /
                             (uint64_t)timing.rateRefresh.uiNumerator);
        }
        HMONITOR hmon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFOEXW mi = {.cbSize = sizeof(mi)};
        if (GetMonitorInfoW(hmon, (LPMONITORINFO)&mi)) {
            DEVMODEW dm = {.dmSize = sizeof(dm)};
            if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) &&
                dm.dmDisplayFrequency > 1)
                return 1000000000LL / (int64_t)dm.dmDisplayFrequency;
        }
    }
    DEVMODEW dm = {.dmSize = sizeof(dm)};
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1)
        return 1000000000LL / (int64_t)dm.dmDisplayFrequency;
    return OPTICS_WINDOW_PACE_DEFAULT_REFRESH_NS;
}

/* ------------------------------------------------------------------ */
/*  Run                                                                */
/* ------------------------------------------------------------------ */

static int w32_start_drag(const char *text, size_t len, uint32_t actions, void *user) {
    (void)user;
    optics_window_dnd_source src = {
        .actions = actions,
        .static_text = text,
        .static_text_len = len,
    };
    return optics_window_dnd_start(&src);
}

int optics_window_run_win32(const optics_window_opts *cfg) {
    /* All resources declared up front and NULL/VK_NULL_HANDLE-initialized so
     * a single `fail:` cleanup block can run on every exit path (error or
     * success) without referencing out-of-scope or indeterminate pointers. */
    optics_gfx_device *device = nullptr;
    optics_gfx_surface *surface = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    const optics_window_ui_host *ui = nullptr; /* set once the UI host started */
    bool ui_started = false;
    bool host_started = false;
    int rc = 1; /* pessimistic; set to 0 only on success */

    w32_platform pl = {
        .running = true,
        .width = cfg->width > 0 ? cfg->width : 960,
        .height = cfg->height > 0 ? cfg->height : 720,
        .scale = 1.0f,
        .pending_scale = 1.0f,
        .acc = {.cx = -100000.0, .cy = -100000.0}, /* outside until first move */
    };

    /* Publish `pl` as the active app instance so the context-free
     * optics_window_set_cursor() / optics_window_*() can reach it. Cleared on the way
     * out (success or fail). */
    g_active_pl = &pl;
    w32_cursor_begin();

    OleInitialize(nullptr);

    w32_drop_target_impl drop_target = w32_drop_target(&pl);

    /* Per-monitor DPI awareness must be opted into before any window exists
     * (a process manifest would be stronger still, but window is a library and
     * cannot ship one for the host). Failure on pre-1607 Windows is ignored:
     * the app simply stays system-DPI-scaled by DWM. */
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    pl.hinstance = GetModuleHandleW(nullptr);
    pl.loop_thread_id = GetCurrentThreadId();

    /* Cross-thread wakeup seam: the kick posts WM_WINDOW_WAKEUP to this
     * thread's message queue; pump_events drains the callback queue when it
     * retrieves one. Registered before any subsystem can post. */
    optics_window_platform_wakeup_set_kick(w32_wakeup_kick, &pl);

    /* --- Window class + window ------------------------------------- */
    WNDCLASSEXW wc = {
        .cbSize = sizeof wc,
        .style = CS_HREDRAW | CS_VREDRAW,
        .lpfnWndProc = w32_wnd_proc,
        .hInstance = pl.hinstance,
        .hCursor = LoadCursorW(nullptr, IDC_ARROW),
        .hbrBackground = nullptr, /* no GDI background: WM_ERASEBKGND returns 1 */
        .lpszClassName = OPTICS_WINDOW_WNDCLASS_NAME,
    };
    (void)RegisterClassExW(&wc); /* ERROR_CLASS_ALREADY_EXISTS is fine */

    /* Initial scale: the system DPI (primary display). If the window lands
     * on a different-DPI monitor it is corrected right after creation. */
    UINT sys_dpi = GetDpiForSystem();
    if (sys_dpi == 0)
        sys_dpi = 96;
    pl.scale = pl.pending_scale = (float)sys_dpi / 96.0f;

    const DWORD style = WS_OVERLAPPEDWINDOW;
    const DWORD exstyle = WS_EX_APPWINDOW; /* guarantee a taskbar button */
    RECT want = {0, 0, (LONG)lroundf((float)pl.width * pl.scale),
                 (LONG)lroundf((float)pl.height * pl.scale)};
    AdjustWindowRectExForDpi(&want, style, FALSE, exstyle, sys_dpi);

    WCHAR *title_w = w32_wide_from_utf8(cfg->title ? cfg->title : "window");
    pl.hwnd = CreateWindowExW(exstyle, OPTICS_WINDOW_WNDCLASS_NAME, title_w ? title_w : L"window",
                              style, CW_USEDEFAULT, CW_USEDEFAULT, want.right - want.left,
                              want.bottom - want.top, nullptr, nullptr, pl.hinstance, &pl);
    free(title_w);
    if (!pl.hwnd) {
        fprintf(stderr, "CreateWindowExW failed (%lu)\n", GetLastError());
        goto fail;
    }

    RegisterDragDrop(pl.hwnd, (IDropTarget *)&drop_target);

    /* The window may have been created on a monitor whose DPI differs from
     * the system DPI: re-derive the scale and resize the window so the
     * client area keeps the host-requested logical size. */
    UINT wnd_dpi = GetDpiForWindow(pl.hwnd);
    if (wnd_dpi == 0)
        wnd_dpi = sys_dpi;
    pl.scale = pl.pending_scale = (float)wnd_dpi / 96.0f;
    if (wnd_dpi != sys_dpi) {
        RECT r = {0, 0, (LONG)lroundf((float)pl.width * pl.scale),
                  (LONG)lroundf((float)pl.height * pl.scale)};
        AdjustWindowRectExForDpi(&r, style, FALSE, exstyle, wnd_dpi);
        SetWindowPos(pl.hwnd, nullptr, 0, 0, r.right - r.left, r.bottom - r.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    /* --- Native gfx device (Win32 presentation) -------------------- */
    optics_gfx_device_desc ddesc = {
        .type = OPTICS_GFX_TYPE_DEVICE_DESC,
        .log = optics_gfx_console_logger,
        .validation = OPTICS_GFX_VALIDATION_AUTO,
        .frames_in_flight = 2,
        .presentation = OPTICS_GFX_NATIVE_SURFACE_WIN32,
    };
    if (optics_gfx_device_create(&ddesc, &device) != OPTICS_GFX_OK) {
        fprintf(stderr, "optics_gfx_device_create failed\n");
        goto fail;
    }

    /* --- Native surface + gfx surface/canvas ----------------------- */
    /* Swapchain is sized in *device* pixels — logical × scale — while
     * layout and optics_window_input stay in logical units. */
    optics_gfx_surface_native_desc native_desc = {
        .type = OPTICS_GFX_TYPE_SURFACE_NATIVE_DESC,
        .kind = OPTICS_GFX_NATIVE_SURFACE_WIN32,
        .handle_a = pl.hinstance,
        .handle_b = pl.hwnd,
    };
    optics_gfx_surface_desc sdesc = {
        .type = OPTICS_GFX_TYPE_SURFACE_DESC,
        .next = &native_desc,
        .width = (uint32_t)lroundf((float)pl.width * pl.scale),
        .height = (uint32_t)lroundf((float)pl.height * pl.scale),
        /* Non-blocking present: a FIFO/vsync present blocks the main
         * thread until the compositor releases an image, freezing input
         * handling and time-based UI between frames; the frame loop
         * paces itself instead (see below). */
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
                                     .services = {.clipboard_set_text = clip_set_text,
                                                  .clipboard_request_text = clip_request_text,
                                                  .start_drag = w32_start_drag,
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

    w32_present_context pctx = {
        .pl = &pl,
        .surface = surface,
        .canvas = canvas,
        .cfg = cfg,
    };

    /* Decoupled Presentation Engine (ADR-0124): launch the dedicated
     * presentation worker thread for every host that does not need a
     * main-thread prepare pass. Recorded host content travels through the
     * mailbox as an immutable display list. */
    if (!cfg->prepare) {
        optics_window_mailbox_init(&pl.mailbox, cfg->ui);
        pl.present_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (pl.present_event) {
            atomic_init(&pl.presenter_running, true);
            pl.present_thread =
                CreateThread(nullptr, 0, win32_presenter_thread_main, &pctx, 0, nullptr);
            if (pl.present_thread) {
                pl.has_presenter_thread = true;
            } else {
                CloseHandle(pl.present_event);
                pl.present_event = nullptr;
                optics_window_mailbox_destroy(&pl.mailbox);
            }
        } else {
            optics_window_mailbox_destroy(&pl.mailbox);
        }
    }

    ShowWindow(pl.hwnd, SW_SHOW);

    /* --- Frame loop --------------------------------------------------
     * Presentation is paced by the display pacer (display_pacer.h, ADR-0122),
     * not by ad-hoc client timer arithmetic.
     *
     * The surface presents non-blocking (Mailbox / Immediate) so acquiring an
     * image never freezes input handling. The cadence state machine
     * (optics_window_pacer) owns the whole decision: paint, skip, or quiesce — plus
     * the poll budget:
     *
     *   - The display refresh rate is queried dynamically from Windows GDI /
     *     EnumDisplaySettings (w32_query_refresh_ns), unlocking 120/144/240 Hz
     *     displays rather than clamping to 60 Hz (INV-PACE-02).
     *   - Zero-render skips (optics_window_request_frame_skip_render) advance the
     *     scheduling baseline cleanly, eliminating the 100% CPU spin bug
     *     (INV-PACE-03).
     *   - Time-based UI advances on the simulation clock rather than render
     *     timestamps (INV-PACE-04).
     *
     * A ui-only host reaches full quiescence (quiesced = true, blocking in
     * pump_events with INFINITE); a host with cfg->record keeps the low idle
     * tick alive so its cfg->build can observe state changes. */
    optics_window_pacer pacer;
    optics_window_pacer_init(&pacer);
    pl.refresh_ns = w32_query_refresh_ns(pl.hwnd);
    optics_window_pacer_set_refresh(&pacer, pl.refresh_ns);

    int frame_no = 0;
    /* Sticky until a frame containing the latest ui build is actually
     * presented (see wayland/run.c for the acquire-timeout rationale). */
    bool surface_needs_paint = true;
    bool has_presented_clear = false;
    optics_gfx_color last_presented_clear = {};
    bool quiesced = false;
    long long wait_ns = 0;
    long long last_sim_ns = 0;
    double prev_cx = pl.acc.cx, prev_cy = pl.acc.cy;
    const bool has_host_content = (cfg->prepare != nullptr || cfg->record != nullptr);

    pl.ui = ui;

    /* Live colour-scheme watching: only when not forcing dark. On Win32 the
     * change signal (WM_SETTINGCHANGE) already arrives on this thread, so
     * the watcher is registration-only (win32/theme.c); the callback flips
     * the ui theme in place and the next frame renders the new palette.
     * The backend registers on its reserved internal slot
     * (theme_watch_internal.h), never the host's public watch slot. */
    pl.theme_watching = false;
    if (!cfg->dark)
        pl.theme_watching =
            (optics_window_theme__watch_backend(w32_on_color_scheme_changed, &pl) == 0);

    /* Accessibility preferences (ADR-0075): apply the OS's reduced-motion /
     * high-contrast / text-scale preferences to ui at startup, then watch
     * via WM_SETTINGCHANGE (backend slot, a11y_prefs_internal.h). Applied
     * unconditionally — accessibility is not opt-in. */
    {
        optics_window_a11y_prefs prefs = optics_window_a11y_prefs_query();
        optics_window__ui_set_a11y_prefs(ui, &prefs);
    }
    pl.a11y_prefs_watching = (optics_window_a11y_prefs__watch_backend(w32_on_a11y_prefs, &pl) == 0);

    /* Accessibility: the Win32 build links a11y_stub.c today, so all three
     * calls are inert no-ops (optics_window_a11y_init reports the bridge unavailable
     * and a11y_running stays false). The call sites deliberately mirror
     * cocoa/run.m so a future UI Automation bridge plugs in behind the same
     * public seam without backend changes. */
    pl.a11y_running = (optics_window_a11y_init() == 0);

    while (pl.running) {
        /* While minimised there is no valid render target (a zero-size
         * swapchain is invalid): sleep until a message (restore/close)
         * wakes us. WM_SIZE clears the flag and marks the resize. */
        if (pl.minimized) {
            (void)pump_events(&pl, INFINITE);
            continue;
        }

        /* Sleep (inside MsgWaitForMultipleObjectsEx) until the next frame
         * deadline, or wake immediately on incoming messages. The poll budget
         * is governed by optics_window_pacer (ADR-0122) and is `>= 1 ns` whenever
         * active, preventing busy polling. */
        const DWORD POLL_CAP_MS = 200;
        DWORD timeout_ms;
        if (quiesced)
            timeout_ms = INFINITE;
        else if (wait_ns <= 0)
            timeout_ms = 0;
        else {
            long long ms = wait_ns / 1000000LL;
            if (ms < 1)
                ms = 1;
            if (ms > POLL_CAP_MS)
                ms = POLL_CAP_MS;
            timeout_ms = (DWORD)ms;
        }
        if (pl.wake_deadline_ns > 0) {
            const int64_t wait_ns = timeout_ms == INFINITE ? -1 : (int64_t)timeout_ms * 1000000LL;
            const int64_t clamped_ms = optics_window_wake_ns_to_ms_ceil(
                optics_window_wake_clamp(pl.wake_deadline_ns, optics_window_now_ns(), wait_ns));
            timeout_ms = clamped_ms < 0 ? INFINITE : (DWORD)clamped_ms;
        }
        bool woke_on_event = pump_events(&pl, timeout_ms);

        long long now = optics_window_now_ns();
        const bool host_wake_due = optics_window_wake_take_due(&pl.wake_deadline_ns, now);
        bool input_active = optics_window_input_active(&pl.acc, &prev_cx, &prev_cy);

        /* Quiescent fast-path: when completely idle with no pending events or
         * input, evaluate idle pacer tick and sleep until external message. */
        if (quiesced && !input_active && !woke_on_event && !host_wake_due &&
            !pl.animation_frame_requested) {
            optics_window_pace_inputs idle_in = {
                .now_ns = now,
                .refresh_ns = pl.refresh_ns,
                .have_pulse_source = false,
                .time_source = OPTICS_WINDOW_TIME_WALL,
                .has_host_content = has_host_content,
            };
            optics_window_pace_decision idle_d = optics_window_pacer_tick(&pacer, &idle_in);
            quiesced = (idle_d.action == OPTICS_WINDOW_PACE_QUIESCE);
            wait_ns = idle_d.wait_timeout_ns;
            continue;
        }

        bool host_animating = pl.animation_frame_requested;
        pl.animation_frame_requested = false;

        /* DPI change (window dragged to a mixed-DPI monitor): apply the new
         * scale, resize the swapchain in device pixels, and tell ui so its
         * replay transform matches. The first frame after a resize/scale must
         * always paint (the swapchain contents were discarded). */
        bool resized_this_frame = false;
        if (pl.pending_scale > 0.0f && fabsf(pl.pending_scale - pl.scale) > 0.0001f) {
            pl.scale = pl.pending_scale;
            w32_apply_cursor(optics_window_cursor_current());
            optics_window_emit_scale(pl.scale);
            optics_window__ui_set_scale(ui, pl.scale);
            pl.resized = true;
        }
        if (pl.resized) {
            if (!pl.has_presenter_thread) {
                (void)optics_gfx_surface_resize(surface,
                                                (uint32_t)lroundf((float)pl.width * pl.scale),
                                                (uint32_t)lroundf((float)pl.height * pl.scale));
            }
            pl.resized = false;
            resized_this_frame = true;
        }

        /* Simulation clock (INV-PACE-04): evaluate animation and physics on
         * predictable display refresh intervals rather than execution noise. */
        long long sim_ns = now;
        float dt = (float)((double)(pl.refresh_ns > 0 ? pl.refresh_ns
                                                      : OPTICS_WINDOW_PACE_DEFAULT_REFRESH_NS) *
                           1e-9);
        if (last_sim_ns > 0 && sim_ns > last_sim_ns) {
            dt = (float)((double)(sim_ns - last_sim_ns) * 1e-9);
            if (dt > 0.25f)
                dt = 0.25f;
        }
        last_sim_ns = sim_ns;

        optics_window_input in;
        optics_window_input_drain(&pl.acc, &in,
                                  (optics_gfx_point){(float)pl.width, (float)pl.height}, dt);
        if (cfg->log_raw)
            log_raw(&in);

        optics_window__ui_frame(ui, &in, &pl.ui_frame);

        /* Push the live semantic tree to the UI Automation bridge only when
         * the UI tree actually changed (ADR-0103). */
        if (pl.a11y_running && ui && (pl.ui_frame.damaged || resized_this_frame))
            (void)optics_window_a11y_update(ui);

        /* Keep the IME composition/candidate windows glued to the caret
         * while a composition is active (the caret moves as text commits). */
        if (pl.ime_composing)
            w32_ime_update_position(&pl);

        optics_window_cursor_follow(pl.ui_frame.cursor);

        /* A WM_PAINT since the last frame (restore, DWM composition change):
         * the swapchain contents may be stale even when ui sees no damage,
         * so latch a repaint like a resize would. */
        if (pl.force_paint) {
            pl.force_paint = false;
            surface_needs_paint = true;
        }

        /* Cadence evaluation via optics_window_pacer (ADR-0122). */
        bool chrome_damaged = pl.ui_frame.damaged;
        bool surface_forced = resized_this_frame || surface_needs_paint;

        /* Include any request_animation_frame() raised inside build() so the
         * pacer never quiesces on the very frame the host asked to stay active. */
        if (pl.animation_frame_requested) {
            host_animating = true;
            pl.animation_frame_requested = false;
        }

        optics_window_pace_inputs pace_in = {
            .now_ns = now,
            .refresh_ns = pl.refresh_ns,
            .have_pulse_source = false,
            .time_source = OPTICS_WINDOW_TIME_WALL,
            .input_active = input_active,
            .host_animating = host_animating,
            .host_skip_render = pl.frame_skip_render,
            .host_static = pl.record_static,
            .has_host_content = has_host_content,
            .chrome_damaged = chrome_damaged,
            .caret_ticking = pl.ui_frame.caret_ticking,
            .surface_needs_paint = surface_forced,
            .ui_animating = pl.ui_frame.animating,
        };
        pl.frame_skip_render = false;
        pl.record_static = false;

        optics_window_pace_decision d = optics_window_pacer_tick(&pacer, &pace_in);
        quiesced = (d.action == OPTICS_WINDOW_PACE_QUIESCE);
        wait_ns = d.wait_timeout_ns;

        if (d.action == OPTICS_WINDOW_PACE_PAINT) {
            surface_needs_paint = true;

            if (pl.has_presenter_thread) {
                /* Decoupled Presentation Engine (ADR-0124 & ADR-0127): hand off immutable snapshot
                 * and optional host recorded display list to dedicated presentation worker thread.
                 */
                optics_gfx_display_list *host_list =
                    optics_window_record_host_canvas(cfg, pl.scale);

                optics_window_ui_snapshot *snapshot = nullptr;
                if (optics_window__ui_snapshot_create(ui, &snapshot) == OPTICS_GFX_OK ||
                    host_list != nullptr) {
                    const optics_window_frame_packet_desc packet = {
                        .snapshot = snapshot,
                        .host_list = host_list,
                        .width = pl.width,
                        .height = pl.height,
                        .scale = pl.scale,
                        .clear_color = pl.ui_frame.clear_color,
                        .has_clear = !cfg->no_clear,
                        .surface_forced = surface_forced,
                        .has_host_content = has_host_content,
                    };
                    optics_window_frame_packet *pkt =
                        optics_window_mailbox_prepare(&pl.mailbox, &packet);
                    if (pkt) {
                        optics_window_mailbox_publish(&pl.mailbox, pkt);
                        SetEvent(pl.present_event);
                        /* Without a UI layer there is nothing to activate: the
                         * published host content is the whole frame. */
                        if (!ui ||
                            optics_window__ui_snapshot_activate(ui, snapshot) == OPTICS_GFX_OK) {
                            surface_needs_paint = false;
                        }
                        if (++frame_no == 1) {
                            fprintf(
                                stderr,
                                "first frame presented: %dx%d logical, %ux%u device (scale=%.2f)\n",
                                pl.width, pl.height, (uint32_t)lroundf((float)pl.width * pl.scale),
                                (uint32_t)lroundf((float)pl.height * pl.scale), pl.scale);
                        }
                    }
                    optics_window__ui_snapshot_release(ui, snapshot);
                    if (host_list) {
                        optics_gfx_display_list_release(host_list);
                    }
                }
                continue;
            }

            optics_gfx_surface_info info;
            optics_gfx_surface_get_info(surface, &info);

            /* Clear to the current theme's body background. */
            optics_gfx_color clear = pl.ui_frame.clear_color;
            optics_gfx_color *pass_clear = cfg->no_clear ? nullptr : &clear;

            /* Damage for this frame, recorded in the surface's ledger at begin
             * (ADR-0205). A host with opaque canvas content (or a forced
             * repaint) records the full extent — its own content is not
             * something ui can localise. */
            optics_window_frame_damage dmg = {.full = true};
            const bool clear_changed =
                !cfg->no_clear && (!has_presented_clear || clear != last_presented_clear);
            if (!surface_forced && !has_host_content && !clear_changed)
                dmg = optics_window_frame_ui_damage(ui, pl.scale, (int32_t)info.width,
                                                    (int32_t)info.height,
                                                    /*force_full=*/false);

            optics_gfx_frame *frame = nullptr;
            optics_gfx_result r = optics_window_frame_begin(surface, &dmg, &frame);
            if (r == OPTICS_GFX_ERROR_SURFACE_LOST) {
                (void)optics_gfx_surface_resize(surface,
                                                (uint32_t)lroundf((float)pl.width * pl.scale),
                                                (uint32_t)lroundf((float)pl.height * pl.scale));
                continue;
            }
            if (r == OPTICS_GFX_ERROR_INVALID_STATE)
                continue;
            /* Acquire timeout (display asleep or window occluded): not an
             * error — no swapchain image was consumed, so skip this frame and
             * retry on the next deadline instead of exiting the loop. */
            if (r == OPTICS_GFX_ERROR_TIMEOUT)
                continue;
            if (r != OPTICS_GFX_OK)
                break;

            if (cfg->prepare)
                cfg->prepare(frame, canvas, device, pl.scale, cfg->user);

            /* Recorded host content draws *under* ui's chrome. */
            bool drew = false;
            optics_window_ui_snapshot *snapshot = nullptr;
            optics_gfx_display_list *host_list = optics_window_record_host_canvas(cfg, pl.scale);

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
            if (optics_gfx_frame_submit(frame) != OPTICS_GFX_OK) {
                optics_window__ui_snapshot_release(ui, snapshot);
                goto fail;
            }
            r = optics_gfx_frame_present(frame);
            if (r == OPTICS_GFX_ERROR_SURFACE_LOST) {
                (void)optics_gfx_surface_resize(surface,
                                                (uint32_t)lroundf((float)pl.width * pl.scale),
                                                (uint32_t)lroundf((float)pl.height * pl.scale));
                has_presented_clear = false;
            } else if (r != OPTICS_GFX_OK) {
                optics_window__ui_snapshot_release(ui, snapshot);
                goto fail;
            } else if (drew) {
                optics_window__capture_write(surface, &capture_job);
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
                        pl.width, pl.height, info.width, info.height, (double)pl.scale);
            }
        }

        if (quiesced) {
            optics_window__ui_quiesce(ui);
        }
    }

    rc = 0; /* success — fall through to the unified cleanup below */

    /* --- Cleanup (shared by the success path and every `goto fail`) --- */
fail:
    /* Let the host release every resource created from window's borrowed
     * device before that device, the ui context, or the canvas disappears.
     * Keep the active platform published during the callback so thread-affine
     * window helpers remain valid through the host's teardown. */
    if (host_started && cfg->stop)
        cfg->stop(device, cfg->user);
    if (ui_started)
        optics_window__ui_stop(cfg->ui);

    /* Stop publishing this w32_platform to the context-free APIs — any host
     * call after this returns is a no-op rather than a use-after-free. */
    if (pl.cursor_inside && optics_window_cursor_current().shape == OPTICS_WINDOW_CURSOR_HIDDEN)
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
    optics_window_cursor_end();
    g_active_pl = nullptr;

    /* Stop decoupled presenter thread before teardown (ADR-0124, INV-THREAD-04) */
    if (pl.has_presenter_thread) {
        atomic_store_explicit(&pl.presenter_running, false, memory_order_release);
        SetEvent(pl.present_event);
        WaitForSingleObject(pl.present_thread, INFINITE);
        CloseHandle(pl.present_thread);
        CloseHandle(pl.present_event);
        optics_window_mailbox_destroy(&pl.mailbox);
        pl.has_presenter_thread = false;
    }

    /* GPU side first: let in-flight work finish before tearing down objects. */
    if (device)
        (void)optics_gfx_device_wait_idle(device);
    if (ui_started)
        optics_window__ui_destroy(cfg->ui);
    pl.ui = nullptr; /* after this, queued main-thread callbacks must not touch ui */
    /* The Win32 theme watcher holds no thread or handle; unwatch just drops
     * the backend's internal registration (the host's public watch, if any,
     * is untouched). */
    if (pl.theme_watching)
        optics_window_theme__unwatch_backend();
    if (pl.a11y_prefs_watching)
        optics_window_a11y_prefs__unwatch_backend();
    /* Inert with a11y_stub.c; mirrors cocoa/run.m. */
    if (pl.a11y_running)
        optics_window_a11y_shutdown();
    /* Wakeup seam teardown: nothing can post after the unregistrations
     * above (Win32 has no watcher thread), except detached subsystem
     * threads — unregister the kick first so late posts fail cleanly, then
     * drain whatever was legitimately queued. */
    optics_window_platform_wakeup_set_kick(nullptr, nullptr);
    optics_window_platform_wakeup_drain();
    if (canvas)
        optics_gfx_canvas_release(canvas);
    if (surface)
        optics_gfx_surface_release(surface);
    if (device)
        optics_gfx_device_release(device);
    if (pl.hwnd) {
        RevokeDragDrop(pl.hwnd);
        DestroyWindow(pl.hwnd);
    }
    OleUninitialize();
    return rc;
}
