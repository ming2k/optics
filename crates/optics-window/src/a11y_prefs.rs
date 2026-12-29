use crate::{WatchError, sys};

/// System accessibility preferences (`optics_window_a11y_prefs`, ADR-0075).
///
/// Value semantics: read once at startup via [`query_a11y_prefs`], then
/// re-read on every callback from [`watch_a11y_prefs`]. Unreadable fields
/// report their accessible defaults (`false`, `false`, `1.0`).
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct A11yPrefs {
    /// User asked the OS to minimize motion and animation.
    pub reduced_motion: bool,
    /// User asked for a forced high-contrast theme.
    pub high_contrast: bool,
    /// OS "make text bigger" multiplier (`1.0` = default, `> 1.0` bigger).
    pub text_scale: f32,
}

impl Default for A11yPrefs {
    fn default() -> Self {
        Self {
            reduced_motion: false,
            high_contrast: false,
            text_scale: 1.0,
        }
    }
}

impl From<sys::optics_window_a11y_prefs> for A11yPrefs {
    fn from(raw: sys::optics_window_a11y_prefs) -> Self {
        Self {
            reduced_motion: raw.reduced_motion,
            high_contrast: raw.high_contrast,
            text_scale: raw.text_scale,
        }
    }
}

impl A11yPrefs {
    /// Convert back to the raw C descriptor.
    #[must_use]
    pub fn to_raw(self) -> sys::optics_window_a11y_prefs {
        sys::optics_window_a11y_prefs {
            reduced_motion: self.reduced_motion,
            high_contrast: self.high_contrast,
            text_scale: self.text_scale,
        }
    }
}

/// Query the system accessibility preferences once at call time. Never fails:
/// unreadable fields fall back to the library defaults (`false`, `false`, `1.0`).
#[must_use]
pub fn query_a11y_prefs() -> A11yPrefs {
    // SAFETY: pure read-only OS preference query; safe before run().
    unsafe { sys::optics_window_a11y_prefs_query() }.into()
}

/// Callback fired by [`watch_a11y_prefs`] whenever any system accessibility
/// preference changes.
pub type A11yPrefsChangedFn =
    extern "C" fn(prefs: *const sys::optics_window_a11y_prefs, user: *mut std::os::raw::c_void);

/// Begin watching system accessibility preferences. Returns `Ok(())` on
/// success and `Err(WatchError::Unavailable)` when live watching is unavailable
/// on this platform/host — callers then fall back to the startup-only
/// [`query_a11y_prefs`].
///
/// # Safety
///
/// `user` must remain a valid pointer (or null) for the lifetime of the watch —
/// it is passed verbatim to the C callback and dereferenced there.
pub unsafe fn watch_a11y_prefs(
    cb: A11yPrefsChangedFn,
    user: *mut std::os::raw::c_void,
) -> Result<(), WatchError> {
    let rc = unsafe { sys::optics_window_a11y_prefs_watch(Some(cb), user) };
    if rc == 0 {
        Ok(())
    } else {
        Err(WatchError::Unavailable)
    }
}

/// Stop watching accessibility preferences and release platform resources.
/// Safe to call when not watching.
pub fn stop_a11y_prefs_watcher() {
    unsafe { sys::optics_window_a11y_prefs_unwatch() }
}
