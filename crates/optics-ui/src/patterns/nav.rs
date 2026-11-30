//! Navigation stack pattern: opaque route indices with focus restoration
//! (ADR-0188).

use crate::Frame;
use optics_ui_sys as sys;
use std::ffi::CString;

/// What the nav scope reported for this frame.
#[derive(Debug, Clone, Copy, Default)]
pub struct NavResult {
    /// The scope opened and the page body ran.
    pub open: bool,
    pub can_back: bool,
    pub can_forward: bool,
    /// A route change landed this frame (edge-triggered).
    pub changed: bool,
    /// The route after the frame.
    pub route: u32,
}

/// Builder for a navigation scope. The host owns the route table; this owns
/// the history, focus save/restore and the change edge.
#[derive(Clone, Debug)]
pub struct Nav {
    id: String,
    route_count: u32,
    gap: f32,
}

impl Nav {
    pub fn new(id: impl Into<String>, route_count: u32) -> Self {
        Self {
            id: id.into(),
            route_count,
            gap: 0.0,
        }
    }

    pub fn gap(mut self, gap: f32) -> Self {
        self.gap = gap;
        self
    }

    /// Open the scope, run `body` inside it, and close it. Navigation commands
    /// (`nav_push`, `nav_back`, `nav_forward`, `nav_replace`) are legal only
    /// inside `body`.
    pub fn show(
        &self,
        frame: &mut Frame,
        route: &mut u32,
        body: impl FnOnce(&mut Frame),
    ) -> NavResult {
        let id_c = CString::new(self.id.as_str()).unwrap_or_default();
        let mut can_back = false;
        let mut can_forward = false;
        let mut changed = false;
        let opts = sys::optics_ui_nav_opts {
            id: id_c.as_ptr(),
            route_count: self.route_count,
            route: route as *mut u32,
            layout: sys::optics_ui_layout_opts {
                gap: self.gap,
                ..Default::default()
            },
            out_back: &mut can_back,
            out_forward: &mut can_forward,
            out_changed: &mut changed,
        };

        let open = unsafe { sys::optics_ui_nav_begin(frame.as_raw(), &opts) };
        if open {
            body(frame);
            unsafe { sys::optics_ui_nav_end(frame.as_raw()) };
        }
        NavResult {
            open,
            can_back,
            can_forward,
            changed,
            route: *route,
        }
    }
}

/// Push `route` onto the history. Returns false outside an open nav scope or
/// for an out-of-range route.
pub fn nav_push(frame: &mut Frame, route: u32) -> bool {
    unsafe { sys::optics_ui_nav_push(frame.as_raw(), route) }
}

/// Replace the current entry without growing the history.
pub fn nav_replace(frame: &mut Frame, route: u32) -> bool {
    unsafe { sys::optics_ui_nav_replace(frame.as_raw(), route) }
}

pub fn nav_back(frame: &mut Frame) -> bool {
    unsafe { sys::optics_ui_nav_back(frame.as_raw()) }
}

pub fn nav_forward(frame: &mut Frame) -> bool {
    unsafe { sys::optics_ui_nav_forward(frame.as_raw()) }
}
