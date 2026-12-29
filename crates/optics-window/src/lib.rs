//! Safe Rust bindings to **window** — the platform shell of the optics stack.
//!
//! window owns the native window, the event pump and the frame cadence, and
//! depends on gfx only. This crate wraps the parts of it an application
//! calls directly:
//!
//! - window control ([`window_close`], [`window_maximize`], ...) and
//!   [`set_cursor`] and [`set_cursor_image`];
//! - frame pacing requests ([`request_animation_frame`], ...);
//! - [`system_prefers_dark`] / [`ColorScheme`] and the scheme watcher;
//! - [`query_a11y_prefs`] / [`A11yPrefs`] and the accessibility preference watcher;
//! - native file dialogs ([`pick_file`], [`FileDialog`]), capability queries
//!   and drag-and-drop.
//!
//! Running an application with a UI is the `app` crate's job
//! (`optics_app::Application`); it builds on this one. The raw UI-host seam a
//! different UI layer would implement is available through [`sys`].

#![deny(rust_2018_idioms)]

/// Raw-bindings escape hatch (see the `gfx` crate's note). Kept `pub`
/// deliberately as the one documented unsafe escape hatch.
pub use optics_window_sys as sys;

mod a11y_prefs;
#[cfg(target_os = "android")]
pub mod android;
mod capability;
mod control;
mod cursor;
mod dialog;
pub mod dnd;
/// Safe, platform-neutral read accessors for a raw intercepted
/// `optics_window_event`. Hosts that only inspect events (global shortcuts,
/// close interception) do not need to touch the tagged union directly.
pub mod event;
mod pacing;
#[cfg(test)]
mod tests;
mod theme;

pub use a11y_prefs::*;
pub use capability::*;
pub use control::*;
pub use cursor::*;
pub use dialog::*;
pub use pacing::*;
pub use theme::*;

/// Library version string returned by `liboptics_window`.
pub fn version() -> &'static str {
    unsafe {
        std::ffi::CStr::from_ptr(sys::optics_window_version_string())
            .to_str()
            .unwrap_or("?")
    }
}

/// Packed `(major << 16) | (minor << 8) | patch` version integer.
pub fn version_number() -> u32 {
    // SAFETY: pure query.
    unsafe { sys::optics_window_version_number() }
}

/// Returns `true` when the linked `liboptics_window` is at least `major.minor.patch`.
pub fn version_check(major: u32, minor: u32, patch: u32) -> bool {
    // SAFETY: pure query; the C signature takes int32s.
    unsafe { sys::optics_window_version_check(major as i32, minor as i32, patch as i32) }
}
