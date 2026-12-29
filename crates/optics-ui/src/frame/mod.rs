mod layout;
mod textedit;
mod widgets;

pub use layout::{FlexBuilder, GridBuilder, StackBuilder};
pub use textedit::TextBuf;

use crate::context::register_font_family_raw;
use crate::{
    AnnouncementPriority, CursorHint, CursorPolicy, DndDropInfo, Error, FeedbackEvent,
    FontFaceDesc, FontFamily, KeyConvention, NodeMotion, Rect, Response, TextMetrics, Theme, Ui,
    cstr, sys,
};
use std::ffi::CString;
use std::os::raw::c_char;
use std::ptr;

/// Builder handle valid only for the duration of one frame. It borrows the
/// context and must not escape the frame closure. Independent frame scopes
/// cannot exchange their handles:
/// ```compile_fail
/// use optics_ui::{Ui, Input};
/// let mut a = Ui::headless().unwrap();
/// let mut b = Ui::headless().unwrap();
/// a.frame(&Input::default(), |fa| {
///     b.frame(&Input::default(), |fb| std::mem::swap(fa, fb));
/// });
/// ```
pub struct Frame<'frame> {
    ui: *mut sys::optics_ui,
    _scope: std::marker::PhantomData<&'frame mut &'frame ()>,
}

impl<'frame> Frame<'frame> {
    /// Wrap a raw `ui` that the caller has already `optics_ui_begin`'d. Used by
    /// `optics-app`, whose host owns the begin/end envelope.
    ///
    /// # Safety
    /// `ui` must be a live context currently inside a `optics_ui_begin` /
    /// `optics_ui_end` pair, and the returned `Frame` must not outlive it.
    pub unsafe fn from_raw(ui: *mut sys::optics_ui) -> Frame<'frame> {
        Frame {
            ui,
            _scope: std::marker::PhantomData,
        }
    }

    /// The raw context pointer, for widgets not yet wrapped here.
    pub fn as_raw(&mut self) -> *mut sys::optics_ui {
        self.ui
    }

    /// The context's resolved text-editing convention (ADR-0202). Read it to
    /// bind app shortcuts on the same modifier text editing uses.
    pub fn key_convention(&self) -> KeyConvention {
        // SAFETY: ui is live inside a frame; the call only reads state.
        KeyConvention::from_raw(unsafe { sys::optics_ui_get_key_convention(self.ui) })
    }

    /// The active theme token set for this frame. Use it to pick colours that
    /// stay correct when the app runs in light or dark mode.
    pub fn theme(&self) -> Theme {
        // SAFETY: ui is live inside a frame; optics_ui_get_theme only reads state.
        Theme(unsafe { sys::optics_ui_get_theme(self.ui) })
    }

    /// Replace the active theme token set for subsequent widgets in this frame.
    pub fn set_theme(&mut self, theme: Theme) {
        // SAFETY: ui is live inside a frame; theme is a value type.
        unsafe { sys::optics_ui_set_theme(self.ui, theme.0) };
    }

    /// Accessibility text scale — a pure multiplier on theme font-size tokens
    /// (same contract as [`Ui::set_text_scale`]). Exposed on `Frame` so a build
    /// loop driven through `optics-app` can apply a persisted preference once
    /// per frame without retaining a raw `Ui` handle.
    pub fn set_text_scale(&mut self, factor: f32) {
        // SAFETY: ui is live inside a frame; the scalar is validated by C.
        unsafe { sys::optics_ui_set_text_scale(self.ui, factor) };
    }

    /// Accessibility reduced-motion policy (same contract as
    /// [`Ui::set_reduced_motion`]): eased values settle in one frame when true.
    pub fn set_reduced_motion(&mut self, reduced: bool) {
        // SAFETY: ui is live inside a frame; C executes the policy.
        unsafe { sys::optics_ui_set_reduced_motion(self.ui, reduced) };
    }

    /// Override the caret blink period in seconds (same contract as
    /// [`Ui::set_caret_blink`]): `period <= 0.0` disables the blink without a
    /// separate reset verb.
    pub fn set_caret_blink(&mut self, period_seconds: f32) {
        // SAFETY: ui is live inside a frame; C validates the scalar.
        unsafe { sys::optics_ui_set_caret_blink(self.ui, period_seconds) };
    }

    /// Set the BCP-47 language tag forwarded to the text shaper for OpenType
    /// `locl` glyph selection (e.g. `"zh-Hans"`, `"ja"`, `"en"`). Calling with
    /// the already-active tag is a zero-cost no-op.
    pub fn set_language(&mut self, bcp47: Option<&str>) {
        let c = bcp47.and_then(|s| CString::new(s).ok());
        let ptr = c.as_ref().map_or(std::ptr::null(), |s| s.as_ptr());
        // SAFETY: ui is live inside a frame; ptr is NULL or NUL-terminated.
        unsafe { sys::optics_ui_set_language(self.ui, ptr) };
    }

    /// Frame-scoped opacity switch (0..1, clamped; default 1.0): the single
    /// fade knob for enter/exit motion. Every node built while an opacity is
    /// in effect carries it as a build-time stamp, and emission bakes it into
    /// each draw command's colour alpha — rects, borders, text, icons, host
    /// images and scrollbars fade together, with no per-colour work by the
    /// caller. The switch resets to 1.0 at every frame begin, so a forgotten
    /// restore cannot dim the next frame; within a frame, set it back after
    /// building the faded subtree.
    pub fn set_opacity(&mut self, opacity: f32) {
        // SAFETY: ui is live inside a frame.
        unsafe { sys::optics_ui_set_opacity(self.ui, opacity) };
    }

    /// The opacity currently applied to built widgets.
    pub fn opacity(&self) -> f32 {
        // SAFETY: ui is live inside a frame; the call only reads state.
        unsafe { sys::optics_ui_opacity(self.ui as *const sys::optics_ui) }
    }

    /// Intersect every node built until [`Frame::clip_end`] with `rect`.
    ///
    /// This is the scoped clip for chrome overlays whose children are placed
    /// absolutely (and therefore escape their parent's flow viewport). The
    /// clip is a build-time stamp: it follows a placed node into its band and
    /// clips its paint, snapshot/hit region, and descendants. Nested calls
    /// intersect; the stack resets at every frame. Always pair with
    /// [`Frame::clip_end`].
    pub fn clip_begin(&mut self, rect: Rect) {
        let opts = sys::optics_ui_clip_opts {
            rect: rect.to_raw(),
        };
        // SAFETY: ui is live inside a frame; opts is a value type.
        unsafe { sys::optics_ui_clip_begin(self.ui, &opts) };
    }

    /// Pop the innermost [`Frame::clip_begin`] scope.
    pub fn clip_end(&mut self) {
        // SAFETY: ui is live inside a frame.
        unsafe { sys::optics_ui_clip_end(self.ui) };
    }

    /// Register a custom typeface family from within an active frame (ADR-0208).
    /// Parity with [`Ui::register_font_family`] and [`Self::register_icon`].
    pub fn register_font_family(
        &mut self,
        faces: &[FontFaceDesc<'_>],
        fallback: FontFamily,
    ) -> Result<FontFamily, Error> {
        register_font_family_raw(self.ui, faces, fallback)
    }

    /// Convenience wrapper around [`Self::register_font_family`] for a single
    /// TTF/OTF font file.
    pub fn register_font(
        &mut self,
        bytes: &[u8],
        fallback: FontFamily,
    ) -> Result<FontFamily, Error> {
        self.register_font_family(&[FontFaceDesc::new(bytes)], fallback)
    }

    /// Unregister a custom typeface family from within an active frame (ADR-0228).
    /// Parity with [`Ui::unregister_font_family`].
    pub fn unregister_font_family(&mut self, family: FontFamily) {
        // SAFETY: ui is live inside a frame; family is a value type.
        unsafe { sys::optics_ui_unregister_font_family(self.ui, family.raw()) };
    }

    /// Set the typeface family for subsequently built widgets in this frame.
    /// Set it, build the widgets that need another voice, then set it back —
    /// the same pattern as [`Frame::set_theme`].
    pub fn set_text_family(&mut self, family: FontFamily) {
        // SAFETY: ui is live inside a frame; family is a value type.
        unsafe { sys::optics_ui_set_text_family(self.ui, family.raw()) };
    }

    /// The typeface family currently applied to built widgets.
    pub fn text_family(&self) -> FontFamily {
        // SAFETY: ui is live inside a frame; the call only reads state.
        FontFamily::from_raw(unsafe {
            sys::optics_ui_get_text_family(self.ui as *const sys::optics_ui)
        })
    }

    /// Set keyboard focus by key in the current ID scope.
    ///
    /// Call once before building the target widget to let it receive input
    /// immediately. Like [`Ui::focus`], this returns false for an empty key
    /// and can resolve a named widget before its first frame.
    pub fn focus(&mut self, id: &str) -> bool {
        // SAFETY: the frame exclusively borrows this live context. The
        // temporary view is dropped before any further use of the frame.
        unsafe { Ui::borrow_raw(self.ui) }.focus(id)
    }

    /// Push an ID seed string onto the UI's ID generator stack.
    pub fn push_id(&mut self, seed: &str) {
        let c = cstr(seed);
        // SAFETY: ui is live for the frame.
        unsafe { sys::optics_ui_push_id(self.ui, c.as_ptr()) };
    }

    /// Push an allocation-free integer scope for repeated data rows.
    pub fn push_id_int(&mut self, seed: i64) {
        // SAFETY: ui is live and the integer is copied by value.
        unsafe { sys::optics_ui_push_id_int(self.ui, seed) };
    }

    /// Pop the most recent [`Self::push_id`].
    pub fn pop_id(&mut self) {
        // SAFETY: ui is live for the frame.
        unsafe { sys::optics_ui_pop_id(self.ui) };
    }

    /// Run `body` inside a deterministic ID scope derived from the Rust callsite
    /// `(file, line, column)` via `#[track_caller]`. Zero heap allocations.
    #[track_caller]
    pub fn caller_scope<R>(&mut self, body: impl FnOnce(&mut Frame<'_>) -> R) -> R {
        let loc = std::panic::Location::caller();
        let mut h: u64 = 14695981039346656037;
        for b in loc.file().as_bytes() {
            h ^= u64::from(*b);
            h = h.wrapping_mul(1099511628211);
        }
        for v in [loc.line(), loc.column()] {
            for b in v.to_le_bytes() {
                h ^= u64::from(b);
                h = h.wrapping_mul(1099511628211);
            }
        }
        struct PopIdGuard(*mut sys::optics_ui);
        impl Drop for PopIdGuard {
            fn drop(&mut self) {
                // SAFETY: paired with push_id_int inside the live frame.
                unsafe { sys::optics_ui_pop_id(self.0) };
            }
        }
        self.push_id_int(h as i64);
        let _guard = PopIdGuard(self.ui);
        body(self)
    }

    /// Iterate a dynamic collection with an explicit, mandatory stable key.
    /// Each item's `body` runs inside a hashed integer ID scope so insertions,
    /// removals, and reorders preserve retained widget state without manual
    /// `push_id` / `pop_id` boilerplate.
    pub fn for_each<I, K, F>(&mut self, items: I, mut key: impl FnMut(&I::Item) -> K, mut body: F)
    where
        I: IntoIterator,
        K: std::hash::Hash,
        F: FnMut(&mut Frame<'_>, I::Item),
    {
        struct FnvHasher(u64);
        impl std::hash::Hasher for FnvHasher {
            fn finish(&self) -> u64 {
                self.0
            }
            fn write(&mut self, bytes: &[u8]) {
                for &b in bytes {
                    self.0 ^= u64::from(b);
                    self.0 = self.0.wrapping_mul(1099511628211);
                }
            }
        }
        struct PopIdGuard(*mut sys::optics_ui);
        impl Drop for PopIdGuard {
            fn drop(&mut self) {
                // SAFETY: paired with push_id_int inside the live frame.
                unsafe { sys::optics_ui_pop_id(self.0) };
            }
        }
        for item in items {
            let k = key(&item);
            let mut hasher = FnvHasher(14695981039346656037);
            k.hash(&mut hasher);
            self.push_id_int(std::hash::Hasher::finish(&hasher) as i64);
            let _guard = PopIdGuard(self.ui);
            body(self, item);
        }
    }

    /// Subtree memoization: skip executing `body` when `version` and ambient
    /// context (theme, scale, opacity, control cursor policy) match the previous
    /// capture and no pointer/focus/active/animation state targets the subtree.
    ///
    /// Returns `true` when `body` ran (cache miss) and `false` when the
    /// retained subtree was replayed directly with zero heap allocations
    /// (cache hit).
    pub fn memo(&mut self, id: &str, version: u64, body: impl FnOnce(&mut Frame<'_>)) -> bool {
        self.memo_forced(id, version, false, body)
    }

    /// Like [`Self::memo`], with an explicit `force_rebuild` bypass flag.
    pub fn memo_forced(
        &mut self,
        id: &str,
        version: u64,
        force_rebuild: bool,
        body: impl FnOnce(&mut Frame<'_>),
    ) -> bool {
        let c = cstr(id);
        let opts = sys::optics_ui_memo_opts {
            id: c.as_ptr(),
            label: ptr::null(),
            version,
            force_rebuild,
        };
        // SAFETY: ui is live for the frame; opts.id lives across the call.
        let rebuilt = unsafe { sys::optics_ui_memo_begin(self.ui, &opts) };
        if rebuilt {
            struct MemoEndGuard(*mut sys::optics_ui);
            impl Drop for MemoEndGuard {
                fn drop(&mut self) {
                    // SAFETY: paired with optics_ui_memo_begin returning true.
                    unsafe { sys::optics_ui_memo_end(self.0) };
                }
            }
            let _guard = MemoEndGuard(self.ui);
            body(self);
        }
        rebuilt
    }

    /// Read the eased `(hover_t, active_t)` progress of the retained node named
    /// `id` in the current ID scope (returns zeros before the node exists).
    /// Observing a node's motion opts it into hover easing even when the active
    /// theme leaves `bg_hover` transparent.
    #[must_use]
    pub fn motion(&mut self, id: &str) -> NodeMotion {
        let c = cstr(id);
        // SAFETY: ui is live for the frame; c is NUL-terminated for the call.
        NodeMotion::from_raw(unsafe { sys::optics_ui_node_motion_get(self.ui, c.as_ptr()) })
    }

    /// Ease a retained scalar keyed by `id` toward `target` using frame-rate-
    /// independent exponential damping (`rate` in `1/s`). Honours
    /// `reduced_motion`, marks `anim_pending` while moving, snaps directly to
    /// `target` on first observation, and is garbage-collected automatically
    /// once no longer queried.
    #[must_use]
    pub fn approach(&mut self, id: &str, target: f32, rate: f32) -> f32 {
        let c = cstr(id);
        // SAFETY: ui is live for the frame; c is NUL-terminated for the call.
        unsafe { sys::optics_ui_approach(self.ui, c.as_ptr(), target, rate) }
    }

    /// Pending motion or tooltip dwell so far. Query [`crate::Ui::anim_pending`]
    /// after the build for the final scheduling decision.
    #[must_use]
    pub fn anim_pending(&self) -> bool {
        // SAFETY: ui is live for the frame.
        unsafe { sys::optics_ui_anim_pending(self.ui as *const sys::optics_ui) }
    }

    /// Whether accessibility reduced-motion mode is active.
    #[must_use]
    pub fn reduced_motion(&self) -> bool {
        // SAFETY: ui is live for the frame.
        unsafe { sys::optics_ui_reduced_motion(self.ui as *const sys::optics_ui) }
    }

    /// Shape `text` with the active theme font and return its logical extent.
    /// This is the same measurement seam used by ui widgets during their
    /// intrinsic-size pass.
    pub fn measure_text(&self, text: &str, size: f32) -> TextMetrics {
        let text = cstr(text);
        let opts = sys::optics_ui_text_measure_opts {
            utf8: text.as_ptr(),
            size_px: size.max(1.0),
            weight: 0.0,
        };
        // SAFETY: ui is live for this frame; opts.utf8 is a NUL-terminated
        // string that outlives the call.
        TextMetrics::from_raw(unsafe { sys::optics_ui_text_measure(self.ui, &opts) })
    }

    // ---- clipboard & IME (app-owned editing surfaces) -----------------

    /// Place text on the system clipboard (via the host clipboard
    /// interface, if one was supplied). No-op otherwise.
    pub fn copy(&mut self, text: &str) {
        let opts = sys::optics_ui_copy_opts {
            utf8: text.as_ptr() as *const c_char,
            len: text.len(),
        };
        // SAFETY: ui is live inside a frame; text/len describe a valid range.
        unsafe { sys::optics_ui_copy(self.ui, &opts) };
    }

    /// Ask the host for clipboard text. The payload is delivered into
    /// ui's paste queue (same frame or a later one, platform-dependent);
    /// drain it with [`Frame::take_paste`].
    pub fn request_paste(&mut self) {
        // SAFETY: ui is live inside a frame.
        unsafe { sys::optics_ui_request_paste(self.ui) };
    }

    /// Drain a pending paste payload (one-shot). For app-owned editing
    /// surfaces that render text outside ui widgets; ui text widgets
    /// consume their own paste internally, so only call this while the
    /// app's own surface is the paste target.
    pub fn take_paste(&mut self) -> Option<String> {
        let probe = sys::optics_ui_take_paste_opts {
            dst: std::ptr::null_mut(),
            cap: 0,
        };
        // SAFETY: ui is live; null dst queries pending byte length without consuming.
        let pending = unsafe { sys::optics_ui_take_paste(self.ui, &probe) } as usize;
        if pending == 0 {
            return None;
        }
        let mut buf = vec![0u8; pending + 1];
        let opts = sys::optics_ui_take_paste_opts {
            dst: buf.as_mut_ptr() as *mut c_char,
            cap: buf.len() as u32,
        };
        // SAFETY: ui is live; buf is writable for buf.len() bytes.
        let n = unsafe { sys::optics_ui_take_paste(self.ui, &opts) };
        if n == 0 {
            return None;
        }
        buf.truncate(n as usize);
        // The payload is host-supplied clipboard text; a non-UTF-8 payload
        // is not a paste we can use.
        String::from_utf8(buf).ok()
    }

    /// Current logical -> device pixel scale configured on this UI context.
    #[inline]
    pub fn scale(&self) -> f32 {
        // SAFETY: ui is live inside a frame.
        unsafe { sys::optics_ui_scale(self.ui) }
    }

    /// True while any transient overlay (popup menu, dropdown, modal) is open.
    #[inline]
    pub fn has_open_overlay(&self) -> bool {
        // SAFETY: ui is live inside a frame.
        unsafe { sys::optics_ui_has_open_overlay(self.ui) }
    }

    /// Queue a live-region announcement (ADR-0191). The host drains it once
    /// per frame through `optics_ui_take_announcement`; the library never
    /// emits a platform event itself.
    pub fn announce(&mut self, text: &str, priority: AnnouncementPriority) {
        let c = cstr(text);
        let opts = sys::optics_ui_announce_opts {
            text: c.as_ptr(),
            priority: match priority {
                AnnouncementPriority::Polite => {
                    sys::optics_ui_announcement_priority::OPTICS_UI_ANNOUNCEMENT_POLITE
                }
                AnnouncementPriority::Assertive => {
                    sys::optics_ui_announcement_priority::OPTICS_UI_ANNOUNCEMENT_ASSERTIVE
                }
            },
        };
        unsafe { sys::optics_ui_announce(self.ui, &opts) };
    }

    /// Queue a semantic or custom interaction feedback cue (ADR-0213).
    pub fn emit_feedback(&mut self, event: FeedbackEvent) {
        let opts = sys::optics_ui_feedback_opts {
            kind: event.kind.to_raw(),
            id: event.id,
            role: event.role.to_raw(),
            tag: event.tag,
            value: event.value,
        };
        unsafe { sys::optics_ui_emit_feedback(self.ui, &opts) };
    }

    pub fn response(&self) -> Response {
        Response::from_raw(unsafe { sys::optics_ui_get_response(self.ui as *const sys::optics_ui) })
    }

    pub fn consume_key(&mut self, key: i32) {
        unsafe { sys::optics_ui_consume_key(self.ui, key) };
    }

    pub fn dnd_source(&mut self, id: &str, text: &str, actions: u32) -> bool {
        let c_id = cstr(id);
        let raw_id = unsafe { sys::optics_ui_current_id(self.ui, c_id.as_ptr()) };
        let c_text = cstr(text);
        let desc = sys::optics_ui_dnd_source_desc {
            id: raw_id,
            text: c_text.as_ptr(),
            text_len: text.len(),
            actions,
            preview_rect: sys::optics_gfx_rect {
                x: 0.0,
                y: 0.0,
                w: 0.0,
                h: 0.0,
            },
        };
        unsafe { sys::optics_ui_dnd_source(self.ui, &desc) }
    }

    pub fn dnd_drop_target(&mut self, id: &str, accepted_actions: u32) -> Option<DndDropInfo> {
        let c_id = cstr(id);
        let raw_id = unsafe { sys::optics_ui_current_id(self.ui, c_id.as_ptr()) };
        let mut info = sys::optics_ui_dnd_drop_info {
            is_hovered: false,
            is_dropped: false,
            drop_pos: sys::optics_gfx_point { x: 0.0, y: 0.0 },
            action: 0,
        };
        let dnd_opts = sys::optics_ui_dnd_drop_target_opts {
            id: raw_id,
            accepted_actions,
            out_info: &mut info,
        };
        let hit = unsafe { sys::optics_ui_dnd_drop_target(self.ui, &dnd_opts) };
        if hit || info.is_hovered || info.is_dropped {
            let payload = if info.is_dropped {
                let mut buf = [0u8; 1024];
                let take_opts = sys::optics_ui_take_drop_opts {
                    dst: buf.as_mut_ptr() as *mut std::os::raw::c_char,
                    cap: buf.len() as u32,
                };
                let len = unsafe { sys::optics_ui_take_drop(self.ui, &take_opts) };
                if len > 0 {
                    Some(String::from_utf8_lossy(&buf[..len as usize]).into_owned())
                } else {
                    None
                }
            } else {
                None
            };
            Some(DndDropInfo {
                is_hovered: info.is_hovered,
                is_dropped: info.is_dropped,
                action: info.action,
                payload,
            })
        } else {
            None
        }
    }

    /// Set the default hover cursor for subsequent controls on this context.
    /// The policy persists across frames. [`CursorPolicy::Auto`] restores the hand.
    /// Links, explicit row cursors, text fields and drag hints keep their own cursors.
    pub fn set_control_cursor_policy(&mut self, policy: CursorPolicy) {
        // SAFETY: the frame borrows a live context and the policy is passed by value.
        unsafe { sys::optics_ui_set_control_cursor_policy(self.ui, policy.raw()) };
    }

    pub fn set_cursor_hint(&mut self, hint: CursorHint) {
        unsafe { sys::optics_ui_set_cursor_hint(self.ui, hint.raw()) };
    }
}
