//! Navigation stack pattern: opaque route indices with focus restoration
//! (ADR-0188).

use crate::Frame;
use optics_ui_sys as sys;
use std::ffi::{CString, c_char};

/// The history's depth bound, and so the most routes it can reach.
pub const NAV_MAX_DEPTH: usize = sys::OPTICS_UI_NAV_MAX_DEPTH as usize;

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
    reachable: [u32; NAV_MAX_DEPTH],
    reachable_len: usize,
}

impl NavResult {
    /// The routes the history can still reach (ADR-0198): the current route
    /// and every back/forward entry, each once, oldest first. Keep what you
    /// hold per route (a view model, loaded data, images) while its route is
    /// listed and drop it once it is not. Empty when the scope did not open,
    /// so reconcile only when `open` is true.
    pub fn reachable(&self) -> &[u32] {
        &self.reachable[..self.reachable_len]
    }
}

/// Builder for a navigation scope. The host owns the route table; this owns
/// the history, focus save/restore and the change edge.
#[derive(Clone, Debug)]
pub struct Nav {
    id: String,
    route_count: u32,
    gap: f32,
    titles: Vec<String>,
}

impl Nav {
    pub fn new(id: impl Into<String>, route_count: u32) -> Self {
        Self {
            id: id.into(),
            route_count,
            gap: 0.0,
            titles: Vec::new(),
        }
    }

    pub fn gap(mut self, gap: f32) -> Self {
        self.gap = gap;
        self
    }

    /// Page titles, one per route. A route change announces the new title on
    /// ui's polite live-region channel (ADR-0191). Ignored unless one title per
    /// route is supplied.
    pub fn titles(mut self, titles: &[&str]) -> Self {
        self.titles = titles.iter().map(|s| (*s).to_string()).collect();
        self
    }

    /// Open the scope, run `body` inside it, and close it. Navigation commands
    /// (`nav_push`, `nav_back`, `nav_forward`, `nav_replace`) are legal only
    /// inside `body`.
    pub fn show(
        &self,
        frame: &mut Frame<'_>,
        route: &mut u32,
        body: impl FnOnce(&mut Frame<'_>),
    ) -> NavResult {
        let id_c = CString::new(self.id.as_str()).unwrap_or_default();
        let c_titles: Vec<CString> = self
            .titles
            .iter()
            .map(|t| CString::new(t.as_str()).unwrap_or_default())
            .collect();
        let title_ptrs: Vec<*const c_char> = c_titles.iter().map(|c| c.as_ptr()).collect();
        let titles_ptr = if title_ptrs.len() >= self.route_count as usize {
            title_ptrs.as_ptr()
        } else {
            std::ptr::null()
        };
        let mut can_back = false;
        let mut can_forward = false;
        let mut changed = false;
        let mut reachable = sys::optics_ui_nav_reachable::default();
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
            route_titles: titles_ptr,
            out_reachable: &mut reachable,
        };

        let ui = frame.as_raw();
        let open = unsafe { sys::optics_ui_nav_begin(ui, &opts) };
        if open {
            struct NavGuard(*mut sys::optics_ui);
            impl Drop for NavGuard {
                fn drop(&mut self) {
                    unsafe { sys::optics_ui_nav_end(self.0) };
                }
            }
            let _guard = NavGuard(ui);
            body(frame);
        }
        // The library writes at most NAV_MAX_DEPTH routes; clamp regardless so
        // a malformed count can never index past the array.
        let reachable_len = (reachable.count as usize).min(NAV_MAX_DEPTH);
        NavResult {
            open,
            can_back,
            can_forward,
            changed,
            route: *route,
            reachable: reachable.routes,
            reachable_len,
        }
    }
}

/// Push `route` onto the history. Returns false outside an open nav scope or
/// for an out-of-range route.
pub fn nav_push(frame: &mut Frame<'_>, route: u32) -> bool {
    unsafe { sys::optics_ui_nav_push(frame.as_raw(), route) }
}

/// Replace the current entry without growing the history.
pub fn nav_replace(frame: &mut Frame<'_>, route: u32) -> bool {
    unsafe { sys::optics_ui_nav_replace(frame.as_raw(), route) }
}

pub fn nav_back(frame: &mut Frame<'_>) -> bool {
    unsafe { sys::optics_ui_nav_back(frame.as_raw()) }
}

pub fn nav_forward(frame: &mut Frame<'_>) -> bool {
    unsafe { sys::optics_ui_nav_forward(frame.as_raw()) }
}
