use crate::{Frame, Rect, Response, TextEditBuilder, TextEditOpts, cstr, sys};
use std::os::raw::c_char;

impl<'frame> Frame<'frame> {
    /// Fluent builder for a self-contained single-line or multi-line text field.
    #[inline]
    pub fn field<'a>(
        &'a mut self,
        id: &'a str,
        buf: &'a mut TextBuf,
    ) -> TextEditBuilder<'a, 'frame> {
        TextEditBuilder::new(self, id, buf)
    }

    /// Report the caret rect of an app-owned editing surface so the
    /// platform IME can position its candidate window at the caret.
    /// UI-space logical pixels.
    pub fn set_caret_rect(&mut self, rect: Rect) {
        // SAFETY: ui is live inside a frame; rect is a value type.
        unsafe { sys::optics_ui_set_caret_rect(self.ui, rect.to_raw()) };
    }

    /// Report the surrounding-text context of an app-owned editing surface
    /// (ADR-0178) so the platform IME activates (e.g. Wayland `text-input-v3`)
    /// and receives surrounding text + cursor offset.
    pub fn set_text_context(&mut self, text: &str, cursor_byte: u32, multiline: bool) {
        let opts = sys::optics_ui_text_context_opts {
            utf8: text.as_ptr() as *const std::os::raw::c_char,
            len: text.len().min(u32::MAX as usize) as u32,
            cursor: cursor_byte,
            multiline,
        };
        // SAFETY: ui is live inside a frame; C copies text into the frame arena.
        unsafe { sys::optics_ui_set_text_context(self.ui, &opts) };
    }

    pub fn textfield(&mut self, label: &str, buf: &mut TextBuf) -> bool {
        self.textedit(label, buf, &TextEditOpts::default()).changed
    }

    pub fn textedit(
        &mut self,
        label: &str,
        buf: &mut TextBuf,
        opts: &TextEditOpts<'_>,
    ) -> Response {
        let c = cstr(label);
        let placeholder_c = opts.placeholder.map(cstr);
        let raw = sys::optics_ui_textedit_opts {
            box_: sys::optics_ui_box {
                id: c.as_ptr(),
                ..Default::default()
            },
            buf: buf.as_mut_ptr(),
            cap: buf.cap(),
            placeholder: placeholder_c
                .as_ref()
                .map_or(std::ptr::null(), |s| s.as_ptr()),
            multiline: opts.multiline,
            rows: opts.rows,
            password: opts.password,
            reveal_password: opts.reveal_password,
            select_all_on_focus: opts.select_all_on_focus,
            readonly: opts.readonly,
            accept_tab: opts.accept_tab,
            submit_on_enter: opts.submit_on_enter,
            rest_at_end: opts.rest_at_end,
            leading_icon: opts
                .leading_icon
                .unwrap_or(sys::optics_ui_icon_id::OPTICS_UI_ICON_NONE),
            leading_icon_size: opts.leading_icon_size,
            trailing_inset: opts.trailing_inset,
        };
        Response::from_raw(unsafe { sys::optics_ui_textedit(self.ui, &raw) })
    }

    pub fn textedit_set_caret(&mut self, label: &str, caret: u32) {
        let c = cstr(label);
        let opts = sys::optics_ui_textedit_set_caret_opts {
            label: c.as_ptr(),
            caret,
        };
        unsafe { sys::optics_ui_textedit_set_caret(self.ui, &opts) };
    }

    pub fn textedit_set_selection(&mut self, label: &str, anchor: u32, caret: u32) {
        let c = cstr(label);
        let opts = sys::optics_ui_textedit_set_selection_opts {
            label: c.as_ptr(),
            sel_start: anchor,
            sel_end: caret,
        };
        unsafe { sys::optics_ui_textedit_set_selection(self.ui, &opts) };
    }
}

/// A fixed-capacity, NUL-terminated UTF-8 edit buffer for [`Frame::textfield`].
///
/// ui edits the buffer in place (C string semantics), so Rust's `String`
/// can't back it directly. `TextBuf` owns a `Vec<u8>` of fixed capacity and
/// hands the C side a stable pointer.
pub struct TextBuf {
    bytes: Vec<u8>,
}

impl TextBuf {
    /// A new buffer of `capacity` bytes (including the NUL terminator),
    /// pre-filled with `initial`.
    pub fn new(capacity: usize, initial: &str) -> TextBuf {
        assert!(capacity >= 1, "capacity must leave room for a NUL");
        let mut bytes = vec![0u8; capacity];
        let src = initial.as_bytes();
        let n = src.len().min(capacity - 1);
        bytes[..n].copy_from_slice(&src[..n]);
        TextBuf { bytes }
    }

    fn as_mut_ptr(&mut self) -> *mut c_char {
        self.bytes.as_mut_ptr() as *mut c_char
    }

    fn cap(&self) -> usize {
        self.bytes.len()
    }

    pub(crate) fn raw_parts_mut(&mut self) -> (*mut c_char, usize) {
        (self.as_mut_ptr(), self.cap())
    }

    /// Replace the buffer contents with `text`, preserving the capacity.
    /// Truncated to `capacity - 1` bytes (room for the NUL terminator). Use to
    /// reset a persistent buffer the host owns alongside a textfield — ui
    /// keeps its cursor clamped to the new length on the next frame. Follow
    /// with [`Frame::textedit_set_caret`] when the caret should land
    /// somewhere specific instead (e.g. the end of a Tab completion).
    pub fn set(&mut self, text: &str) {
        let cap = self.bytes.len();
        if cap == 0 {
            return;
        }
        let n = text.len().min(cap - 1);
        // Wipe first so a shorter replacement can't leave stale tail bytes
        // before the new NUL terminator.
        self.bytes.fill(0);
        self.bytes[..n].copy_from_slice(&text.as_bytes()[..n]);
        self.bytes[n] = 0;
    }

    /// The current contents up to the NUL terminator, as a `&str` (lossy if the
    /// C side ever wrote invalid UTF-8, which the text widgets do not).
    pub fn as_str(&self) -> std::borrow::Cow<'_, str> {
        let end = self
            .bytes
            .iter()
            .position(|&b| b == 0)
            .unwrap_or(self.bytes.len());
        String::from_utf8_lossy(&self.bytes[..end])
    }
}
