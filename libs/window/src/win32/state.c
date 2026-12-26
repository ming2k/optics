/* Win32 thread-affine window control and scheduling. */
#include "win32/internal.h"

/* Internal seam for win32/file_dialog.c: the common file dialogs take an
 * owner HWND so they stay modal to the app window. Not a public symbol. */
HWND optics_window_win32__dialog_owner(void) {
    return w32_active_platform() ? w32_active_platform()->hwnd : nullptr;
}

void optics_window_request_animation_frame_win32(void) {
    w32_platform *pl = w32_active_platform();
    if (pl)
        pl->animation_frame_requested = true;
}

void optics_window_schedule_wake_ms_win32(uint32_t delay_ms) {
    w32_platform *pl = w32_active_platform();
    if (!pl)
        return;
    pl->wake_deadline_ns =
        optics_window_wake_merge(pl->wake_deadline_ns, optics_window_now_ns(), delay_ms);
}

void optics_window_record_mark_static_win32(void) {
    w32_platform *pl = w32_active_platform();
    if (pl)
        pl->record_static = true;
}

void optics_window_request_frame_skip_render_win32(void) {
    w32_platform *pl = w32_active_platform();
    if (pl)
        pl->frame_skip_render = true;
}

/* All optics_window_* APIs operate on w32_active_platform() — the platform the active
 * optics_window_run call owns. They are documented as thread-affine to
 * optics_window_run and a no-op when no app is active. */

OPTICS_WINDOW_API void optics_window_minimize(void) {
    w32_platform *pl = w32_active_platform();
    if (pl && pl->hwnd)
        ShowWindow(pl->hwnd, SW_MINIMIZE);
}

OPTICS_WINDOW_API void optics_window_maximize(void) {
    w32_platform *pl = w32_active_platform();
    if (pl && pl->hwnd)
        ShowWindow(pl->hwnd, SW_MAXIMIZE);
}

OPTICS_WINDOW_API void optics_window_unmaximize(void) {
    w32_platform *pl = w32_active_platform();
    if (pl && pl->hwnd && !pl->fullscreen)
        ShowWindow(pl->hwnd, SW_RESTORE);
}

OPTICS_WINDOW_API void optics_window_fullscreen(void) {
    w32_platform *pl = w32_active_platform();
    if (!pl || !pl->hwnd || pl->fullscreen)
        return;
    pl->saved_style = GetWindowLongW(pl->hwnd, GWL_STYLE);
    pl->saved_ex_style = GetWindowLongW(pl->hwnd, GWL_EXSTYLE);
    pl->saved_placement.length = sizeof pl->saved_placement;
    GetWindowPlacement(pl->hwnd, &pl->saved_placement);

    MONITORINFO mi = {};
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(MonitorFromWindow(pl->hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    SetWindowLongW(pl->hwnd, GWL_STYLE, pl->saved_style & ~(DWORD)WS_OVERLAPPEDWINDOW);
    SetWindowLongW(pl->hwnd, GWL_EXSTYLE, pl->saved_ex_style & ~(DWORD)WS_EX_WINDOWEDGE);
    SetWindowPos(pl->hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                 mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                 SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    pl->fullscreen = true;
}

OPTICS_WINDOW_API void optics_window_unfullscreen(void) {
    w32_platform *pl = w32_active_platform();
    if (!pl || !pl->hwnd || !pl->fullscreen)
        return;
    pl->fullscreen = false;
    SetWindowLongW(pl->hwnd, GWL_STYLE, pl->saved_style);
    SetWindowLongW(pl->hwnd, GWL_EXSTYLE, pl->saved_ex_style);
    SetWindowPlacement(pl->hwnd, &pl->saved_placement); /* restores geometry + show state */
    SetWindowPos(pl->hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

OPTICS_WINDOW_API void optics_window_restore(void) {
    w32_platform *pl = w32_active_platform();
    if (!pl || !pl->hwnd)
        return;
    if (pl->fullscreen) {
        optics_window_unfullscreen();
        return;
    }
    ShowWindow(pl->hwnd, SW_RESTORE); /* un-minimises and un-maximises */
}

OPTICS_WINDOW_API void optics_window_focus(void) {
    w32_platform *pl = w32_active_platform();
    /* Best effort: Windows may only flash the taskbar button when the call
     * lacks a user activation — the same policy class as Wayland refusing
     * focus steals outright. */
    if (pl && pl->hwnd)
        SetForegroundWindow(pl->hwnd);
}

OPTICS_WINDOW_API void optics_window_close(void) {
    if (optics_window_headless__active()) {
        optics_window_headless__close();
        return;
    }
    w32_platform *pl = w32_active_platform();
    if (pl)
        pl->running = false;
}

OPTICS_WINDOW_API optics_window_state optics_window_get_state(void) {
    w32_platform *pl = w32_active_platform();
    if (!pl || !pl->hwnd || optics_window_headless__active())
        return (optics_window_state){};
    return (optics_window_state){
        .decoration = OPTICS_WINDOW_DECORATION_NATIVE,
        .maximized = IsZoomed(pl->hwnd) != 0,
        .fullscreen = pl->fullscreen,
        .activated = GetActiveWindow() == pl->hwnd,
        .can_minimize = true,
        .can_maximize = true,
    };
}

OPTICS_WINDOW_API void optics_window_start_move(void) {
    w32_platform *pl = w32_active_platform();
    if (!pl || !pl->hwnd)
        return;
    ReleaseCapture();
    SendMessageW(pl->hwnd, WM_SYSCOMMAND, (WPARAM)(0xF010 /* SC_MOVE + HTCAPTION */ | 0x0002), 0);
}

OPTICS_WINDOW_API void optics_window_set_title(const char *title) {
    w32_platform *pl = w32_active_platform();
    if (!pl || !pl->hwnd || !title)
        return;
    int need = MultiByteToWideChar(CP_UTF8, 0, title, -1, nullptr, 0);
    if (need <= 0)
        return;
    wchar_t stack_buf[256];
    wchar_t *wbuf = (need <= 256) ? stack_buf : (wchar_t *)malloc((size_t)need * sizeof(wchar_t));
    if (!wbuf)
        return;
    if (MultiByteToWideChar(CP_UTF8, 0, title, -1, wbuf, need) > 0)
        SetWindowTextW(pl->hwnd, wbuf);
    if (wbuf != stack_buf)
        free(wbuf);
}

OPTICS_WINDOW_API void optics_window_set_min_size(const optics_window_set_min_size_opts *opts) {
    w32_platform *pl = w32_active_platform();
    if (!pl || !opts)
        return;
    pl->min_w = opts->width;
    pl->min_h = opts->height;
}

OPTICS_WINDOW_API void optics_window_set_max_size(const optics_window_set_max_size_opts *opts) {
    w32_platform *pl = w32_active_platform();
    if (!pl || !opts)
        return;
    pl->max_w = opts->width;
    pl->max_h = opts->height;
}

OPTICS_WINDOW_API bool optics_window_get_geometry(int32_t *out_width, int32_t *out_height) {
    if (optics_window_headless__active())
        return optics_window_headless__get_geometry(out_width, out_height);
    w32_platform *pl = w32_active_platform();
    if (!pl)
        return false;
    if (out_width)
        *out_width = pl->width;
    if (out_height)
        *out_height = pl->height;
    return true;
}
