//! Toast queue: bounded notifications rendered in a `BAND_NOTIFY` stack
//! (ADR-0188).

use crate::Frame;
use optics_ui_sys as sys;
use std::ffi::CString;

/// Severity accent on the card's leading edge.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ToastLevel {
    Info,
    Success,
    Warning,
    Error,
}

impl ToastLevel {
    fn raw(self) -> sys::optics_ui_toast_level {
        match self {
            ToastLevel::Info => sys::optics_ui_toast_level::OPTICS_UI_TOAST_INFO,
            ToastLevel::Success => sys::optics_ui_toast_level::OPTICS_UI_TOAST_SUCCESS,
            ToastLevel::Warning => sys::optics_ui_toast_level::OPTICS_UI_TOAST_WARNING,
            ToastLevel::Error => sys::optics_ui_toast_level::OPTICS_UI_TOAST_ERROR,
        }
    }
}

/// Host-owned, fixed-capacity queue. Pushing and showing never allocate in the
/// library; the queue itself is a plain value.
#[derive(Debug)]
pub struct ToastQueue {
    raw: sys::optics_ui_toast_queue,
}

impl Default for ToastQueue {
    fn default() -> Self {
        Self::new()
    }
}

impl ToastQueue {
    pub fn new() -> Self {
        // The C struct is a plain aggregate with no invariants beyond zeros.
        Self {
            raw: unsafe { std::mem::zeroed() },
        }
    }

    /// Enqueue one toast. `duration_s == 0.0` selects the 4 second default.
    /// A full queue drops the oldest item.
    pub fn push(&mut self, text: &str, level: ToastLevel, duration_s: f32) {
        let c = CString::new(text).unwrap_or_default();
        let desc = sys::optics_ui_toast_desc {
            text: c.as_ptr(),
            level: level.raw(),
            duration_s,
        };
        unsafe { sys::optics_ui_toast_push(&mut self.raw, &desc) };
    }

    /// Age by this frame's dt and render the survivors. Returns the count still
    /// queued (0 means nothing was drawn).
    pub fn show(&mut self, frame: &mut Frame<'_>) -> u32 {
        let opts = sys::optics_ui_toast_opts {
            id: std::ptr::null(),
            queue: &mut self.raw,
            width: 0.0,
            margin: 0.0,
        };
        unsafe { sys::optics_ui_toast(frame.as_raw(), &opts) }
    }

    /// Number of queued (not yet expired) toasts, without aging or drawing.
    pub fn len(&self) -> usize {
        self.raw.count as usize
    }

    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }
}
