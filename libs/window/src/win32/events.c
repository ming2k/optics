/* Win32 message dispatch, native input translation and IMM32 composition. */
#include "win32/internal.h"

/* ------------------------------------------------------------------ */
/*  UTF-8 / UTF-16 helpers                                              */
/* ------------------------------------------------------------------ */

/* Encode one scalar value as UTF-8. Returns the byte count (1..4). Callers
 * guarantee cp is a valid scalar (surrogates are paired before this). */
static int utf8_encode(uint32_t cp, char out[4]) {
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static void accum_text_append(w32_platform *pl, const char *utf8, size_t n) {
    optics_window_emit_text(&pl->acc, utf8, n);
}

static void accum_text_cp(w32_platform *pl, uint32_t cp) {
    /* Control characters (Tab / Return / Backspace) travel on the key path,
     * matching the other backends. optics_window_cp_is_text also rejects 0x7f:
     * TranslateMessage delivers WM_CHAR 0x7f for Ctrl+Backspace, and the
     * plain < 0x20 test let it through as "text". */
    if (!optics_window_cp_is_text(cp))
        return;
    char buf[4];
    int n = utf8_encode(cp, buf);
    accum_text_append(pl, buf, (size_t)n);
}

/* ------------------------------------------------------------------ */
/*  Input mapping (platform_input.h contract)                         */
/* ------------------------------------------------------------------ */

/* Win32 button message → ui mouse index, via the shared optics_window_pointer_button
 * layer (platform_input.h) so the Win32-only codes stay inside this file.
 * X1/X2 (WM_XBUTTON*) and anything unknown return -1 and are ignored. */
static int mouse_index(UINT msg) {
    optics_window_pointer_button b;
    switch (msg) {
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
        b = OPTICS_WINDOW_POINTER_BUTTON_LEFT;
        break;
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
        b = OPTICS_WINDOW_POINTER_BUTTON_RIGHT;
        break;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
        b = OPTICS_WINDOW_POINTER_BUTTON_MIDDLE;
        break;
    default:
        b = OPTICS_WINDOW_POINTER_BUTTON_UNKNOWN;
        break;
    }
    return optics_window_pointer_button_index(b);
}

/* Virtual-key code → key id: the shared keymap decides (ADR-0202); this
 * backend supplies the key's unmodified character in the active layout.
 * Pure modifiers and VK_PROCESSKEY (IME-owned) have none, so they map to 0
 * and are not recorded (modifiers live in optics_window_input.mods). */
static int vk_to_key(WPARAM vk) {
    return optics_window_key_from_win32((uint32_t)vk, MapVirtualKeyW((UINT)vk, MAPVK_VK_TO_CHAR));
}

/* The shared keymap's virtual-key constants are <winuser.h>'s. */
static_assert(OPTICS_WINDOW_VK_BACK == VK_BACK, "VK_BACK");
static_assert(OPTICS_WINDOW_VK_TAB == VK_TAB, "VK_TAB");
static_assert(OPTICS_WINDOW_VK_RETURN == VK_RETURN, "VK_RETURN");
static_assert(OPTICS_WINDOW_VK_ESCAPE == VK_ESCAPE, "VK_ESCAPE");
static_assert(OPTICS_WINDOW_VK_END == VK_END, "VK_END");
static_assert(OPTICS_WINDOW_VK_HOME == VK_HOME, "VK_HOME");
static_assert(OPTICS_WINDOW_VK_LEFT == VK_LEFT, "VK_LEFT");
static_assert(OPTICS_WINDOW_VK_UP == VK_UP, "VK_UP");
static_assert(OPTICS_WINDOW_VK_RIGHT == VK_RIGHT, "VK_RIGHT");
static_assert(OPTICS_WINDOW_VK_DOWN == VK_DOWN, "VK_DOWN");
static_assert(OPTICS_WINDOW_VK_DELETE == VK_DELETE, "VK_DELETE");
static_assert(OPTICS_WINDOW_VK_NUMPAD0 == VK_NUMPAD0, "VK_NUMPAD0");
static_assert(OPTICS_WINDOW_VK_NUMPAD9 == VK_NUMPAD9, "VK_NUMPAD9");
static_assert(OPTICS_WINDOW_VK_MULTIPLY == VK_MULTIPLY, "VK_MULTIPLY");
static_assert(OPTICS_WINDOW_VK_ADD == VK_ADD, "VK_ADD");
static_assert(OPTICS_WINDOW_VK_SEPARATOR == VK_SEPARATOR, "VK_SEPARATOR");
static_assert(OPTICS_WINDOW_VK_SUBTRACT == VK_SUBTRACT, "VK_SUBTRACT");
static_assert(OPTICS_WINDOW_VK_DECIMAL == VK_DECIMAL, "VK_DECIMAL");
static_assert(OPTICS_WINDOW_VK_DIVIDE == VK_DIVIDE, "VK_DIVIDE");
static_assert(OPTICS_WINDOW_VK_F1 == VK_F1, "VK_F1");
static_assert(OPTICS_WINDOW_VK_F12 == VK_F12, "VK_F12");
static_assert(OPTICS_WINDOW_WIN32_DEAD_CHAR_BIT == 0x80000000u, "MAPVK_VK_TO_CHAR dead-key bit");

/* Modifier level state, sampled from the thread's key state. Called from the
 * input message handlers, where GetKeyState reflects the state at the time
 * the message was generated. */
static void update_mods(w32_platform *pl) {
    uint32_t m = 0;
    if (GetKeyState(VK_SHIFT) & 0x8000)
        m |= OPTICS_WINDOW_MOD_SHIFT;
    if (GetKeyState(VK_CONTROL) & 0x8000)
        m |= OPTICS_WINDOW_MOD_CTRL;
    if (GetKeyState(VK_MENU) & 0x8000)
        m |= OPTICS_WINDOW_MOD_ALT;
    if ((GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000))
        m |= OPTICS_WINDOW_MOD_SUPER;
    optics_window_emit_modifiers(&pl->acc, m);
}

static void accum_key(w32_platform *pl, int key, bool pressed, bool repeat) {
    optics_window_emit_key(&pl->acc, key, pressed, repeat);
}

static void on_key(w32_platform *pl, WPARAM vk, LPARAM lp, bool down_edge) {
    update_mods(pl);
    int key = vk_to_key(vk);
    if (!key)
        return;
    /* lParam bit 30: previous key state — 1 on auto-repeat WM_KEYDOWN. */
    bool repeat = down_edge && (lp & (1u << 30)) != 0;
    accum_key(pl, key, down_edge, repeat);
}

/* WM_CHAR carries a UTF-16 code unit; surrogate pairs arrive as two
 * consecutive messages. Suppressed entirely while an IME composition is
 * active: committed text then arrives via GCS_RESULTSTR instead, and taking
 * both would double-insert. */
static void on_char(w32_platform *pl, WPARAM wParam) {
    if (pl->ime_composing)
        return;
    uint32_t wc = (uint32_t)(WCHAR)wParam;
    if (pl->pending_high_surrogate) {
        uint32_t hi = pl->pending_high_surrogate;
        pl->pending_high_surrogate = 0;
        if (wc >= 0xDC00 && wc <= 0xDFFF) {
            accum_text_cp(pl, 0x10000u + ((hi - 0xD800u) << 10) + (wc - 0xDC00u));
            return;
        }
        /* Lone lead surrogate: drop it, fall through with this code unit. */
    }
    if (wc >= 0xD800 && wc <= 0xDBFF) {
        pl->pending_high_surrogate = wc;
        return;
    }
    if (wc >= 0xDC00 && wc <= 0xDFFF)
        return; /* lone trail surrogate */
    accum_text_cp(pl, wc);
}

static void on_mouse_button(w32_platform *pl, UINT msg, bool down_edge) {
    int i = mouse_index(msg);
    if (i < 0)
        return;
    update_mods(pl);
    optics_window_emit_button(&pl->acc, (optics_window_event_button){.x = (float)pl->acc.cx,
                                                                     .y = (float)pl->acc.cy,
                                                                     .button = i,
                                                                     .pressed = down_edge});
    if (down_edge) {
        /* Implicit grab: keep receiving moves/up outside the client area
         * while a button is held (what the Wayland seat gives us for free). */
        SetCapture(pl->hwnd);
    } else if (!pl->acc.down[OPTICS_WINDOW_BUTTON_LEFT] &&
               !pl->acc.down[OPTICS_WINDOW_BUTTON_RIGHT] &&
               !pl->acc.down[OPTICS_WINDOW_BUTTON_MIDDLE]) {
        ReleaseCapture();
    }
}

/* Wheel: WM_MOUSEWHEEL positive = wheel up (away from the user), which is
 * ui's positive scroll_y direction, so vertical deltas pass straight
 * through; WM_MOUSEHWHEEL positive = tilt right, which the Wayland backend
 * reports as negative scroll_x, so horizontal is inverted. Deltas that are
 * an exact multiple of WHEEL_DELTA go to the step channel (scroll_x/y);
 * smaller high-resolution deltas go to the pixel channel (scroll_pixels_*).
 * ui consumes both channels additively (slider.c, textarea.c), so a delta
 * must land in exactly one — splitting by magnitude avoids double-counting
 * while keeping smooth wheels smooth. */
static void on_mouse_wheel(w32_platform *pl, WPARAM wParam, bool horizontal) {
    int delta = GET_WHEEL_DELTA_WPARAM(wParam);
    update_mods(pl);
    double notch = (double)delta / (double)WHEEL_DELTA;
    if (horizontal)
        notch = -notch;
    bool continuous = (delta % WHEEL_DELTA != 0);
    double ui = continuous ? notch * OPTICS_WINDOW_SCROLL_PIXELS_PER_NOTCH : notch;
    optics_window_emit_scroll(&pl->acc, horizontal ? ui : 0, horizontal ? 0 : ui, continuous);
}

/* ------------------------------------------------------------------ */
/*  IME (IMM32)                                                        */
/* ------------------------------------------------------------------ */

/* Point the IME's composition/candidate windows at the ui caret. The caret
 * rect is in logical UI space; IMM32 wants physical client coordinates. */
void w32_ime_update_position(w32_platform *pl) {
    if (!pl->ui)
        return;
    optics_gfx_rect caret = pl->ui_frame.text.caret;
    if (caret.w <= 0.0f)
        return;
    HIMC himc = ImmGetContext(pl->hwnd);
    if (!himc)
        return;
    LONG cx = (LONG)lroundf(caret.x * pl->scale);
    LONG cy = (LONG)lroundf(caret.y * pl->scale);
    COMPOSITIONFORM cf = {CFS_POINT, {cx, cy}, {0, 0, 0, 0}};
    ImmSetCompositionWindow(himc, &cf);
    CANDIDATEFORM cand = {0, CFS_CANDIDATEPOS, {cx, cy}, {0, 0, 0, 0}};
    ImmSetCandidateWindow(himc, &cand);
    ImmReleaseContext(pl->hwnd, himc);
}

/* WM_IME_COMPOSITION: pull the composition/result strings out of the input
 * context into the accumulator. Composition strings are read as UTF-16 and
 * transcoded; cursor/clause offsets are WCHAR indices, converted to UTF-8
 * byte offsets (ui's preedit contract) by re-encoding the prefix. */
static void ime_read_composition(w32_platform *pl, LPARAM flags) {
    HIMC himc = ImmGetContext(pl->hwnd);
    if (!himc)
        return;

    if (flags & GCS_RESULTSTR) {
        WCHAR wbuf[256];
        LONG bytes = ImmGetCompositionStringW(himc, GCS_RESULTSTR, wbuf, sizeof wbuf);
        if (bytes > 0) {
            char u8[768]; /* 256 WCHARs fit: BMP is 1 WCHAR -> 3 bytes */
            int n = WideCharToMultiByte(CP_UTF8, 0, wbuf, (int)(bytes / 2), u8, (int)sizeof u8,
                                        nullptr, nullptr);
            if (n > 0)
                accum_text_append(pl, u8, (size_t)n);
        }
        /* Result committed: the composition is over, preedit clears. */
        optics_window_emit_preedit(&pl->acc, (optics_window_event_preedit){.utf8 = ""});
    }

    if (flags & (GCS_COMPSTR | GCS_CURSORPOS | GCS_COMPATTR)) {
        WCHAR wbuf[256];
        LONG bytes = ImmGetCompositionStringW(himc, GCS_COMPSTR, wbuf, sizeof wbuf);
        LONG wlen = bytes > 0 ? bytes / 2 : 0;
        char u8[768];
        int n = wlen > 0 ? WideCharToMultiByte(CP_UTF8, 0, wbuf, (int)wlen, u8, (int)sizeof u8,
                                               nullptr, nullptr)
                         : 0;
        char pre[OPTICS_WINDOW_PREEDIT_MAX];
        size_t kept = optics_window_utf8_floor_boundary(u8, (size_t)n, sizeof pre - 1);
        memcpy(pre, u8, kept);
        pre[kept] = '\0';

        LONG cur = ImmGetCompositionStringW(himc, GCS_CURSORPOS, nullptr, 0);
        if (cur < 0 || cur > wlen)
            cur = wlen;
        int cb = cur > 0
                     ? WideCharToMultiByte(CP_UTF8, 0, wbuf, (int)cur, nullptr, 0, nullptr, nullptr)
                     : 0;
        uint32_t pcursor = (uint32_t)((size_t)cb <= kept ? (size_t)cb : kept);

        /* Active clause: the run of ATTR_TARGET_* bytes under conversion.
         * IMM32 reports one attribute byte per WCHAR. */
        uint32_t p_lo = 0, p_hi = 0;
        if (wlen > 0) {
            BYTE attr[256];
            LONG abytes = ImmGetCompositionStringW(himc, GCS_COMPATTR, attr, sizeof attr);
            LONG lo = -1, hi = -1;
            for (LONG i = 0; i < abytes; i++) {
                bool target =
                    attr[i] == ATTR_TARGET_CONVERTED || attr[i] == ATTR_TARGET_NOTCONVERTED;
                if (target && lo < 0)
                    lo = i;
                else if (!target && lo >= 0) {
                    hi = i;
                    break;
                }
            }
            if (lo >= 0) {
                if (hi < 0)
                    hi = abytes;
                int blo =
                    WideCharToMultiByte(CP_UTF8, 0, wbuf, (int)lo, nullptr, 0, nullptr, nullptr);
                int bhi =
                    WideCharToMultiByte(CP_UTF8, 0, wbuf, (int)hi, nullptr, 0, nullptr, nullptr);
                p_lo = (uint32_t)((size_t)blo <= kept ? (size_t)blo : kept);
                p_hi = (uint32_t)((size_t)bhi <= kept ? (size_t)bhi : kept);
            }
        }
        optics_window_emit_preedit(
            &pl->acc, (optics_window_event_preedit){
                          .utf8 = pre, .cursor = pcursor, .sel_lo = p_lo, .sel_hi = p_hi});
    }

    ImmReleaseContext(pl->hwnd, himc);
}

/* ------------------------------------------------------------------ */
/*  Window procedure                                                   */
/* ------------------------------------------------------------------ */

LRESULT CALLBACK w32_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    w32_platform *pl = (w32_platform *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    switch (msg) {
    case WM_NCCREATE:
        /* Publish pl for every later message; lpCreateParams carries it. */
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW *)lParam)->lpCreateParams);
        return DefWindowProcW(hwnd, msg, wParam, lParam);

    case WM_CLOSE:
        /* The window object outlives the loop; teardown destroys it. */
        if (pl) {
            optics_window_emit_close();
            pl->running = false;
        }
        return 0;
    case WM_DESTROY:
        if (pl)
            pl->running = false;
        return 0;

    case WM_PAINT: {
        /* We draw through the DXGI swapchain, not GDI — but the region
         * must be validated or Windows keeps sending WM_PAINT and DWM marks
         * the window unresponsive. Flag a real frame: after a restore or
         * composition change the swapchain contents may be stale even when
         * ui reports no damage. */
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        if (pl)
            pl->force_paint = true;
        return 0;
    }
    case WM_ERASEBKGND:
        return 1; /* everything is repainted by gfx */

    case WM_GETOBJECT: {
        /* The accessibility transport's entry point: UIA asks the window for its
         * provider here. Returns true only when this is the accessibility
         * request, so every other object query still reaches DefWindowProcW. */
        LRESULT a11y_rc = 0;
        if (optics_window_a11y__win32_getobject(hwnd, wParam, lParam, &a11y_rc))
            return a11y_rc;
        break;
    }

    case WM_SIZE: {
        if (!pl)
            break;
        if (wParam == SIZE_MINIMIZED) {
            pl->minimized = true; /* zero-sized target: the loop sleeps */
            return 0;
        }
        pl->minimized = false;
        int pw = (int)(short)LOWORD(lParam); /* physical client pixels */
        int ph = (int)(short)HIWORD(lParam);
        int lw = (int)lroundf((float)pw / pl->scale);
        int lh = (int)lroundf((float)ph / pl->scale);
        if (lw > 0 && lh > 0 && (lw != pl->width || lh != pl->height)) {
            pl->width = lw;
            pl->height = lh;
            pl->resized = true;
            optics_window_emit_resize((uint32_t)lw, (uint32_t)lh);
        }
        return 0;
    }

    case WM_SETFOCUS:
        if (pl)
            optics_window_emit_focus(true);
        break;
    case WM_KILLFOCUS:
        if (pl) {
            optics_window_clear_held_keys(&pl->acc.key_state, &pl->acc.mods);
            optics_window_emit_focus(false);
        }
        break;

    case WM_DISPLAYCHANGE: {
        if (!pl)
            break;
        pl->refresh_ns = w32_query_refresh_ns(hwnd);
        pl->force_paint = true;
        return 0;
    }

    case WM_WINDOWPOSCHANGED: {
        if (pl) {
            int64_t new_refresh = w32_query_refresh_ns(hwnd);
            if (new_refresh > 0 && new_refresh != pl->refresh_ns) {
                pl->refresh_ns = new_refresh;
            }
        }
        break;
    }

    case WM_DPICHANGED: {
        if (!pl)
            break;
        /* HIWORD = Y dpi; PerMonitorV2 keeps X == Y. The suggested window
         * rect (physical) keeps the logical size across the move. WM_SIZE
         * follows and folds the new client size into the frame loop. */
        pl->pending_scale = (float)HIWORD(wParam) / 96.0f;
        pl->refresh_ns = w32_query_refresh_ns(hwnd);
        const RECT *suggested = (const RECT *)lParam;
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left, suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }

    case WM_GETMINMAXINFO: {
        if (!pl)
            break;
        MINMAXINFO *mmi = (MINMAXINFO *)lParam;
        UINT dpi = (UINT)lroundf(pl->scale * 96.0f);
        DWORD style = (DWORD)GetWindowLongW(hwnd, GWL_STYLE);
        DWORD exstyle = (DWORD)GetWindowLongW(hwnd, GWL_EXSTYLE);
        /* Track sizes are window (not client) sizes: grow the logical
         * client bound by the frame at the current DPI. */
        if (pl->min_w > 0 && pl->min_h > 0) {
            RECT r = {0, 0, (LONG)lroundf(pl->min_w * pl->scale),
                      (LONG)lroundf(pl->min_h * pl->scale)};
            AdjustWindowRectExForDpi(&r, style, FALSE, exstyle, dpi);
            mmi->ptMinTrackSize.x = r.right - r.left;
            mmi->ptMinTrackSize.y = r.bottom - r.top;
        }
        if (pl->max_w > 0 && pl->max_h > 0) {
            RECT r = {0, 0, (LONG)lroundf(pl->max_w * pl->scale),
                      (LONG)lroundf(pl->max_h * pl->scale)};
            AdjustWindowRectExForDpi(&r, style, FALSE, exstyle, dpi);
            mmi->ptMaxTrackSize.x = r.right - r.left;
            mmi->ptMaxTrackSize.y = r.bottom - r.top;
        }
        return 0;
    }

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) {
            SetCursor(w32_current_cursor(optics_window_cursor_current(), pl ? pl->scale : 1.f));
            return TRUE;
        }
        break; /* non-client areas keep the default frame cursors */

    case WM_MOUSEMOVE:
        if (pl) {
            optics_window_emit_pointer(&pl->acc, OPTICS_WINDOW_EVENT_POINTER_MOVE,
                                       (double)GET_X_LPARAM(lParam) / (double)pl->scale,
                                       (double)GET_Y_LPARAM(lParam) / (double)pl->scale);
            if (!pl->cursor_inside) {
                pl->cursor_inside = true;
                w32_apply_cursor(optics_window_cursor_current());
            }
            if (!pl->tracking_leave) {
                TRACKMOUSEEVENT tme = {sizeof tme, TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&tme);
                pl->tracking_leave = true;
            }
        }
        return 0;
    case WM_MOUSELEAVE:
        if (pl) {
            pl->tracking_leave = false;
            pl->cursor_inside = false;
            optics_window_emit_pointer(&pl->acc, OPTICS_WINDOW_EVENT_POINTER_LEAVE, -100000.0,
                                       -100000.0);
        }
        return 0;

    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        if (pl)
            on_mouse_button(pl, msg, true);
        return 0;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
    case WM_MBUTTONUP:
        if (pl)
            on_mouse_button(pl, msg, false);
        return 0;
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
        /* X1/X2 have no ui slot (platform_input.h): dropped by mouse_index;
         * returning TRUE for XBUTTON is the documented convention. */
        return TRUE;

    case WM_MOUSEWHEEL:
        if (pl)
            on_mouse_wheel(pl, wParam, false);
        return 0;
    case WM_MOUSEHWHEEL:
        if (pl)
            on_mouse_wheel(pl, wParam, true);
        return 0;

    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (pl)
            on_key(pl, wParam, lParam, true);
        break; /* DefWindowProc keeps Alt+F4 / system keys working */
    case WM_KEYUP:
    case WM_SYSKEYUP:
        if (pl)
            on_key(pl, wParam, lParam, false);
        break;

    case WM_CHAR:
        if (pl)
            on_char(pl, wParam);
        return 0;

    case WM_IME_STARTCOMPOSITION:
        if (pl) {
            pl->ime_composing = true;
            w32_ime_update_position(pl);
        }
        /* ui renders the preedit itself; suppress the IME's default
         * composition string window (the candidate list still shows). */
        return 0;
    case WM_IME_COMPOSITION:
        if (pl)
            ime_read_composition(pl, lParam);
        return 0;
    case WM_IME_ENDCOMPOSITION:
        if (pl) {
            pl->ime_composing = false;
            optics_window_emit_preedit(&pl->acc, (optics_window_event_preedit){.utf8 = ""});
        }
        return 0;

    case WM_SETTINGCHANGE:
        /* Theme watch: re-read AppsUseLightTheme and fire the registered
         * callback on change (win32/theme.c owns the compare). Already on
         * the loop thread — no wakeup-seam detour needed. */
        optics_window_theme_win32__notify_setting_change();
        /* Accessibility preferences: same broadcast, same thread —
         * SPI_GETCLIENTAREAANIMATION / SPI_GETHIGHCONTRASTW / text metrics
         * re-read and fired on change (win32/a11y_prefs.c owns the
         * compare). */
        optics_window_a11y_prefs_win32__notify_setting_change();
        break;

    case WM_WINDOW_PASTE_DELIVER: {
        /* Asynchronous clipboard delivery (clip_request_text contract). */
        char *utf8 = (char *)lParam;
        if (pl && pl->ui && utf8)
            optics_window__ui_paste(pl->ui, utf8, strlen(utf8));
        free(utf8);
        return 0;
    }

    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
