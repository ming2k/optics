use crate::sys;

/// System colour-scheme preference (queried at startup).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ColorScheme {
    NoPreference,
    PreferDark,
    PreferLight,
}

impl From<sys::optics_window_color_scheme> for ColorScheme {
    fn from(s: sys::optics_window_color_scheme) -> Self {
        use sys::optics_window_color_scheme::*;
        match s {
            OPTICS_WINDOW_COLOR_SCHEME_NO_PREFERENCE => ColorScheme::NoPreference,
            OPTICS_WINDOW_COLOR_SCHEME_PREFER_DARK => ColorScheme::PreferDark,
            OPTICS_WINDOW_COLOR_SCHEME_PREFER_LIGHT => ColorScheme::PreferLight,
        }
    }
}

/// Read the system colour-scheme preference.
pub fn query_system_color_scheme() -> ColorScheme {
    unsafe { sys::optics_window_query_system_color_scheme() }.into()
}

/// Convenience: returns true when the system prefers dark OR no preference
/// (we default to dark when the user is silent).
pub fn system_prefers_dark() -> bool {
    unsafe { sys::optics_window_system_prefers_dark() }
}

/// Callback fired by [`watch_system_color_scheme`] whenever the desktop
/// colour-scheme preference changes.
pub type ColorSchemeChangedFn =
    extern "C" fn(scheme: sys::optics_window_color_scheme, user: *mut std::os::raw::c_void);

/// Begin watching the system colour scheme. Returns `Ok(())` on success and
/// an `Err` when live watching is unavailable (no platform support, or the
/// OS settings source is unreachable) — callers then fall back to the
/// startup-only [`query_system_color_scheme`]. Changes are delivered on the
/// window main thread through the backend's event loop; no fd/pump plumbing
/// is exposed.
///
/// # Safety
///
/// `user` must be a valid pointer (or null) for the lifetime of the watch —
/// it is passed verbatim to the C callback and dereferenced there. Most
/// applications do not call this directly: when driven by
/// `optics_app::Application::run` with `optics_app::Config::force_dark` unset, the Wayland
/// backend wires the watcher into its poll loop automatically.
pub unsafe fn watch_system_color_scheme(
    cb: ColorSchemeChangedFn,
    user: *mut std::os::raw::c_void,
) -> Result<(), WatchError> {
    let rc = unsafe { sys::optics_window_color_scheme_watch(Some(cb), user) };
    if rc == 0 {
        Ok(())
    } else {
        Err(WatchError::Unavailable)
    }
}

/// Error from [`watch_system_color_scheme`] or [`crate::watch_a11y_prefs`].
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum WatchError {
    /// Live watching is unavailable on this build/host.
    Unavailable,
}

impl std::fmt::Display for WatchError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            WatchError::Unavailable => {
                write!(f, "live theme watching unavailable on this platform/host")
            }
        }
    }
}

impl std::error::Error for WatchError {}

/// Stop watching and release platform resources. Safe to call when not
/// watching.
pub fn stop_color_scheme_watcher() {
    unsafe { sys::optics_window_color_scheme_unwatch() }
}
