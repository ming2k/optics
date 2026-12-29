//! Per-frame input snapshot and a small builder over the C `optics_ui_input`.
//!
//! A host (your event loop, or `optics-app`) fills one of these each frame
//! from platform events and hands it to [`crate::Ui::frame`]. The C side reads
//! it read-only for the duration of the frame.

use optics_ui_sys as sys;

/// Pointer device modality that produced the frame's cursor coordinates (ADR-0230).
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub enum PointerKind {
    #[default]
    Mouse,
    Touch,
    Pen,
}

impl PointerKind {
    fn from_raw(raw: sys::optics_ui_pointer_kind) -> Self {
        match raw {
            sys::optics_ui_pointer_kind::OPTICS_UI_POINTER_TOUCH => Self::Touch,
            sys::optics_ui_pointer_kind::OPTICS_UI_POINTER_PEN => Self::Pen,
            sys::optics_ui_pointer_kind::OPTICS_UI_POINTER_MOUSE => Self::Mouse,
        }
    }

    fn to_raw(self) -> sys::optics_ui_pointer_kind {
        match self {
            Self::Mouse => sys::optics_ui_pointer_kind::OPTICS_UI_POINTER_MOUSE,
            Self::Touch => sys::optics_ui_pointer_kind::OPTICS_UI_POINTER_TOUCH,
            Self::Pen => sys::optics_ui_pointer_kind::OPTICS_UI_POINTER_PEN,
        }
    }
}

/// Mouse buttons, matching `optics_ui_mouse_button`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum MouseButton {
    Left,
    Right,
    Middle,
}

impl MouseButton {
    fn index(self) -> usize {
        match self {
            MouseButton::Left => sys::optics_ui_mouse_button::OPTICS_UI_MOUSE_LEFT as usize,
            MouseButton::Right => sys::optics_ui_mouse_button::OPTICS_UI_MOUSE_RIGHT as usize,
            MouseButton::Middle => sys::optics_ui_mouse_button::OPTICS_UI_MOUSE_MIDDLE as usize,
        }
    }
}

/// A per-frame input snapshot. Wraps the C `optics_ui_input`.
///
/// `Default` is an all-zero snapshot for an idle frame. The host computes
/// edge events (`*_pressed` / `*_released`) from its own state.
#[derive(Clone, Default)]
#[repr(transparent)]
pub struct Input(sys::optics_ui_input);

impl Input {
    /// A fresh snapshot for a frame of the given logical size and delta time.
    pub fn new(display_size: (f32, f32), dt_seconds: f32) -> Input {
        let mut i = Input::default();
        i.set_display_size(display_size.0, display_size.1);
        i.0.dt_seconds = dt_seconds;
        i
    }

    /// Pointer position, in UI-space (logical) pixels.
    pub fn set_cursor(&mut self, x: f32, y: f32) -> &mut Self {
        self.0.cursor = sys::optics_gfx_point { x, y };
        self
    }

    /// Set the pointer device modality for this frame (defaults to [`PointerKind::Mouse`]).
    pub fn set_pointer_kind(&mut self, kind: PointerKind) -> &mut Self {
        self.0.pointer_kind = kind.to_raw();
        self
    }

    /// Pointer device modality that produced this frame's cursor coordinates.
    #[must_use]
    pub fn pointer_kind(&self) -> PointerKind {
        PointerKind::from_raw(self.0.pointer_kind)
    }

    /// Whether a button is currently held. The host should also call
    /// [`Input::set_mouse_pressed`] / [`Input::set_mouse_released`] on the
    /// edges, which is what most widgets actually trigger on.
    pub fn set_mouse_down(&mut self, b: MouseButton, down: bool) -> &mut Self {
        self.0.mouse_down[b.index()] = down;
        self
    }

    /// Mark a press edge (button went down this frame).
    pub fn set_mouse_pressed(&mut self, b: MouseButton, pressed: bool) -> &mut Self {
        self.0.mouse_pressed[b.index()] = pressed;
        self
    }

    /// Mark a release edge (button went up this frame).
    pub fn set_mouse_released(&mut self, b: MouseButton, released: bool) -> &mut Self {
        self.0.mouse_released[b.index()] = released;
        self
    }

    /// Scroll deltas accumulated this frame.
    pub fn set_scroll(&mut self, x: f32, y: f32) -> &mut Self {
        self.0.scroll_x = x;
        self.0.scroll_y = y;
        self
    }

    /// Precise touchpad/continuous scroll distance in logical pixels.
    ///
    /// Unlike [`Input::set_scroll`], widgets consume these values directly
    /// instead of multiplying them by the configured wheel-step distance.
    pub fn set_scroll_pixels(&mut self, x: f32, y: f32) -> &mut Self {
        self.0.scroll_pixels_x = x;
        self.0.scroll_pixels_y = y;
        self
    }

    /// Active modifier mask (see [`mods`]).
    pub fn set_mods(&mut self, mask: u32) -> &mut Self {
        self.0.mods = mask;
        self
    }

    /// Layout root extent, in logical pixels.
    pub fn set_display_size(&mut self, w: f32, h: f32) -> &mut Self {
        self.0.display_size = sys::optics_gfx_point { x: w, y: h };
        self
    }

    /// Frame delta in seconds; drives animation.
    pub fn set_dt(&mut self, dt_seconds: f32) -> &mut Self {
        self.0.dt_seconds = dt_seconds;
        self
    }

    /// Set the committed UTF-8 text for this frame (e.g. typed characters).
    /// Truncated at a UTF-8 codepoint boundary to fit the C buffer (255 bytes + NUL).
    pub fn set_text(&mut self, text: &str) -> &mut Self {
        let cap = self.0.text_utf8.len() - 1;
        let mut n = text.len().min(cap);
        while n > 0 && !text.is_char_boundary(n) {
            n -= 1;
        }
        for (dst, &src) in self.0.text_utf8.iter_mut().zip(&text.as_bytes()[..n]) {
            *dst = src as std::os::raw::c_char;
        }
        self.0.text_utf8[n] = 0;
        self
    }

    /// Set the in-progress IME composition (preedit) for this frame: the
    /// uncommitted text, the caret byte-offset within it, and the active-clause
    /// byte range `[sel_lo, sel_hi)`. The committed result still arrives through
    /// [`Input::set_text`]. Pass an empty string to clear. Truncated at a UTF-8
    /// codepoint boundary to fit the C buffer (255 bytes + NUL).
    pub fn set_preedit(&mut self, text: &str, cursor: u32, sel_lo: u32, sel_hi: u32) -> &mut Self {
        let cap = self.0.preedit_utf8.len() - 1;
        let mut n = text.len().min(cap);
        while n > 0 && !text.is_char_boundary(n) {
            n -= 1;
        }
        for (dst, &src) in self.0.preedit_utf8.iter_mut().zip(&text.as_bytes()[..n]) {
            *dst = src as std::os::raw::c_char;
        }
        self.0.preedit_utf8[n] = 0;
        self.0.preedit_cursor = cursor.min(n as u32);
        self.0.preedit_sel_lo = sel_lo.min(n as u32);
        self.0.preedit_sel_hi = sel_hi.min(n as u32);
        self
    }

    /// Push a key edge event. `key` is a platform keycode or one of the
    /// portable [`key`] sentinels. The held state survives history overflow.
    pub fn push_key(&mut self, key: i32, pressed: bool, repeat: bool) -> &mut Self {
        if !repeat && (1..=key::F12).contains(&key) {
            let word = &mut self.0.key_state.down[key as usize / 32];
            let bit = 1u32 << (key % 32);
            if pressed {
                *word |= bit;
            } else {
                *word &= !bit;
            }
        }
        let n = self.0.key_count as usize;
        if n < self.0.keys.len() {
            self.0.keys[n] = sys::optics_ui_key_event {
                key,
                pressed,
                repeat,
            };
            self.0.key_count += 1;
        } else {
            self.0.key_state.overflowed = true;
        }
        self
    }

    /// Last known level for a portable key in this snapshot.
    pub fn key_down(&self, key: i32) -> bool {
        (1..=key::F12).contains(&key)
            && self.0.key_state.down[key as usize / 32] & (1u32 << (key % 32)) != 0
    }

    /// Whether the fixed event history could not hold all key edges.
    pub fn keys_overflowed(&self) -> bool {
        self.0.key_state.overflowed
    }

    /// Borrow the raw C snapshot.
    pub fn as_raw(&self) -> &sys::optics_ui_input {
        &self.0
    }

    /// Pointer position in logical UI pixels.
    #[inline]
    pub fn cursor(&self) -> (f32, f32) {
        (self.0.cursor.x, self.0.cursor.y)
    }

    /// Logical window / root layout extent.
    #[inline]
    pub fn display_size(&self) -> (f32, f32) {
        (self.0.display_size.x, self.0.display_size.y)
    }

    /// Frame delta in seconds.
    #[inline]
    pub fn dt(&self) -> f32 {
        self.0.dt_seconds
    }

    /// Active keyboard modifier bitmask (see [`mods`]).
    #[inline]
    pub fn mods(&self) -> u32 {
        self.0.mods
    }

    /// Discrete wheel scroll deltas `(dx, dy)` in notches.
    #[inline]
    pub fn scroll(&self) -> (f32, f32) {
        (self.0.scroll_x, self.0.scroll_y)
    }

    /// Continuous touchpad scroll deltas `(dx, dy)` in logical pixels.
    #[inline]
    pub fn scroll_pixels(&self) -> (f32, f32) {
        (self.0.scroll_pixels_x, self.0.scroll_pixels_y)
    }

    /// Whether mouse button `b` is currently held down.
    #[inline]
    pub fn mouse_down(&self, b: MouseButton) -> bool {
        self.0.mouse_down[b.index()]
    }

    /// Whether mouse button `b` transitioned down this frame.
    #[inline]
    pub fn mouse_pressed(&self, b: MouseButton) -> bool {
        self.0.mouse_pressed[b.index()]
    }

    /// Whether mouse button `b` transitioned up this frame.
    #[inline]
    pub fn mouse_released(&self, b: MouseButton) -> bool {
        self.0.mouse_released[b.index()]
    }

    /// Committed UTF-8 text delivered this frame (truncated at the last valid
    /// UTF-8 codepoint boundary if the fixed C buffer clipped a multi-byte char).
    pub fn text(&self) -> &str {
        cchar_slice_valid_utf8(&self.0.text_utf8)
    }

    /// Active IME preedit composition `(text, cursor_byte)`, if non-empty.
    pub fn preedit(&self) -> Option<(&str, u32)> {
        let s = cchar_slice_valid_utf8(&self.0.preedit_utf8);
        if s.is_empty() {
            None
        } else {
            Some((s, self.0.preedit_cursor))
        }
    }

    /// Key press edges in arrival order for this frame.
    pub fn pressed_keys(&self) -> impl Iterator<Item = KeyEvent> + '_ {
        let count = (self.0.key_count as usize).min(self.0.keys.len());
        self.0.keys[..count]
            .iter()
            .filter(|k| k.pressed)
            .map(|k| KeyEvent {
                key: k.key,
                pressed: k.pressed,
                repeat: k.repeat,
            })
    }

    /// Mutably borrow the raw C snapshot for fields not covered above.
    pub fn as_raw_mut(&mut self) -> &mut sys::optics_ui_input {
        &mut self.0
    }

    /// Wrap a borrowed raw `optics_ui_input` as an [`Input`] reference.
    ///
    /// `Input` is a transparent wrapper over `optics_ui_input`, so a `&optics_ui_input`
    /// and a `&Input` have identical layout and lifetime. This is the
    /// borrowed-input constructor a host (e.g. window's per-frame build
    /// callback) uses to surface the platform-assembled input snapshot to
    /// application code without copying.
    ///
    /// # Safety
    /// `raw` must point to a valid `optics_ui_input` initialised by the C side
    /// (typically `optics_ui_begin`'s caller) and remain valid for the duration
    /// the returned reference is used.
    pub unsafe fn from_raw_ref<'a>(raw: *const sys::optics_ui_input) -> &'a Input {
        // SAFETY: the caller guarantees `raw` is valid for `'a`; `Input` is
        // transparent over `optics_ui_input`, so alignment and layout are identical.
        unsafe { &*(raw as *const Input) }
    }
}

/// A single keyboard edge event from [`Input::pressed_keys`].
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct KeyEvent {
    pub key: i32,
    pub pressed: bool,
    pub repeat: bool,
}

fn cchar_slice_valid_utf8(buf: &[std::os::raw::c_char]) -> &str {
    // SAFETY: c_char and u8 have identical size and alignment (1).
    let bytes: &[u8] = unsafe { std::slice::from_raw_parts(buf.as_ptr().cast::<u8>(), buf.len()) };
    let len = bytes.iter().position(|&b| b == 0).unwrap_or(bytes.len());
    let slice = &bytes[..len];
    match std::str::from_utf8(slice) {
        Ok(s) => s,
        Err(e) => std::str::from_utf8(&slice[..e.valid_up_to()]).unwrap_or(""),
    }
}

/// Modifier-mask bits for [`Input::set_mods`], mirroring `OPTICS_UI_MOD_*`.
pub mod mods {
    pub const SHIFT: u32 = super::sys::OPTICS_UI_MOD_SHIFT;
    pub const CTRL: u32 = super::sys::OPTICS_UI_MOD_CTRL;
    pub const ALT: u32 = super::sys::OPTICS_UI_MOD_ALT;
    pub const SUPER: u32 = super::sys::OPTICS_UI_MOD_SUPER;
}

/// Key codes carried by [`KeyEvent::key`] and [`Input::push_key`].
///
/// Non-printing keys use the portable sentinels below (`OPTICS_UI_KEY_*`).
/// Printable ASCII arrives as its own *unshifted* codepoint on every
/// platform — `'a'` (not `'A'`) for the A key, `','` for comma — so
/// shortcuts match with [`key::char`]: `ev.key == key::char('k')`.
/// Non-ASCII text never arrives as a key event, only through text input.
pub mod key {
    /// The key code of a printable ASCII key, as the window backends deliver
    /// it: the unshifted codepoint, so letters are lowercase.
    pub const fn char(c: char) -> i32 {
        c.to_ascii_lowercase() as i32
    }

    pub const ESCAPE: i32 = super::sys::OPTICS_UI_KEY_ESCAPE as i32;
    pub const TAB: i32 = super::sys::OPTICS_UI_KEY_TAB as i32;
    pub const RETURN: i32 = super::sys::OPTICS_UI_KEY_RETURN as i32;
    pub const BACKSPACE: i32 = super::sys::OPTICS_UI_KEY_BACKSPACE as i32;
    pub const DELETE: i32 = super::sys::OPTICS_UI_KEY_DELETE as i32;
    pub const LEFT: i32 = super::sys::OPTICS_UI_KEY_LEFT as i32;
    pub const RIGHT: i32 = super::sys::OPTICS_UI_KEY_RIGHT as i32;
    pub const HOME: i32 = super::sys::OPTICS_UI_KEY_HOME as i32;
    pub const END: i32 = super::sys::OPTICS_UI_KEY_END as i32;
    pub const UP: i32 = super::sys::OPTICS_UI_KEY_UP as i32;
    pub const DOWN: i32 = super::sys::OPTICS_UI_KEY_DOWN as i32;
    pub const F1: i32 = super::sys::OPTICS_UI_KEY_F1 as i32;
    pub const F2: i32 = super::sys::OPTICS_UI_KEY_F2 as i32;
    pub const F3: i32 = super::sys::OPTICS_UI_KEY_F3 as i32;
    pub const F4: i32 = super::sys::OPTICS_UI_KEY_F4 as i32;
    pub const F5: i32 = super::sys::OPTICS_UI_KEY_F5 as i32;
    pub const F6: i32 = super::sys::OPTICS_UI_KEY_F6 as i32;
    pub const F7: i32 = super::sys::OPTICS_UI_KEY_F7 as i32;
    pub const F8: i32 = super::sys::OPTICS_UI_KEY_F8 as i32;
    pub const F9: i32 = super::sys::OPTICS_UI_KEY_F9 as i32;
    pub const F10: i32 = super::sys::OPTICS_UI_KEY_F10 as i32;
    pub const F11: i32 = super::sys::OPTICS_UI_KEY_F11 as i32;
    pub const F12: i32 = super::sys::OPTICS_UI_KEY_F12 as i32;
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn held_keys_survive_history_overflow() {
        let mut input = Input::default();
        for key in 32..=126 {
            input.push_key(key, true, false);
        }
        assert!(input.keys_overflowed());
        assert!(input.key_down(126));
        for key in 32..=126 {
            input.push_key(key, false, false);
            assert!(!input.key_down(key));
        }
        assert!(!input.key_down(i32::MAX));
        assert!(!input.key_down(-1));
    }

    #[test]
    fn text_decodes_empty_ascii_and_multibyte_utf8() {
        let mut input = Input::default();
        assert_eq!(input.text(), "");
        input.set_text("hello");
        assert_eq!(input.text(), "hello");
        input.set_text("你好世界");
        assert_eq!(input.text(), "你好世界");
    }

    #[test]
    fn text_drops_truncated_trailing_utf8_sequence() {
        let mut input = Input::default();
        // Write "hi" followed by the first two bytes of a 3-byte UTF-8 char (U+4E2D = E4 B8 AD).
        let raw = input.as_raw_mut();
        raw.text_utf8[0] = b'h' as std::os::raw::c_char;
        raw.text_utf8[1] = b'i' as std::os::raw::c_char;
        raw.text_utf8[2] = 0xE4u8 as std::os::raw::c_char;
        raw.text_utf8[3] = 0xB8u8 as std::os::raw::c_char;
        raw.text_utf8[4] = 0;
        assert_eq!(input.text(), "hi");
    }
}

/// Pointer capture for a custom canvas. Keep one instance per viewport and
/// call once per frame, including frames outside the hit region. Pass an empty
/// button slice to cancel capture when the viewport becomes unavailable.
#[derive(Default, Debug)]
pub struct CanvasDrag {
    active: Option<(MouseButton, (f32, f32))>,
}

impl CanvasDrag {
    /// Start only on a press inside the viewport. Continue outside until
    /// release, lost button state, or explicit cancellation. Deltas use the
    /// same logical units as the input cursor.
    pub fn update(
        &mut self,
        input: &Input,
        hovered: bool,
        buttons: &[MouseButton],
    ) -> Option<(MouseButton, (f32, f32))> {
        let (x, y) = input.cursor();
        let previous = self.active.take();
        if !x.is_finite() || !y.is_finite() {
            return None;
        }
        if let Some((button, (px, py))) = previous.filter(|&(button, _)| {
            buttons.contains(&button)
                && input.mouse_down(button)
                && !input.mouse_released(button)
                && !input.mouse_pressed(button)
        }) {
            self.active = Some((button, (x, y)));
            return Some((button, (x - px, y - py)));
        }
        if !hovered {
            return None;
        }
        if let Some(&button) = buttons
            .iter()
            .find(|&&b| input.mouse_pressed(b) && input.mouse_down(b))
        {
            self.active = Some((button, (x, y)));
        }
        None
    }
}

impl Input {
    /// Consume continuous scroll before building an enclosing scroll area.
    /// Discrete wheel steps remain available through `scroll()`.
    pub fn take_scroll_pixels(&mut self) -> (f32, f32) {
        let delta = self.scroll_pixels();
        self.set_scroll_pixels(0., 0.);
        delta
    }
}

#[cfg(test)]
#[test]
fn canvas_pointer_capture_and_scroll_ownership() {
    let mut input = Input::default();
    let mut drag = CanvasDrag::default();
    let b = MouseButton::Right;
    input
        .set_mouse_down(b, true)
        .set_mouse_pressed(b, true)
        .set_cursor(5., 3.);
    assert_eq!(drag.update(&input, true, &[b]), None);
    input.set_mouse_pressed(b, false).set_cursor(10., 1.);
    assert_eq!(drag.update(&input, false, &[b]), Some((b, (5., -2.))));
    assert_eq!(drag.update(&input, false, &[]), None);
    assert_eq!(drag.update(&input, true, &[b]), None);
    input.set_scroll_pixels(1., 2.).set_scroll(0., 1.);
    assert_eq!(input.take_scroll_pixels(), (1., 2.));
    assert_eq!(input.take_scroll_pixels(), (0., 0.));
    assert_eq!(input.scroll(), (0., 1.));
}
