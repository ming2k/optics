use crate::sys;
use std::ffi::CString;

/// Owner of the configured frame. Native includes compositor decorations.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub enum DecorationMode {
    #[default]
    None,
    Native,
    Client,
}

/// Individual sides of a window, independent of output scale.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct WindowEdges {
    pub top: bool,
    pub bottom: bool,
    pub left: bool,
    pub right: bool,
}

impl WindowEdges {
    fn from_mask(mask: u8) -> Self {
        use sys::optics_window_resize_edge::*;
        Self {
            top: mask & OPTICS_WINDOW_RESIZE_TOP as u8 != 0,
            bottom: mask & OPTICS_WINDOW_RESIZE_BOTTOM as u8 != 0,
            left: mask & OPTICS_WINDOW_RESIZE_LEFT as u8 != 0,
            right: mask & OPTICS_WINDOW_RESIZE_RIGHT as u8 != 0,
        }
    }
}

/// Applied state of the active toplevel. Requests may be declined.
#[derive(Debug, Clone, Copy, Default, PartialEq, Eq)]
pub struct WindowState {
    pub decoration: DecorationMode,
    pub maximized: bool,
    pub fullscreen: bool,
    pub activated: bool,
    pub resizing: bool,
    pub can_minimize: bool,
    pub can_maximize: bool,
    pub can_fullscreen: bool,
    pub can_show_window_menu: bool,
    pub suspended: bool,
    /// Adjacency alone does not prohibit resizing.
    pub tiled: WindowEdges,
    /// Sides where the compositor disallows interactive resizing.
    pub constrained: WindowEdges,
}

impl WindowState {
    /// Whether the host should draw and handle the frame on this build.
    #[must_use]
    pub fn needs_client_frame(self) -> bool {
        self.decoration == DecorationMode::Client && !self.fullscreen
    }
}

/// Snapshot after the most recent configure. Empty outside a native run.
#[must_use]
pub fn window_state() -> WindowState {
    use sys::optics_window_decoration::*;
    // SAFETY: the backend returns a value with no borrowed data.
    let state = unsafe { sys::optics_window_get_state() };
    // SAFETY: neither getter dispatches events on the owning thread.
    let hints = unsafe { sys::optics_window_get_frame_hints() };
    WindowState {
        decoration: match state.decoration {
            OPTICS_WINDOW_DECORATION_NATIVE => DecorationMode::Native,
            OPTICS_WINDOW_DECORATION_CLIENT => DecorationMode::Client,
            OPTICS_WINDOW_DECORATION_NONE => DecorationMode::None,
        },
        maximized: state.maximized,
        fullscreen: state.fullscreen,
        activated: state.activated,
        resizing: state.resizing,
        can_minimize: state.can_minimize,
        can_maximize: state.can_maximize,
        can_fullscreen: hints.can_fullscreen,
        can_show_window_menu: hints.can_show_window_menu,
        suspended: hints.suspended,
        tiled: WindowEdges::from_mask(hints.tiled),
        constrained: WindowEdges::from_mask(hints.constrained),
    }
}

/// Border grabbed for an interactive client-frame resize.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ResizeEdge {
    Top,
    Bottom,
    Left,
    Right,
    TopLeft,
    TopRight,
    BottomLeft,
    BottomRight,
}

/// Send a system menu request during a secondary press in logical coordinates.
#[must_use]
pub fn window_show_window_menu(x: i32, y: i32) -> bool {
    // SAFETY: the platform validates the active press and frame ownership.
    unsafe { sys::optics_window_show_window_menu(x, y) }
}

/// Ask the compositor to resize during a primary pointer press.
pub fn window_start_resize(edge: ResizeEdge) {
    use sys::optics_window_resize_edge::*;
    let raw = match edge {
        ResizeEdge::Top => OPTICS_WINDOW_RESIZE_TOP,
        ResizeEdge::Bottom => OPTICS_WINDOW_RESIZE_BOTTOM,
        ResizeEdge::Left => OPTICS_WINDOW_RESIZE_LEFT,
        ResizeEdge::Right => OPTICS_WINDOW_RESIZE_RIGHT,
        ResizeEdge::TopLeft => OPTICS_WINDOW_RESIZE_TOP_LEFT,
        ResizeEdge::TopRight => OPTICS_WINDOW_RESIZE_TOP_RIGHT,
        ResizeEdge::BottomLeft => OPTICS_WINDOW_RESIZE_BOTTOM_LEFT,
        ResizeEdge::BottomRight => OPTICS_WINDOW_RESIZE_BOTTOM_RIGHT,
    };
    // SAFETY: only valid edges reach the active platform.
    unsafe { sys::optics_window_start_resize(raw) }
}

/// Ask the active window to close. The loop exits and
/// `optics_app::Application::run` returns, exactly as if the user clicked the
/// title-bar close button.
pub fn window_close() {
    unsafe { sys::optics_window_close() };
}

/// Request the compositor / window manager to start an interactive move of
/// the active window (initiated e.g. by pointer drag on a custom title bar
/// in client-side decoration mode).
///
/// On Wayland, this issues an `xdg_toplevel.move` request using the seat and
/// serial of the current pointer event. Safe no-op on backends without
/// interactive move capability.
pub fn window_start_move() {
    unsafe { sys::optics_window_start_move() };
}

/// Update the active window's title (UTF-8). Safe no-op when no window is
/// active or when `title` contains an interior NUL byte.
pub fn set_title(title: &str) {
    if let Ok(c) = CString::new(title) {
        unsafe { sys::optics_window_set_title(c.as_ptr()) };
    }
}

/// Query the user's preferred system locale as a BCP-47 tag (e.g. `"zh-CN"`,
/// `"en-US"`), or `None` if unavailable.
pub fn system_locale() -> Option<String> {
    let mut buf = [0u8; 64];
    let len = unsafe { sys::optics_window_query_system_locale(buf.as_mut_ptr().cast(), buf.len()) };
    if len == 0 || len >= buf.len() {
        return None;
    }
    std::str::from_utf8(&buf[..len]).ok().map(str::to_owned)
}

/// Minimize the active window to the taskbar / dock.
pub fn window_minimize() {
    unsafe { sys::optics_window_minimize() };
}

/// Restore a minimized window, or un-fullscreen a fullscreen one.
pub fn window_restore() {
    unsafe { sys::optics_window_restore() };
}

/// Take the whole output (Wayland: the output the window is on; Win32/
/// Cocoa: the display the window overlaps most).
pub fn window_fullscreen() {
    unsafe { sys::optics_window_fullscreen() };
}

/// Leave fullscreen. No-op when not fullscreen.
pub fn window_windowed() {
    unsafe { sys::optics_window_unfullscreen() };
}

/// Maximize the window (fill the work area, keeping decorations).
pub fn window_maximize() {
    unsafe { sys::optics_window_maximize() };
}

/// Undo [`window_maximize`].
pub fn window_unmaximize() {
    unsafe { sys::optics_window_unmaximize() };
}

/// Ask the compositor to focus the window.
///
/// Permanently a no-op on Wayland (the protocol forbids self-activation —
/// only the user or the compositor can raise a window); works on Win32
/// and Cocoa.
pub fn window_focus() {
    unsafe { sys::optics_window_focus() };
}

/// Submit an activation token received from a launcher on the event thread.
/// The compositor decides whether to grant focus.
pub fn window_activate_with_token(token: &str) -> bool {
    let Ok(token) = CString::new(token) else {
        return false;
    };
    unsafe { sys::optics_window_activate_with_token(token.as_ptr()) }
}

/// Set the minimum client-area size, in logical pixels.
pub fn window_set_min_size(width: i32, height: i32) {
    let opts = sys::optics_window_set_min_size_opts { width, height };
    unsafe { sys::optics_window_set_min_size(&opts) };
}

/// Set the maximum client-area size, in logical pixels.
pub fn window_set_max_size(width: i32, height: i32) {
    let opts = sys::optics_window_set_max_size_opts { width, height };
    unsafe { sys::optics_window_set_max_size(&opts) };
}

/// Current window size, in logical pixels. `None` when no window is
/// active; the C API also reports only width/height (position is owned
/// by the compositor and not reported on Wayland).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct WindowSize {
    pub width: i32,
    pub height: i32,
}

pub fn window_get_geometry() -> Option<WindowSize> {
    let (mut w, mut h) = (0i32, 0i32);
    let ok = unsafe { sys::optics_window_get_geometry(&mut w, &mut h) };
    if ok {
        Some(WindowSize {
            width: w,
            height: h,
        })
    } else {
        None
    }
}

/// Request a window activation token (xdg-activation-v1 on Wayland) to pass
/// to an external or child process for smooth focus handoff. Returns None if
/// unsupported, inactive, or token creation fails.
pub fn window_create_activation_token(app_id: Option<&str>) -> Option<String> {
    let mut buf = [0u8; 512];
    let app_id_c = match app_id {
        Some(s) => Some(std::ffi::CString::new(s).ok()?),
        None => None,
    };
    let ptr = app_id_c.as_ref().map_or(std::ptr::null(), |c| c.as_ptr());
    let opts = sys::optics_window_create_activation_token_opts {
        app_id: ptr,
        out_buf: buf.as_mut_ptr() as *mut std::os::raw::c_char,
        out_cap: buf.len(),
    };
    let rc = unsafe { sys::optics_window_create_activation_token(&opts) };
    if rc == 0 {
        let cstr = unsafe { std::ffi::CStr::from_ptr(buf.as_ptr() as *const std::os::raw::c_char) };
        cstr.to_str().ok().map(|s| s.to_string())
    } else {
        None
    }
}
