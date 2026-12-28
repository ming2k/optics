use crate::{
    CursorHint, Error, FeedbackEvent, FontFaceDesc, FontFamily, Frame, IconId, Input,
    KeyConvention, Rect, Stats, Theme, VectorIcon, cstr, sys,
};
use std::ffi::CString;
use std::os::raw::c_char;
use std::ptr;

/// The retained UI context. Owns the persistent tree, layout, and draw list.
/// Dropping a `Ui` calls `optics_ui_release`.
pub struct Ui {
    raw: *mut sys::optics_ui,
    /// True when this handle was borrowed (`borrow_raw`) rather than created;
    /// borrowed handles do NOT destroy the context on drop.
    borrowed: bool,
    /// When enabled, `Ui::frame` panics immediately if any sibling ID collision
    /// (`stats.duplicate_count > 0`) occurs during the frame.
    panic_on_duplicate_id: bool,
}

pub(crate) fn register_font_family_raw(
    raw: *mut sys::optics_ui,
    faces: &[FontFaceDesc<'_>],
    fallback: FontFamily,
) -> Result<FontFamily, Error> {
    if faces.is_empty() {
        return Err(Error::from_result(
            Error::Create,
            sys::optics_gfx_result::OPTICS_GFX_ERROR_INVALID_ARGUMENT,
        ));
    }
    let raw_faces: Vec<sys::optics_ui_font_face_desc> = faces
        .iter()
        .map(|f| sys::optics_ui_font_face_desc {
            bytes: f.bytes.as_ptr(),
            size: f.bytes.len(),
            face_index: f.face_index,
            weight: f.weight,
            italic: f.italic,
        })
        .collect();
    let desc = sys::optics_ui_font_family_desc {
        faces: raw_faces.as_ptr(),
        face_count: raw_faces.len(),
        fallback: fallback.raw(),
    };
    let mut out = sys::optics_ui_text_family::OPTICS_UI_TEXT_FAMILY_DEFAULT;
    // SAFETY: `raw` is a live `optics_ui*`; `raw_faces` outlives the synchronous
    // FFI call and the C engine copies all bytes before returning.
    let rc = unsafe { sys::optics_ui_register_font_family(raw, &desc, &mut out) };
    if rc != sys::optics_gfx_result::OPTICS_GFX_OK {
        return Err(Error::from_result(Error::Create, rc));
    }
    Ok(FontFamily::from_raw(out))
}

impl Ui {
    /// Create a headless context (no gfx device): immediate-mode logic,
    /// layout and snapshot publication run without a GPU. Activate a snapshot
    /// explicitly to use its geometry for headless interaction.
    pub fn headless() -> Result<Ui, Error> {
        Self::create(ptr::null_mut())
    }

    /// Wrap a live `ui*` you do not own as a borrowed (non-owning) view.
    /// The returned `Ui` does **not** destroy the context on drop — the
    /// owner (e.g. window, for its app context) stays in charge. Use this
    /// when a host hands you a live ui context (inside a start/setup
    /// callback) and you want the safe surface without taking ownership.
    ///
    /// # Safety
    /// `raw` must be a live `ui*` that remains valid for as long as the
    /// returned `Ui` (or any `&Ui` derived from it) is used, and must not
    /// be used through any other mutable view simultaneously.
    pub unsafe fn borrow_raw(raw: *mut sys::optics_ui) -> Ui {
        Ui {
            raw,
            borrowed: true,
            panic_on_duplicate_id: false,
        }
    }

    /// Register a custom typeface family from one or more in-memory TTF/OTF/TTC
    /// font faces (ADR-0208, ADR-0228). The engine validates and copies the font
    /// bytes so callers may drop their buffers immediately. Returned handles are
    /// generational and may be released via [`Self::unregister_font_family`].
    /// Glyphs not covered by the registered faces walk `fallback`, which may be
    /// a built-in family or any live custom family registered on this context.
    pub fn register_font_family(
        &mut self,
        faces: &[FontFaceDesc<'_>],
        fallback: FontFamily,
    ) -> Result<FontFamily, Error> {
        register_font_family_raw(self.raw, faces, fallback)
    }

    /// Convenience wrapper around [`Self::register_font_family`] for a single
    /// TTF/OTF font file with auto-inferred weight and style.
    pub fn register_font(
        &mut self,
        bytes: &[u8],
        fallback: FontFamily,
    ) -> Result<FontFamily, Error> {
        self.register_font_family(&[FontFaceDesc::new(bytes)], fallback)
    }

    /// Unregister a custom typeface family and release its font bytes and slot
    /// resources (ADR-0228). Passing a built-in or stale handle is a no-op.
    pub fn unregister_font_family(&mut self, family: FontFamily) {
        // SAFETY: `self.raw` is a live `optics_ui*`; `family` is a value type.
        unsafe { sys::optics_ui_unregister_font_family(self.raw, family.raw()) };
    }

    /// Create a context bound to an existing gfx device. The device is
    /// retained for the lifetime of the `Ui`. Use this to embed ui into
    /// an app that already manages its own gfx/Vulkan setup; pair with
    /// [`crate::Snapshot::submit`] inside your canvas envelope.
    ///
    /// # Safety
    /// `device` must be a live `optics_gfx_device` obtained from the gfx API and
    /// must remain valid until this `Ui` is dropped.
    pub unsafe fn with_device(device: *mut sys::optics_gfx_device) -> Result<Ui, Error> {
        Self::create(device)
    }

    fn create(device: *mut sys::optics_gfx_device) -> Result<Ui, Error> {
        let theme = Theme::dark();
        let desc = sys::optics_ui_desc {
            device,
            theme: &theme.0,
            ..Default::default()
        };
        let mut out: *mut sys::optics_ui = ptr::null_mut();
        // SAFETY: create copies the theme while it is live. out is a valid slot.
        let rc = unsafe { sys::optics_ui_create(&desc, &mut out) };
        if rc != sys::optics_gfx_result::OPTICS_GFX_OK || out.is_null() {
            return Err(Error::from_result(Error::Create, rc));
        }
        Ok(Ui {
            raw: out,
            borrowed: false,
            panic_on_duplicate_id: false,
        })
    }

    /// The context's resolved text-editing convention (ADR-0202).
    pub fn key_convention(&self) -> KeyConvention {
        // SAFETY: self.raw is live; the call only reads state.
        KeyConvention::from_raw(unsafe {
            sys::optics_ui_get_key_convention(self.raw as *const sys::optics_ui)
        })
    }

    /// Drain one semantic interaction feedback event, oldest first (ADR-0213).
    pub fn take_feedback(&mut self) -> Option<FeedbackEvent> {
        let mut raw = sys::optics_ui_feedback_event::default();
        if unsafe { sys::optics_ui_take_feedback(self.raw, &mut raw) } {
            Some(FeedbackEvent::from_raw(raw))
        } else {
            None
        }
    }

    /// Diagnostics and counters for the frame just built: which fixed
    /// resources overflowed ([`crate::Overflow`]), the first sibling id collision,
    /// arena and node-store usage. A correct UI reports
    /// `stats.overflow.is_empty() && stats.duplicate_count == 0`.
    pub fn stats(&self) -> Stats {
        let mut raw = sys::optics_ui_stats::default();
        // SAFETY: self.raw is live; the call only reads state into `raw`.
        let _ = unsafe { sys::optics_ui_get_stats(self.raw as *const sys::optics_ui, &mut raw) };
        Stats::from_raw(raw)
    }

    /// Deliver a drag-and-drop payload into the UI at the given position.
    pub fn deliver_drop(&mut self, payload: &str, pos: (f32, f32)) {
        let c = cstr(payload);
        let pt = sys::optics_gfx_point { x: pos.0, y: pos.1 };
        let opts = sys::optics_ui_deliver_drop_opts {
            payload: c.as_ptr(),
            len: payload.len(),
            pos: pt,
        };
        unsafe { sys::optics_ui_deliver_drop(self.raw, &opts) };
    }

    /// Register a vector icon on this context (deep-copied). Returns `None`
    /// for an empty icon or when the registry is full.
    pub fn register_icon(&mut self, icon: &VectorIcon) -> Option<IconId> {
        icon.register(self.raw)
    }

    /// Unregister a runtime icon; built-in or unknown ids are ignored. Do not
    /// call it while a frame still draws the icon.
    pub fn unregister_icon(&mut self, id: impl Into<IconId>) {
        // SAFETY: self.raw is live; C ignores unknown or built-in ids.
        unsafe { sys::optics_ui_icon_unregister(self.raw, id.into().raw()) };
    }

    /// Opt into fail-fast panics when a frame encounters duplicate sibling IDs
    /// (`stats().duplicate_count > 0`). Recommended in debug/test builds to
    /// catch missing `for_each` keys or `push_id` scopes immediately.
    pub fn set_panic_on_duplicate_id(&mut self, enabled: bool) {
        self.panic_on_duplicate_id = enabled;
    }

    /// Run one immediate-mode frame. The closure receives a [`Frame`] that
    /// borrows the context; widget calls on it build the tree, which is
    /// reconciled and laid out when the closure returns.
    pub fn frame<R>(
        &mut self,
        input: &Input,
        build: impl for<'frame> FnOnce(&mut Frame<'frame>) -> R,
    ) -> R {
        // SAFETY: self.raw is live; input outlives the call.
        unsafe { sys::optics_ui_begin(self.raw, input.as_raw()) };
        struct EndFrame(*mut sys::optics_ui);
        impl Drop for EndFrame {
            fn drop(&mut self) {
                // SAFETY: guard is confined to the owning Ui borrow.
                unsafe { sys::optics_ui_end(self.0) };
            }
        }
        let end = EndFrame(self.raw);
        // SAFETY: raw is live and inside a begin/end pair.
        let mut f = unsafe { Frame::from_raw(self.raw) };
        let out = build(&mut f);
        drop(end);
        if self.panic_on_duplicate_id {
            let stats = self.stats();
            assert!(
                stats.duplicate_count == 0,
                "optics-ui: {} duplicate sibling ID(s) detected in frame (first id=0x{:x}, parent=0x{:x}); use Frame::for_each, Frame::caller_scope, or Frame::push_id",
                stats.duplicate_count,
                stats.duplicate_id,
                stats.duplicate_parent_id,
            );
        }
        out
    }
    /// The raw context pointer, for reaching past the safe surface.
    pub fn as_raw(&mut self) -> *mut sys::optics_ui {
        self.raw
    }

    /// Set the device-pixel (HiDPI) scale. Layout, input, and
    /// [`Input::set_display_size`] stay in logical pixels; [`crate::Snapshot::submit`]
    /// scales the canvas transform so 1 logical pixel maps to `scale` device
    /// pixels and rasterises text crisply. Report the window-system scale here.
    pub fn set_scale(&mut self, scale: f32) {
        // SAFETY: raw is live.
        unsafe { sys::optics_ui_set_scale(self.raw, scale) };
    }

    /// Accessibility text scale — the OS "make text bigger" preference. A
    /// pure multiplier on every font-size token: glyphs, caret metrics, and
    /// every widget height derived from a font token grow together, so text
    /// scales without clipping. Orthogonal to [`Ui::set_scale`] (device
    /// pixels): a 1.25 text scale at 2x DPI renders 1.25x taller glyphs at
    /// the same 2x raster density. Pure-px geometry (padding, stroke widths)
    /// stays put. Non-finite and non-positive values are ignored. Default
    /// 1.0.
    pub fn set_text_scale(&mut self, factor: f32) {
        // SAFETY: raw is live.
        unsafe { sys::optics_ui_set_text_scale(self.raw, factor) };
    }

    /// The current accessibility text-scale factor (default 1.0).
    pub fn text_scale(&self) -> f32 {
        // SAFETY: raw is a live context; the call only reads state.
        unsafe { sys::optics_ui_text_scale(self.raw as *const sys::optics_ui) }
    }

    /// Set the BCP-47 language tag forwarded to the text shaper for OpenType
    /// `locl` glyph selection (e.g. `"zh-Hans"`, `"ja"`, `"en"`). Pass `None`
    /// to reset to the process-default locale.
    pub fn set_language(&mut self, bcp47: Option<&str>) {
        let c = bcp47.and_then(|s| CString::new(s).ok());
        let ptr = c.as_ref().map_or(std::ptr::null(), |s| s.as_ptr());
        // SAFETY: raw is live; ptr is either NULL or a valid NUL-terminated string.
        unsafe { sys::optics_ui_set_language(self.raw, ptr) };
    }

    /// The active explicit BCP-47 language tag, or `None` when using the default.
    pub fn language(&self) -> Option<&str> {
        // SAFETY: raw is live; returned pointer borrows from the text context.
        let ptr = unsafe { sys::optics_ui_language(self.raw as *const sys::optics_ui) };
        if ptr.is_null() {
            return None;
        }
        unsafe { std::ffi::CStr::from_ptr(ptr) }.to_str().ok()
    }

    /// Replace the active theme token set (e.g. light/dark) live.
    pub fn set_theme(&mut self, theme: Theme) {
        // SAFETY: raw is live; theme is a value type.
        unsafe { sys::optics_ui_set_theme(self.raw, theme.0) };
    }

    // ---- transient placement (host-side open/close, ADR-0060) --------------
    //
    // `Frame::place_open` / `Frame::place_close` / `Frame::place` cover the
    // common case of driving a transient popup from inside a frame. These
    // mirror the same calls on `Ui` so a host can open or dismiss a popup
    // outside a frame — e.g. from a keyboard handler that runs between
    // frames. The state is retained per id on the context, so a `close` here
    // is visible to the next frame's `Frame::place` / `Frame::place_is_open`.

    /// Open the transient place node keyed by `id` (retained until closed).
    /// Safe to call outside a frame; the body renders on the next
    /// [`Ui::frame`].
    pub fn place_open(&mut self, id: &str) {
        let c = cstr(id);
        // SAFETY: raw is live; c outlives the call.
        unsafe { sys::optics_ui_place_open(self.raw, c.as_ptr()) };
    }

    /// Close the transient place node keyed by `id`. Safe to call outside a
    /// frame.
    pub fn place_close(&mut self, id: &str) {
        let c = cstr(id);
        // SAFETY: raw is live; c outlives the call.
        unsafe { sys::optics_ui_place_close(self.raw, c.as_ptr()) };
    }

    /// Whether the transient place node keyed by `id` is currently open.
    /// Safe to call outside a frame.
    pub fn place_is_open(&mut self, id: &str) -> bool {
        let c = cstr(id);
        // SAFETY: raw is live; c outlives the call; read-only.
        unsafe { sys::optics_ui_place_is_open(self.raw as *const sys::optics_ui, c.as_ptr()) }
    }

    /// Whether an eased value (hover/active fade, …) was still in transit
    /// during the frame just built. An input-driven host that paints only on
    /// events should request one more frame while this holds, so animations
    /// settle to rest instead of freezing mid-fade when input stops. Valid
    /// after [`Ui::frame`] returns, until the next frame begins.
    pub fn anim_pending(&self) -> bool {
        // SAFETY: raw is a live context; the call only reads state.
        unsafe { sys::optics_ui_anim_pending(self.raw as *const sys::optics_ui) }
    }

    /// The damaged area of the frame just built as rectangles in UI-space,
    /// written into `out`.
    ///
    /// Returns the number of rectangles written. Every rectangle is covered and
    /// none is contained in another, so a host may scissor each one, hand the
    /// whole list to a per-plane damage hint, or — when its presentation API
    /// takes a single rectangle — union them itself with `Rect::union` at that
    /// boundary. There is deliberately no single-rect accessor: collapsing inside
    /// the producer would merge a status-chip tick and a dock spring into one
    /// nearly-full-output box before any consumer could use the set.
    ///
    /// When the damage needs more rectangles than `out` holds, the answer is a
    /// single covering rectangle in `out[0]` and the return value is `1`: a
    /// truncated list would leave stale pixels on screen, while over-covering
    /// only costs a hint. Pass an empty slice to ask for the count alone, which
    /// is how a caller sizes its buffer without guessing.
    pub fn damage_rects(&self, out: &mut [Rect]) -> usize {
        // The C contract's bound. A stack buffer keeps the query allocation-free;
        // the slice length decides how much of it the caller actually wants.
        const CAPACITY: usize = 64;
        let mut raw = [sys::optics_gfx_rect {
            x: 0.0,
            y: 0.0,
            w: 0.0,
            h: 0.0,
        }; CAPACITY];
        let capacity = out.len().min(CAPACITY);
        let count = unsafe {
            sys::optics_ui_damage_rects(
                self.raw as *const sys::optics_ui,
                &sys::optics_ui_damage_opts {
                    rects: if capacity == 0 {
                        std::ptr::null_mut()
                    } else {
                        raw.as_mut_ptr()
                    },
                    capacity: capacity as u32,
                },
            )
        } as usize;
        // The count is the true number the damage resolves to, which can exceed
        // what was written; only initialized slots may be copied out.
        let written = count.min(capacity);
        for (slot, source) in out.iter_mut().zip(raw.iter()).take(written) {
            *slot = Rect::from_raw(*source);
        }
        written
    }

    /// The semantic cursor shape requested by the topmost hovered control on
    /// the most recently built frame (ADR-0044). Defaults to [`CursorHint::Default`].
    pub fn cursor_hint(&self) -> CursorHint {
        // SAFETY: raw is a live context; the call only reads state.
        CursorHint::from_raw(unsafe {
            sys::optics_ui_get_cursor_hint(self.raw as *const sys::optics_ui)
        })
    }

    /// Set keyboard focus by widget key between frames.
    ///
    /// Returns false for an empty key. A non-empty key is resolved without
    /// checking widget existence. Use [`Frame::focus`] inside an ID scope.
    pub fn focus(&mut self, label: &str) -> bool {
        let c = cstr(label);
        // SAFETY: raw is live; `c` outlives the call.
        let id = unsafe { sys::optics_ui_current_id(self.raw, c.as_ptr()) };
        if id == 0 {
            return false;
        }
        // SAFETY: raw is live; `id` came from this context's own id stack.
        unsafe { sys::optics_ui_set_focus(self.raw, id) };
        true
    }

    /// Whether the widget built under `label` currently holds keyboard focus.
    ///
    /// `false` for an unresolvable label, which is also the honest answer for
    /// "nothing here is focused".
    pub fn is_focused(&self, label: &str) -> bool {
        let c = cstr(label);
        // SAFETY: raw is a live context; the call only reads state.
        let id = unsafe { sys::optics_ui_current_id(self.raw, c.as_ptr()) };
        if id == 0 {
            return false;
        }
        // SAFETY: raw is a live context; the call only reads state.
        unsafe { sys::optics_ui_focused(self.raw as *const sys::optics_ui, id) }
    }

    /// Release keyboard focus from whatever holds it.
    pub fn clear_focus(&mut self) {
        // SAFETY: raw is live; 0 is the documented "no widget" id.
        unsafe { sys::optics_ui_set_focus(self.raw, 0) };
    }

    /// Accessibility reduced-motion switch. While enabled, every eased value
    /// resolves to its target within one frame — no fades or slides — and
    /// [`Ui::anim_pending`] stays false. The host owns the policy (user
    /// preference); ui executes it. Default false.
    pub fn set_reduced_motion(&mut self, reduced: bool) {
        // SAFETY: raw is a live context.
        unsafe { sys::optics_ui_set_reduced_motion(self.raw, reduced) };
    }

    /// Whether reduced motion is currently enabled.
    pub fn reduced_motion(&self) -> bool {
        // SAFETY: raw is a live context; the call only reads state.
        unsafe { sys::optics_ui_reduced_motion(self.raw as *const sys::optics_ui) }
    }

    // ---- clipboard & IME (host side, ADR-0013) ----------------------------

    /// Caret rect of the focused text widget, in UI-space; zero-sized when no
    /// text widget is focused. The host forwards this to the platform IME
    /// (e.g. `zwp_text_input`) so the candidate window can position itself.
    ///
    /// This is *geometry* only: it says where the caret is, never whether it is
    /// painted this frame. [`Ui::caret_visible`] answers that.
    pub fn caret_rect(&self) -> Rect {
        // SAFETY: raw is a live context; the call only reads state.
        Rect::from_raw(unsafe { sys::optics_ui_caret_rect(self.raw) })
    }

    /// Current caret blink phase: `true` while the caret is in the visible half
    /// of its blink cycle (Optics ADR-0151).
    ///
    /// ui owns the blink clock because only ui can make it a *damage*
    /// signal. The clock advances once per build by `Input::dt_seconds`, so a
    /// host paced from the display pulse gets a display-sampled blink for free,
    /// and a host that skipped frames resumes on the phase it would have
    /// reached. A skin checks this before drawing the caret; the host never has
    /// to model a blink at all.
    ///
    /// Always `true` while an IME composition is in progress — frames are
    /// event-driven then, and a blink would freeze mid-composition.
    pub fn caret_visible(&self) -> bool {
        // SAFETY: raw is a live context; the call only reads state.
        unsafe { sys::optics_ui_caret_visible(self.raw as *const sys::optics_ui) }
    }

    /// Override the caret blink period in seconds (Optics ADR-0151).
    ///
    /// `period <= 0` (or a non-finite value) *disables* the blink: the caret
    /// stays solid and ui reports no caret damage at all, which is how
    /// reduced motion is expressed. Use [`crate::DEFAULT_CARET_BLINK_PERIOD_S`] to
    /// restore the library default, since there is no separate "reset" call.
    ///
    /// Accessibility preference is host policy, so the host decides; ui
    /// executes.
    pub fn set_caret_blink(&mut self, period_seconds: f32) {
        // SAFETY: raw is live; the value is a plain float.
        unsafe { sys::optics_ui_set_caret_blink(self.raw, period_seconds) };
    }

    /// `true` when the caret's blink phase differs from the phase the last
    /// activated snapshot put on screen (Optics ADR-0151).
    ///
    /// This is the host's whole caret-damage contract: forward it to the frame
    /// pacer as "one frame is owed", and never model a blink yourself.
    /// Comparing against the *presented* phase rather than the last built one is
    /// what makes a skipped frame keep its flip pending instead of dropping it,
    /// and it is why a host cannot derive this from [`Ui::caret_visible`] alone
    /// (that is only the current phase, with no memory of what reached the
    /// display).
    ///
    /// `false` when no caret is focused: a phase flip nobody can see is not
    /// damage. Read between the frame build and the next one.
    pub fn caret_flip_pending(&self) -> bool {
        // SAFETY: raw is a live context; the call only reads state.
        unsafe { sys::optics_ui_caret_flip_pending(self.raw as *const sys::optics_ui) }
    }

    /// `true` when a caret blink clock is running: a text widget holds focus and
    /// the blink is enabled (Optics ADR-0151).
    ///
    /// Distinct from [`Ui::caret_flip_pending`], and the two are not
    /// interchangeable. The clock only advances inside a build (it integrates
    /// `Input::dt_seconds`), so a host that stopped producing frames could never
    /// observe the next flip — the caret would freeze mid-blink. This level
    /// therefore tells the pacer to keep its *low idle tick* alive; it does not
    /// ask for a paint, and it must not buy the active-rate cadence. The paint
    /// is owed separately, by the frame on which the flip lands.
    pub fn caret_clock_live(&self) -> bool {
        // SAFETY: raw is a live context; the call only reads state.
        unsafe { sys::optics_ui_caret_clock_live(self.raw as *const sys::optics_ui) }
    }

    /// Place text on the system clipboard (via the host clipboard interface, if
    /// one was supplied to the context). No-op otherwise.
    pub fn copy(&mut self, text: &str) {
        let opts = sys::optics_ui_copy_opts {
            utf8: text.as_ptr() as *const c_char,
            len: text.len(),
        };
        // SAFETY: raw is live; text/len describe a valid byte range.
        unsafe { sys::optics_ui_copy(self.raw, &opts) };
    }

    /// Bind the next [`Ui::paste`] to the focused widget and ask the host
    /// for clipboard text. Replaces any outstanding request.
    pub fn request_paste(&mut self) {
        // SAFETY: raw is live.
        unsafe { sys::optics_ui_request_paste(self.raw) };
    }

    /// Queue clipboard text for this frame or the next. A requested paste
    /// is discarded if focus has moved. Direct delivery goes to the current
    /// editor. Empty text cancels delivery.
    pub fn paste(&mut self, text: &str) {
        let opts = sys::optics_ui_paste_opts {
            utf8: text.as_ptr() as *const c_char,
            len: text.len(),
        };
        // SAFETY: raw is live; text/len describe a valid byte range.
        unsafe { sys::optics_ui_paste(self.raw, &opts) };
    }
}

impl Drop for Ui {
    fn drop(&mut self) {
        if self.borrowed {
            return; // the owner (e.g. window) destroys the context
        }
        // SAFETY: raw was created by optics_ui_create and not yet destroyed.
        unsafe { sys::optics_ui_release(self.raw) };
    }
}
