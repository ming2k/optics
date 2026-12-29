//! Android NativeActivity binding and visible content-rect queries.

use std::ffi::c_void;

use crate::sys;

/// Opaque NDK `native_app_glue` application handle passed into `android_main`.
pub use crate::sys::android_app;

/// Optional callback invoked on the `native_app_glue` looper during
/// `APP_CMD_SAVE_STATE`, mirroring `optics_window_android_opts::save_state`.
///
/// The returned pointer must remain valid until the next callback invocation.
pub type SaveStateCallback =
    unsafe extern "C" fn(size: *mut usize, user: *mut c_void) -> *const c_void;

/// Options passed to [`bind`], mirroring `optics_window_android_opts`.
#[derive(Debug, Clone, Copy)]
pub struct BindOpts {
    /// Optional `APP_CMD_SAVE_STATE` serializer callback.
    pub save_state: Option<SaveStateCallback>,
    /// Opaque user pointer forwarded to [`Self::save_state`].
    pub user: *mut c_void,
    /// Opt in only if all host resources can be recreated by a fresh `start`
    /// callback after `stop`. At most one device restart is permitted per run.
    pub recover_device: bool,
}

impl Default for BindOpts {
    fn default() -> Self {
        Self {
            save_state: None,
            user: std::ptr::null_mut(),
            recover_device: false,
        }
    }
}

/// Visible content rectangle in upright logical pixels (inside system bars,
/// display cutouts, and the soft keyboard).
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct ContentRect {
    pub x: f32,
    pub y: f32,
    pub w: f32,
    pub h: f32,
}

/// Bind the NDK `native_app_glue` handle before calling `optics_app::Application::run`.
///
/// # Safety
/// - Must be called on the `android_main` thread (thread-local binding).
/// - `app` must point to the live `struct android_app` passed to `android_main`,
///   and must remain valid until the Optics window loop returns.
/// - If `opts.save_state` is `Some`, `opts.user` must remain valid for any
///   invocation during the run, and the callback must not unwind across C FFI.
pub unsafe fn bind(app: *mut android_app, opts: BindOpts) {
    let raw = sys::optics_window_android_opts {
        app,
        save_state: opts.save_state,
        user: opts.user,
        recover_device: opts.recover_device,
    };
    unsafe { sys::optics_window_android_bind(&raw) };
}

/// Clear a previously installed Android binding before starting a run.
pub fn unbind() {
    unsafe { sys::optics_window_android_bind(std::ptr::null()) };
}

/// Query NativeActivity's visible content rectangle in upright logical pixels.
///
/// Returns `None` until the OS reports a non-empty rectangle, or outside a live window.
#[must_use]
pub fn content_rect() -> Option<ContentRect> {
    let mut rect = sys::optics_gfx_rect {
        x: 0.0,
        y: 0.0,
        w: 0.0,
        h: 0.0,
    };
    if unsafe { sys::optics_window_android_content_rect(&mut rect) } {
        Some(ContentRect {
            x: rect.x,
            y: rect.y,
            w: rect.w,
            h: rect.h,
        })
    } else {
        None
    }
}
