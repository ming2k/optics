/* Private Win32 state and callbacks shared with the event loop. */
#ifndef OPTICS_WINDOW_WIN32_INTERNAL_H
#define OPTICS_WINDOW_WIN32_INTERNAL_H

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00 /* Windows 10: PerMonitorV2 DPI, GetDpiForWindow, … */
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

/* meson supplies -DOPTICS_WINDOW_BUILDING=1 (window_c_args) so OPTICS_WINDOW_API
 * spells dllexport; define it here as well for standalone compilation. */
#ifndef OPTICS_WINDOW_BUILDING
#define OPTICS_WINDOW_BUILDING 1
#endif

#include "a11y/a11y_internal.h"
#include "a11y/a11y_prefs_internal.h"
#include "fd_observe.h"
#include "frame/display_pacer.h"
#include "frame/frame_capture.h"
#include "frame/frame_mailbox.h"
#include "input/cursor_internal.h"
#include "input/platform_input.h"
#include "input/platform_keymap.h"
#include "input/platform_text.h"
#include "platform_internal.h"
#include "platform_wakeup.h"
#include "theme_watch_internal.h"
#include "ui_host.h"

#include <optics/window/a11y.h>
#include <optics/window/a11y_prefs.h>
#include <optics/window/cursor.h>
#include <optics/window/dnd.h>
#include <optics/window/state.h>
#include <optics/window/theme.h>

#include <optics/gfx.h>

/* clang-format off */
/* windows.h MUST precede imm.h, ole2.h, and shellapi.h:
 * imm.h uses the base handle macros (DECLARE_HANDLE, HKL, UINT, DWORD,
 * POINT, RECT) without defining them. MinGW-w64 headers tolerate the
 * reverse order by accident; zig cc's bundled MinGW headers do not. */
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <imm.h>
#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>
/* clang-format on */

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Internal seam with win32/theme.c: called from the WndProc on
 * WM_SETTINGCHANGE. Runs on the loop thread, so the watcher callback is
 * invoked directly (theme.h's main-thread delivery guarantee) without
 * detouring through the wakeup seam. */
void optics_window_theme_win32__notify_setting_change(void);

/* Internal seam with win32/a11y_prefs.c: same delivery as above, for the
 * accessibility preference set (reduced motion / high contrast / text
 * scale). Declared in a11y_prefs_internal.h when _WIN32 is defined; this
 * forward declaration keeps the WndProc's call site self-describing. */
void optics_window_a11y_prefs_win32__notify_setting_change(void);

/* Backend-reserved thread/window messages (WM_APP band). WM_WINDOW_WAKEUP is
 * the wakeup-seam kick (PostThreadMessage; hwnd == NULL). WM_WINDOW_PASTE_DELIVER
 * carries an asynchronous clipboard payload (PostMessage to the window). */
#define WM_WINDOW_WAKEUP (WM_APP + 0x100)
#define WM_WINDOW_PASTE_DELIVER (WM_APP + 0x101)

#define OPTICS_WINDOW_WNDCLASS_NAME L"optics_window_window"

/* ------------------------------------------------------------------ */
/*  Platform state                                                     */
/* ------------------------------------------------------------------ */

typedef struct w32_platform {
    HINSTANCE hinstance;
    HWND hwnd;
    DWORD loop_thread_id; /* for the wakeup-seam kick (PostThreadMessage) */

    int width, height; /* client size in *logical* pixels              */
    int min_w, min_h;  /* size hints (logical); 0 = unset              */
    int max_w, max_h;
    float scale;         /* device pixels per logical pixel (dpi / 96) */
    float pending_scale; /* from WM_DPICHANGED, applied next frame     */

    bool running;
    bool resized;                    /* size or scale changed -> resize swapchain */
    bool minimized;                  /* SIZE_MINIMIZED: no valid render target    */
    bool force_paint;                /* WM_PAINT asked for a real frame      */
    bool animation_frame_requested;  /* host asked for active-rate follow-up */
    int64_t wake_deadline_ns;        /* earliest host-scheduled wake deadline; 0 = none */
    bool record_static;              /* host declared this frame's canvas static */
    bool frame_skip_render;          /* host asked to skip rendering but keep the active cadence */
    int64_t refresh_ns;              /* learned display period; 0 = unknown   */
    bool theme_watching;             /* backend theme watch registered       */
    bool a11y_prefs_watching;        /* backend a11y-pref watch registered   */
    bool a11y_running;               /* a11y bridge initialised (inert stub) */
    const optics_window_ui_host *ui; /* live UI host; null before start / after teardown */
    optics_window_ui_frame ui_frame; /* report of the most recent UI frame */

    bool cursor_inside;  /* pointer currently over the client area */
    bool tracking_leave; /* TrackMouseEvent(TME_LEAVE) armed       */

    /* Fullscreen: style/placement saved on entry, restored on exit. */
    bool fullscreen;
    DWORD saved_style;
    DWORD saved_ex_style;
    WINDOWPLACEMENT saved_placement;

    /* IME (IMM32). The design keeps the whole composition in optics_window_accum so a
     * future TSF bridge can replace the message handlers without touching
     * the frame loop. */
    bool ime_composing;
    uint32_t pending_high_surrogate; /* carried UTF-16 lead surrogate, 0 = none */

    /* Drag-and-drop state (ADR-0086) */
    optics_window_dnd_source drag_source;
    bool drag_active;

    /* Decoupled Presentation Engine (ADR-0124) */
    optics_window_frame_mailbox mailbox;
    HANDLE present_thread;
    HANDLE present_event;
    _Atomic(bool) presenter_running;
    bool has_presenter_thread;

    optics_window_accum acc;
} w32_platform;

typedef struct w32_drop_target_impl {
    IDropTarget target;
    LONG ref_count;
    w32_platform *pl;
} w32_drop_target_impl;

typedef struct w32_present_context {
    w32_platform *pl;
    optics_gfx_surface *surface;
    optics_gfx_canvas *canvas;
    const optics_window_opts *cfg;
} w32_present_context;

w32_platform *w32_active_platform(void);
int64_t w32_query_refresh_ns(HWND hwnd);
LRESULT CALLBACK w32_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
void w32_ime_update_position(w32_platform *pl);
void w32_cursor_begin(void);
HCURSOR w32_current_cursor(cursor_selection selected, float scale);
void w32_apply_cursor(cursor_selection selected);
w32_drop_target_impl w32_drop_target(w32_platform *pl);
DWORD WINAPI win32_presenter_thread_main(LPVOID arg);

#endif /* OPTICS_WINDOW_WIN32_INTERNAL_H */
