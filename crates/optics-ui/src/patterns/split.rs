//! Interactive split pane divider pattern.

use crate::Frame;
use std::ffi::CString;

/// Options for split pane divider.
#[derive(Clone, Copy, Debug)]
pub struct SplitOpts {
    /// `false`: panes side by side (vertical bar dragged in x).
    /// `true`: panes stacked (horizontal bar dragged in y).
    pub stacked: bool,
    pub min_size: f32,
    pub max_size: f32,
    /// Base hit width and thickness of an optional styled stroke.
    pub handle_width: f32,
    /// Extra hit width on each side of the pane boundary.
    pub hit_expand: f32,
}

impl Default for SplitOpts {
    fn default() -> Self {
        Self {
            stacked: false,
            min_size: 160.0,
            max_size: 480.0,
            handle_width: 1.0,
            hit_expand: 3.0,
        }
    }
}

/// Adds a resize target along the preceding pane's edge without taking up space.
/// `size` is the extent of that pane. Returns true when it changes.
pub fn split_handle(frame: &mut Frame<'_>, id: &str, size: &mut f32, opts: &SplitOpts) -> bool {
    let id_c = CString::new(id).unwrap_or_default();
    let raw_opts = optics_ui_sys::optics_ui_split_opts {
        axis: if opts.stacked {
            optics_ui_sys::optics_ui_axis::OPTICS_UI_COLUMN
        } else {
            optics_ui_sys::optics_ui_axis::OPTICS_UI_ROW
        },
        min_size: opts.min_size,
        max_size: opts.max_size,
        handle_width: opts.handle_width,
        hit_expand: opts.hit_expand,
    };

    unsafe {
        optics_ui_sys::optics_ui_split_handle(
            frame.as_raw(),
            id_c.as_ptr(),
            size as *mut f32,
            &raw_opts,
        )
    }
}
