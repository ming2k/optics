use crate::sys;

/// Cursor appearance the host wants window to show over its window.
///
/// This is an L3 concern: window owns the window and the cursor surface, so it
/// owns cursor appearance too. While the host cursor is `Default`, window shows
/// the semantic cursor the UI layer reports for the widget under the pointer;
/// hosts use [`set_cursor`] for custom canvas regions and other
/// application-specific overrides.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
#[repr(i32)]
pub enum Cursor {
    /// Follow the current UI hint, or show the default arrow.
    #[default]
    Default,
    /// I-beam — over text the user can edit.
    Text,
    /// Pointing hand — over clickable elements.
    Pointer,
    /// Hourglass / spinner — the app is busy.
    Busy,
    /// Precise selection (e.g. image crop).
    Crosshair,
    /// Forbidden action.
    NotAllowed,
    /// Horizontal resize.
    ResizeEw,
    /// Vertical resize.
    ResizeNs,
    /// Open hand — grabbable / draggable surface.
    Grab,
    /// Closed hand — actively dragging.
    Grabbing,
    ResizeNwse,
    ResizeNesw,
    Move,
    Copy,
    ZoomIn,
    ZoomOut,
    Hidden,
}

impl Cursor {
    fn raw(self) -> sys::optics_window_cursor {
        use sys::optics_window_cursor::*;
        match self {
            Cursor::Default => OPTICS_WINDOW_CURSOR_DEFAULT,
            Cursor::Text => OPTICS_WINDOW_CURSOR_TEXT,
            Cursor::Pointer => OPTICS_WINDOW_CURSOR_POINTER,
            Cursor::Busy => OPTICS_WINDOW_CURSOR_BUSY,
            Cursor::Crosshair => OPTICS_WINDOW_CURSOR_CROSSHAIR,
            Cursor::NotAllowed => OPTICS_WINDOW_CURSOR_NOT_ALLOWED,
            Cursor::ResizeEw => OPTICS_WINDOW_CURSOR_RESIZE_EW,
            Cursor::ResizeNs => OPTICS_WINDOW_CURSOR_RESIZE_NS,
            Cursor::Grab => OPTICS_WINDOW_CURSOR_GRAB,
            Cursor::Grabbing => OPTICS_WINDOW_CURSOR_GRABBING,
            Cursor::ResizeNwse => OPTICS_WINDOW_CURSOR_RESIZE_NWSE,
            Cursor::ResizeNesw => OPTICS_WINDOW_CURSOR_RESIZE_NESW,
            Cursor::Move => OPTICS_WINDOW_CURSOR_MOVE,
            Cursor::Copy => OPTICS_WINDOW_CURSOR_COPY,
            Cursor::ZoomIn => OPTICS_WINDOW_CURSOR_ZOOM_IN,
            Cursor::ZoomOut => OPTICS_WINDOW_CURSOR_ZOOM_OUT,
            Cursor::Hidden => OPTICS_WINDOW_CURSOR_HIDDEN,
        }
    }
}

/// Pin a shape immediately while the pointer is inside the window. Idempotent; passing the
/// same value twice does no work.
///
/// An explicit choice stays pinned until you call `set_cursor(Cursor::Default)`,
/// which hands cursor control back to the backend's per-frame follow of the
/// hovered widget's cursor hint (the backend does that natively on all
/// platforms — Wayland included — so hosts do not need to re-assert a custom
/// cursor every frame, only to keep it pinned).
///
/// No-op before the application loop starts. Call from the same thread
/// that drives the run loop.
pub fn set_cursor(cursor: Cursor) {
    unsafe { sys::optics_window_set_cursor(cursor.raw()) }
}

/// Replace one pointer image for this run, preserving widget hints.
///
/// Supply 1–4 consecutive densities starting at 1×. Each slice contains
/// tightly packed premultiplied little-endian ARGB8888 pixels (B, G, R, A).
/// Both `size` and `hotspot` use logical pixels at 1×. Data is copied during
/// the call. Call from the window thread.
///
/// Returns false for invalid input, unsupported platforms, no active window
/// on this thread or allocation failure, leaving the old image unchanged.
#[must_use]
pub fn set_cursor_image(
    cursor: Cursor,
    size: (u32, u32),
    hotspot: (u32, u32),
    variants: &[&[u8]],
) -> bool {
    let Some(opts) = cursor_image(size, hotspot, variants) else {
        return false;
    };
    // SAFETY: C copies the validated slices before returning.
    unsafe { sys::optics_window_set_cursor_image(cursor.raw(), &opts) }
}

/// Remove a shape override and return to the platform image.
#[must_use]
pub fn reset_cursor_image(cursor: Cursor) -> bool {
    unsafe { sys::optics_window_set_cursor_image(cursor.raw(), std::ptr::null()) }
}

/// A tool image owned by this window run. Dropping the selected tool
/// immediately resumes UI hints. The handle cannot cross threads.
#[derive(Debug)]
pub struct CustomCursor {
    id: sys::optics_window_cursor_id,
    thread: std::marker::PhantomData<std::rc::Rc<()>>,
}

impl CustomCursor {
    /// Copy an independent tool image in the format of [`set_cursor_image`].
    pub fn new(size: (u32, u32), hotspot: (u32, u32), variants: &[&[u8]]) -> Option<Self> {
        let opts = cursor_image(size, hotspot, variants)?;
        // SAFETY: C copies the validated slices before returning.
        let id = unsafe { sys::optics_window_cursor_create(&opts) };
        (id != 0).then_some(Self {
            id,
            thread: std::marker::PhantomData,
        })
    }

    /// Pin this tool. Returns false after its run has ended.
    #[must_use]
    pub fn select(&self) -> bool {
        unsafe { sys::optics_window_set_custom_cursor(self.id) }
    }
}

impl Drop for CustomCursor {
    fn drop(&mut self) {
        // SAFETY: expired IDs are ignored even during a later run.
        unsafe { sys::optics_window_cursor_release(self.id) }
    }
}

fn cursor_image(
    size: (u32, u32),
    hotspot: (u32, u32),
    variants: &[&[u8]],
) -> Option<sys::optics_window_cursor_image_opts> {
    const MAX: usize = sys::OPTICS_WINDOW_CURSOR_MAX_SCALE as usize;
    if variants.is_empty() || variants.len() > MAX {
        return None;
    }
    let mut opts = sys::optics_window_cursor_image_opts {
        width: size.0,
        height: size.1,
        hotspot_x: hotspot.0,
        hotspot_y: hotspot.1,
        count: variants.len() as u32,
        variants: [std::ptr::null(); MAX],
        byte_counts: [0; MAX],
    };
    for (i, bytes) in variants.iter().enumerate() {
        opts.variants[i] = bytes.as_ptr();
        opts.byte_counts[i] = bytes.len();
    }
    Some(opts)
}
