//! Safe Rust bindings to **ui** — a retained scene graph with a declarative
//! frame protocol and compositional [`optics_gfx::DisplayList`] viewports,
//! publishing immutable snapshots to Vulkan/CPU canvases.
//!
//! Three ways in, lowest to highest level:
//!
//! 1. **Headless** ([`Ui::headless`]) — logic/layout/interaction with no GPU.
//! 2. **Embedded** ([`Ui::with_device`] + [`Snapshot::submit`]) — you own a gfx
//!    device and canvas; ui draws the UI into your frame. This is the
//!    seam for putting UI inside an existing gfx/Vulkan app.
//! 3. **Windowed** — use the `optics-app` crate, which owns the window,
//!    device, and event loop and hands you a [`Frame`] each frame.
//!
//! ```no_run
//! let mut ui = optics_ui::Ui::headless().unwrap();
//! let input = optics_ui::Input::default();
//! ui.frame(&input, |f| {
//!     f.column().show(|f| {
//!         f.label("Settings");
//!         let mut wrap = true;
//!         f.checkbox("Wrap", &mut wrap);
//!         if f.button("Save") { /* ... */ }
//!     });
//! });
//! ```

#![deny(rust_2018_idioms)]

use std::ffi::CString;
use std::os::raw::c_char;
use std::ptr;

/// The 2D vector canvas and Vulkan rendering foundation (`CornerRadii`, etc.).
pub use optics_gfx as gfx;

/// Raw-bindings escape hatch (see the `gfx` crate's note). Kept `pub`
/// deliberately as the one documented unsafe escape hatch.
pub use optics_ui_sys as sys;

/// The caret blink period ui applies when a context does not override it
/// (Optics ADR-0151): one full on/off cycle, so a 530 ms half-cycle — the
/// cadence X11, Win32, AppKit and GTK converged on.
///
/// Mirrors `OPTICS_UI_CARET_BLINK_PERIOD_S` in ui's internal header. It is exposed
/// because "restore the default blink" has no entry point: [`Ui::set_caret_blink`]
/// spells "no blink" as `period <= 0`, so a host that disabled the blink for an
/// accessibility preference must name a period to bring it back. Without this
/// constant every such host would hardcode the number and silently drift from
/// the library.
pub const DEFAULT_CARET_BLINK_PERIOD_S: f32 = 1.06;

/// Owned immutable visual publication. It may outlive its source UI.
pub struct Snapshot {
    raw: *mut sys::optics_ui_scene_snapshot,
}

impl Snapshot {
    pub fn generation(&self) -> u64 {
        // SAFETY: self owns a live snapshot.
        unsafe { sys::optics_ui_snapshot_generation(self.raw) }
    }

    /// Take a second owner of this snapshot.
    ///
    /// `optics_ui_snapshot_retain` refcounts, but the Rust handle models a single
    /// owner, so a caller that needs to keep one scene *and* hand it to
    /// `activate`/`submit` — a host caching a last-good scene, for instance —
    /// had no way to express it. Without this the only options were to copy the
    /// display list or to give up the reference, and giving it up is exactly
    /// what a fallback scene must not do.
    ///
    /// Both handles must be dropped independently; each releases one reference.
    #[must_use]
    pub fn retain(&self) -> Snapshot {
        // SAFETY: self owns a live snapshot; retain is atomic and returns the
        // same pointer, which the new owner releases in its own Drop.
        let raw = unsafe { sys::optics_ui_snapshot_retain(self.raw) };
        Snapshot { raw }
    }

    /// Execute this snapshot inside an open Canvas session.
    ///
    /// # Safety
    /// `canvas` must be live, exclusively writable, and inside an open session
    /// on the device that owns any GPU resources captured by this snapshot.
    pub unsafe fn submit(&self, canvas: *mut sys::optics_gfx_canvas) -> Result<(), Error> {
        // SAFETY: caller guarantees the canvas state; self retains the snapshot.
        let rc = unsafe { sys::optics_ui_snapshot_submit(self.raw, canvas) };
        if rc != sys::optics_gfx_result::OPTICS_GFX_OK {
            return Err(Error::from_result(Error::Render, rc));
        }
        Ok(())
    }

    /// Walk this immutable snapshot's semantic accessibility tree in pre-order.
    #[must_use]
    pub fn accessibility_nodes(&self) -> Vec<A11yNode> {
        unsafe extern "C" fn visit(
            s: *const sys::optics_ui_semantics,
            bounds: sys::optics_gfx_rect,
            id: sys::optics_ui_id,
            parent: sys::optics_ui_id,
            user: *mut std::os::raw::c_void,
        ) {
            if s.is_null() || user.is_null() {
                return;
            }
            let out = unsafe { &mut *(user as *mut Vec<A11yNode>) };
            let sem = unsafe { &*s };
            let opt_str = |ptr: *const std::os::raw::c_char| -> Option<String> {
                if ptr.is_null() {
                    None
                } else {
                    Some(
                        unsafe { std::ffi::CStr::from_ptr(ptr) }
                            .to_string_lossy()
                            .into_owned(),
                    )
                }
            };
            out.push(A11yNode {
                id,
                parent,
                role: A11yRole::from_raw(sem.role),
                name: opt_str(sem.name),
                value: opt_str(sem.value),
                description: opt_str(sem.description),
                flags: sem.flags,
                bounds: Rect {
                    x: bounds.x,
                    y: bounds.y,
                    w: bounds.w,
                    h: bounds.h,
                },
            });
        }

        let mut nodes = Vec::new();
        // SAFETY: `self.raw` is a live snapshot and `nodes` outlives the synchronous walk.
        unsafe {
            sys::optics_ui_snapshot_accessibility_walk(
                self.raw,
                Some(visit),
                (&mut nodes as *mut Vec<A11yNode>).cast(),
            );
        }
        nodes
    }
}

/// Semantic role of one accessibility tree node.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum A11yRole {
    None,
    Group,
    Label,
    Button,
    Checkbox,
    Slider,
    Disclosure,
    ScrollArea,
    TextField,
    TextArea,
    Menu,
    Radio,
    Dialog,
    Progress,
    Table,
    Row,
    MenuItem,
    Link,
    ColumnHeader,
    Tree,
    TreeItem,
}

impl A11yRole {
    /// Convert from the raw C `optics_ui_role` discriminant.
    #[must_use]
    pub fn from_raw(role: sys::optics_ui_role) -> Self {
        use sys::optics_ui_role as R;
        match role {
            R::OPTICS_UI_ROLE_GROUP => Self::Group,
            R::OPTICS_UI_ROLE_LABEL => Self::Label,
            R::OPTICS_UI_ROLE_BUTTON => Self::Button,
            R::OPTICS_UI_ROLE_CHECKBOX => Self::Checkbox,
            R::OPTICS_UI_ROLE_SLIDER => Self::Slider,
            R::OPTICS_UI_ROLE_DISCLOSURE => Self::Disclosure,
            R::OPTICS_UI_ROLE_SCROLLAREA => Self::ScrollArea,
            R::OPTICS_UI_ROLE_TEXTFIELD => Self::TextField,
            R::OPTICS_UI_ROLE_TEXTAREA => Self::TextArea,
            R::OPTICS_UI_ROLE_MENU => Self::Menu,
            R::OPTICS_UI_ROLE_RADIO => Self::Radio,
            R::OPTICS_UI_ROLE_DIALOG => Self::Dialog,
            R::OPTICS_UI_ROLE_PROGRESS => Self::Progress,
            R::OPTICS_UI_ROLE_TABLE => Self::Table,
            R::OPTICS_UI_ROLE_ROW => Self::Row,
            R::OPTICS_UI_ROLE_MENUITEM => Self::MenuItem,
            R::OPTICS_UI_ROLE_LINK => Self::Link,
            R::OPTICS_UI_ROLE_COLUMN_HEADER => Self::ColumnHeader,
            R::OPTICS_UI_ROLE_TREE => Self::Tree,
            R::OPTICS_UI_ROLE_TREEITEM => Self::TreeItem,
            _ => Self::None,
        }
    }

    /// Convert to the raw C `optics_ui_role` discriminant.
    #[must_use]
    pub fn to_raw(self) -> sys::optics_ui_role {
        use sys::optics_ui_role as R;
        match self {
            Self::None => R::OPTICS_UI_ROLE_NONE,
            Self::Group => R::OPTICS_UI_ROLE_GROUP,
            Self::Label => R::OPTICS_UI_ROLE_LABEL,
            Self::Button => R::OPTICS_UI_ROLE_BUTTON,
            Self::Checkbox => R::OPTICS_UI_ROLE_CHECKBOX,
            Self::Slider => R::OPTICS_UI_ROLE_SLIDER,
            Self::Disclosure => R::OPTICS_UI_ROLE_DISCLOSURE,
            Self::ScrollArea => R::OPTICS_UI_ROLE_SCROLLAREA,
            Self::TextField => R::OPTICS_UI_ROLE_TEXTFIELD,
            Self::TextArea => R::OPTICS_UI_ROLE_TEXTAREA,
            Self::Menu => R::OPTICS_UI_ROLE_MENU,
            Self::Radio => R::OPTICS_UI_ROLE_RADIO,
            Self::Dialog => R::OPTICS_UI_ROLE_DIALOG,
            Self::Progress => R::OPTICS_UI_ROLE_PROGRESS,
            Self::Table => R::OPTICS_UI_ROLE_TABLE,
            Self::Row => R::OPTICS_UI_ROLE_ROW,
            Self::MenuItem => R::OPTICS_UI_ROLE_MENUITEM,
            Self::Link => R::OPTICS_UI_ROLE_LINK,
            Self::ColumnHeader => R::OPTICS_UI_ROLE_COLUMN_HEADER,
            Self::Tree => R::OPTICS_UI_ROLE_TREE,
            Self::TreeItem => R::OPTICS_UI_ROLE_TREEITEM,
        }
    }

    /// Convert from a raw `u32` role value (shared with `optics_window_role`).
    #[must_use]
    pub fn from_u32(raw: u32) -> Self {
        use sys::optics_ui_role as R;
        const GROUP: u32 = R::OPTICS_UI_ROLE_GROUP as u32;
        const LABEL: u32 = R::OPTICS_UI_ROLE_LABEL as u32;
        const BUTTON: u32 = R::OPTICS_UI_ROLE_BUTTON as u32;
        const CHECKBOX: u32 = R::OPTICS_UI_ROLE_CHECKBOX as u32;
        const SLIDER: u32 = R::OPTICS_UI_ROLE_SLIDER as u32;
        const DISCLOSURE: u32 = R::OPTICS_UI_ROLE_DISCLOSURE as u32;
        const SCROLLAREA: u32 = R::OPTICS_UI_ROLE_SCROLLAREA as u32;
        const TEXTFIELD: u32 = R::OPTICS_UI_ROLE_TEXTFIELD as u32;
        const TEXTAREA: u32 = R::OPTICS_UI_ROLE_TEXTAREA as u32;
        const MENU: u32 = R::OPTICS_UI_ROLE_MENU as u32;
        const RADIO: u32 = R::OPTICS_UI_ROLE_RADIO as u32;
        const DIALOG: u32 = R::OPTICS_UI_ROLE_DIALOG as u32;
        const PROGRESS: u32 = R::OPTICS_UI_ROLE_PROGRESS as u32;
        const TABLE: u32 = R::OPTICS_UI_ROLE_TABLE as u32;
        const ROW: u32 = R::OPTICS_UI_ROLE_ROW as u32;
        const MENUITEM: u32 = R::OPTICS_UI_ROLE_MENUITEM as u32;
        const LINK: u32 = R::OPTICS_UI_ROLE_LINK as u32;
        const COLUMN_HEADER: u32 = R::OPTICS_UI_ROLE_COLUMN_HEADER as u32;
        const TREE: u32 = R::OPTICS_UI_ROLE_TREE as u32;
        const TREEITEM: u32 = R::OPTICS_UI_ROLE_TREEITEM as u32;
        match raw {
            GROUP => Self::Group,
            LABEL => Self::Label,
            BUTTON => Self::Button,
            CHECKBOX => Self::Checkbox,
            SLIDER => Self::Slider,
            DISCLOSURE => Self::Disclosure,
            SCROLLAREA => Self::ScrollArea,
            TEXTFIELD => Self::TextField,
            TEXTAREA => Self::TextArea,
            MENU => Self::Menu,
            RADIO => Self::Radio,
            DIALOG => Self::Dialog,
            PROGRESS => Self::Progress,
            TABLE => Self::Table,
            ROW => Self::Row,
            MENUITEM => Self::MenuItem,
            LINK => Self::Link,
            COLUMN_HEADER => Self::ColumnHeader,
            TREE => Self::Tree,
            TREEITEM => Self::TreeItem,
            _ => Self::None,
        }
    }
}

/// Bitflags on [`A11yNode::flags`].
pub mod a11y_flags {
    pub const FOCUSED: u32 = 1 << 0;
    pub const DISABLED: u32 = 1 << 1;
    pub const CHECKED: u32 = 1 << 2;
    pub const EXPANDED: u32 = 1 << 3;
    pub const READONLY: u32 = 1 << 4;
    pub const SELECTED: u32 = 1 << 5;
}

/// One node from [`Snapshot::accessibility_nodes`].
#[derive(Debug, Clone, PartialEq)]
pub struct A11yNode {
    pub id: u64,
    pub parent: u64,
    pub role: A11yRole,
    pub name: Option<String>,
    pub value: Option<String>,
    pub description: Option<String>,
    pub flags: u32,
    pub bounds: Rect,
}

impl Drop for Snapshot {
    fn drop(&mut self) {
        // SAFETY: release exactly this owner's reference.
        unsafe { sys::optics_ui_snapshot_release(self.raw) };
    }
}

// SAFETY: Snapshot is an owned, immutable visual publication; internal refcounts
// are atomic and reading its geometry/generation is thread-safe.
unsafe impl Send for Snapshot {}
unsafe impl Sync for Snapshot {}

pub mod builders;
mod icon;
mod input;
pub mod motion;
pub mod patterns;
pub mod reactive;
mod types;
pub mod view;

pub use builders::{
    ButtonBuilder, LabelBuilder, ScrollAnchor, ScrollBuilder, SelectableBuilder, TextEditBuilder,
    TextSpan, ViewportBuilder,
};
pub use icon::{IconId, IconPath, VectorIcon};
pub use input::{CanvasDrag, Input, KeyEvent, MouseButton, key, mods};
pub use optics_gfx::CornerRadii;
pub use patterns::{SegmentedControl, SegmentedItem};
pub use types::{
    Align, Band, BorderEdges, ButtonVariant, CheckboxAppearance, Color, CursorHint, CursorPolicy,
    DndDropInfo, FontFaceDesc, FontFamily, Icon, Insets, KeyConvention, LabelOpts, LayoutOpts,
    NodeMotion, Overflow, PlaceMode, PlaceOpts, Rect, Response, SelectableOpts, Shadow, SkinFn,
    SliderOpts, Stats, Style, StyleResolved, TextEditOpts, TextLine, TextMetrics, TextOverflow,
    Theme, WidgetContent, WidgetKind, WidgetRecord, WidgetState,
};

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

fn register_font_family_raw(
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
    /// font faces (ADR-0208). The engine validates and copies the font bytes so
    /// callers may drop their buffers immediately. Glyphs not covered by the
    /// registered faces fall back through `fallback` (e.g. `FontFamily::Serif`
    /// or `FontFamily::Sans` for CJK / emoji).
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

    /// Create a context bound to an existing gfx device. The device is
    /// retained for the lifetime of the `Ui`. Use this to embed ui into
    /// an app that already manages its own gfx/Vulkan setup; pair with
    /// [`Snapshot::submit`] inside your canvas envelope.
    ///
    /// # Safety
    /// `device` must be a live `optics_gfx_device` obtained from the gfx API and
    /// must remain valid until this `Ui` is dropped.
    pub unsafe fn with_device(device: *mut sys::optics_gfx_device) -> Result<Ui, Error> {
        Self::create(device)
    }

    fn create(device: *mut sys::optics_gfx_device) -> Result<Ui, Error> {
        // SAFETY: a zeroed desc with the given device is valid; theme is set to
        // the dark token set, all other fields fall back to library defaults.
        let desc = sys::optics_ui_desc {
            device,
            theme: unsafe { sys::optics_ui_theme_dark() },
            ..unsafe { std::mem::zeroed() }
        };
        let mut out: *mut sys::optics_ui = ptr::null_mut();
        // SAFETY: desc is fully initialized; out is a valid slot.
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
    /// resources overflowed ([`Overflow`]), the first sibling id collision,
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

    /// Publish owned visuals for the last built frame.
    pub fn snapshot(&mut self) -> Result<Snapshot, Error> {
        let mut raw = ptr::null_mut();
        // SAFETY: the UI is uniquely borrowed and the output slot is valid.
        let rc = unsafe { sys::optics_ui_snapshot_create(self.raw, &mut raw) };
        if rc != sys::optics_gfx_result::OPTICS_GFX_OK {
            return Err(Error::from_result(Error::Render, rc));
        }
        Ok(Snapshot { raw })
    }

    /// Activate the snapshot that the host successfully presented.
    pub fn activate(&mut self, snapshot: &Snapshot) -> Result<(), Error> {
        // SAFETY: both objects are live; C validates their identity and generation.
        let rc = unsafe { sys::optics_ui_snapshot_activate(self.raw, snapshot.raw) };
        if rc != sys::optics_gfx_result::OPTICS_GFX_OK {
            return Err(Error::from_result(Error::Render, rc));
        }
        Ok(())
    }

    /// The raw context pointer, for reaching past the safe surface.
    pub fn as_raw(&mut self) -> *mut sys::optics_ui {
        self.raw
    }

    /// Set the device-pixel (HiDPI) scale. Layout, input, and
    /// [`Input::set_display_size`] stay in logical pixels; [`Snapshot::submit`]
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

    // ---- keyboard focus (host side) ---------------------------------------
    //
    // Focus is host state, not a draw operation: a host transfers it from an
    // input handler or a keybinding, which runs between frames. These live on
    // `Ui` for that reason, and they take a label rather than an id because an
    // id is only meaningful against the id stack the last build populated — a
    // caller that resolved it separately could hold a stale one.

    /// Give keyboard focus to the widget built under `label`, reporting whether
    /// it took.
    ///
    /// `false` when no widget carries that label — it is not registered, or
    /// nothing has been built under it yet.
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
    /// reduced motion is expressed. Use [`DEFAULT_CARET_BLINK_PERIOD_S`] to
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

    /// Ask the host for clipboard text; it is later delivered via [`Ui::paste`].
    pub fn request_paste(&mut self) {
        // SAFETY: raw is live.
        unsafe { sys::optics_ui_request_paste(self.raw) };
    }

    /// Deliver clipboard text into ui; the focused text widget consumes it
    /// on the next frame's build.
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

/// Live-region priority (ADR-0191): Polite waits for an idle opportunity,
/// Assertive interrupts current speech.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum AnnouncementPriority {
    Polite,
    Assertive,
}

/// Semantic UI interaction feedback kind (ADR-0213).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum FeedbackKind {
    HoverEnter,
    Press,
    Click,
    SecondaryClick,
    ToggleOn,
    ToggleOff,
    ValueChange,
    FocusMove,
    Submit,
    Rejected,
    Custom,
}

impl FeedbackKind {
    #[must_use]
    pub fn from_raw(raw: sys::optics_ui_feedback_kind) -> Option<Self> {
        use sys::optics_ui_feedback_kind as K;
        match raw {
            K::OPTICS_UI_FEEDBACK_HOVER_ENTER => Some(Self::HoverEnter),
            K::OPTICS_UI_FEEDBACK_PRESS => Some(Self::Press),
            K::OPTICS_UI_FEEDBACK_CLICK => Some(Self::Click),
            K::OPTICS_UI_FEEDBACK_SECONDARY_CLICK => Some(Self::SecondaryClick),
            K::OPTICS_UI_FEEDBACK_TOGGLE_ON => Some(Self::ToggleOn),
            K::OPTICS_UI_FEEDBACK_TOGGLE_OFF => Some(Self::ToggleOff),
            K::OPTICS_UI_FEEDBACK_VALUE_CHANGE => Some(Self::ValueChange),
            K::OPTICS_UI_FEEDBACK_FOCUS_MOVE => Some(Self::FocusMove),
            K::OPTICS_UI_FEEDBACK_SUBMIT => Some(Self::Submit),
            K::OPTICS_UI_FEEDBACK_REJECTED => Some(Self::Rejected),
            K::OPTICS_UI_FEEDBACK_CUSTOM => Some(Self::Custom),
            _ => None,
        }
    }

    #[must_use]
    pub fn to_raw(self) -> sys::optics_ui_feedback_kind {
        use sys::optics_ui_feedback_kind as K;
        match self {
            Self::HoverEnter => K::OPTICS_UI_FEEDBACK_HOVER_ENTER,
            Self::Press => K::OPTICS_UI_FEEDBACK_PRESS,
            Self::Click => K::OPTICS_UI_FEEDBACK_CLICK,
            Self::SecondaryClick => K::OPTICS_UI_FEEDBACK_SECONDARY_CLICK,
            Self::ToggleOn => K::OPTICS_UI_FEEDBACK_TOGGLE_ON,
            Self::ToggleOff => K::OPTICS_UI_FEEDBACK_TOGGLE_OFF,
            Self::ValueChange => K::OPTICS_UI_FEEDBACK_VALUE_CHANGE,
            Self::FocusMove => K::OPTICS_UI_FEEDBACK_FOCUS_MOVE,
            Self::Submit => K::OPTICS_UI_FEEDBACK_SUBMIT,
            Self::Rejected => K::OPTICS_UI_FEEDBACK_REJECTED,
            Self::Custom => K::OPTICS_UI_FEEDBACK_CUSTOM,
        }
    }
}

/// One semantic interaction feedback event drained from `ui` (ADR-0213).
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct FeedbackEvent {
    pub kind: FeedbackKind,
    pub id: u64,
    pub role: A11yRole,
    pub tag: u32,
    pub value: f32,
}

impl FeedbackEvent {
    /// Construct a caller-defined custom feedback cue (`FeedbackKind::Custom`).
    #[must_use]
    pub fn custom(tag: u32, value: f32) -> Self {
        Self {
            kind: FeedbackKind::Custom,
            id: 0,
            role: A11yRole::None,
            tag,
            value,
        }
    }

    #[must_use]
    pub fn from_raw(raw: sys::optics_ui_feedback_event) -> Self {
        Self {
            kind: FeedbackKind::from_raw(raw.kind).unwrap_or(FeedbackKind::Custom),
            id: raw.id,
            role: A11yRole::from_raw(raw.role),
            tag: raw.tag,
            value: raw.value,
        }
    }
}

impl<'frame> Frame<'frame> {
    /// Wrap a raw `ui` that the caller has already `optics_ui_begin`'d. Used by
    /// `ui-shell-wayland`, whose host owns the begin/end envelope.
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
    /// context (theme, scale, opacity) match the previous capture and no
    /// pointer/focus/active/animation state targets the subtree.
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

    /// Whether any built-in widget ease or [`Self::approach`] animation is
    /// still in flight this frame.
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
        // The C staging buffer caps payloads at 1 MiB (OPTICS_UI_PASTE_MAX).
        let mut buf = vec![0u8; 1024 * 1024];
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

    /// Fluent builder for a self-contained scrollable viewport container.
    #[inline]
    pub fn scroll_area<'a>(&'a mut self, id: &'a str) -> ScrollBuilder<'a, 'frame> {
        ScrollBuilder::new(self, id)
    }

    /// Fluent builder for an embedded immutable [`optics_gfx::DisplayList`]
    /// viewport (ADR-0181).
    #[inline]
    pub fn viewport<'a>(
        &'a mut self,
        id: &'a str,
        list: Option<&'a optics_gfx::DisplayList>,
        revision: u64,
    ) -> ViewportBuilder<'a, 'frame> {
        ViewportBuilder::new(self, id, list, revision)
    }

    /// Fluent builder for a self-contained text label (zero push/pop boilerplate).
    #[inline]
    pub fn text<'a>(&'a mut self, text: &'a str) -> LabelBuilder<'a, 'frame> {
        LabelBuilder::new(self, text)
    }

    /// Register a vector icon on this frame's context — the same registry as
    /// [`Ui::register_icon`], valid during a frame. Register once (e.g. on the
    /// first frame) and keep the [`IconId`]; registration allocates.
    pub fn register_icon(&mut self, icon: &VectorIcon) -> Option<IconId> {
        icon.register(self.ui)
    }

    /// Fluent builder for a label made of styled spans (ADR-0204): bold,
    /// italic, monospace code chips, colours and sizes within one paragraph
    /// that wraps, aligns and ellipsizes like any label.
    ///
    /// ```rust
    /// # use optics_ui::{Frame, TextSpan};
    /// # fn example(f: &mut Frame<'_>) {
    /// f.rich_text(&[TextSpan::new("Run "), TextSpan::new("cargo test").mono(),
    ///               TextSpan::new(" first").bold()]).wrap(true).show();
    /// # }
    /// ```
    pub fn rich_text<'a>(&'a mut self, spans: &[TextSpan<'_>]) -> LabelBuilder<'a, 'frame> {
        LabelBuilder::rich(self, spans)
    }

    /// The scroll offset of the area `id` in this scope, or `None` when no
    /// such area exists yet.
    pub fn scroll_offset(&self, id: &str) -> Option<(f32, f32)> {
        let c = cstr(id);
        let (mut x, mut y) = (0.0f32, 0.0f32);
        let opts = sys::optics_ui_scroll_offset_opts {
            id: c.as_ptr(),
            out_x: &mut x,
            out_y: &mut y,
        };
        // SAFETY: the frame's ui is live; the out pointers outlive the call.
        unsafe { sys::optics_ui_scroll_offset(self.ui as *const sys::optics_ui, &opts) }
            .then_some((x, y))
    }

    /// Move the scroll area `id` in this scope; the next layout clamps the
    /// offset to its content.
    pub fn scroll_to(&mut self, id: &str, x: f32, y: f32) {
        let c = cstr(id);
        let opts = sys::optics_ui_scroll_to_opts {
            id: c.as_ptr(),
            x,
            y,
        };
        // SAFETY: the frame's ui is live for the frame.
        unsafe { sys::optics_ui_scroll_to(self.ui, &opts) };
    }

    /// Fluent builder for a self-contained action button.
    #[inline]
    pub fn action<'a>(&'a mut self, label: &'a str) -> ButtonBuilder<'a, 'frame> {
        ButtonBuilder::new_label(self, label)
    }

    /// Fluent builder for an icon-only action button with stable id.
    #[inline]
    pub fn icon_action<'a>(
        &'a mut self,
        id: &'a str,
        icon: impl Into<sys::optics_ui_icon_id>,
    ) -> ButtonBuilder<'a, 'frame> {
        ButtonBuilder::new_icon(self, id, icon.into())
    }

    /// Fluent builder for a self-contained selectable list item.
    #[inline]
    pub fn item<'a>(&'a mut self, label: &'a str) -> SelectableBuilder<'a, 'frame> {
        SelectableBuilder::new(self, label)
    }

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

    // ---- containers -------------------------------------------------------

    /// Start a horizontal flex container (row) with a fluent builder.
    #[inline]
    pub fn row(&mut self) -> FlexBuilder<'_, 'frame> {
        FlexBuilder::new(self, false)
    }

    /// Start a vertical flex container (column) with a fluent builder.
    #[inline]
    pub fn column(&mut self) -> FlexBuilder<'_, 'frame> {
        FlexBuilder::new(self, true)
    }

    /// Start a 2D grid container with a fluent builder (ADR-0104).
    #[inline]
    pub fn grid(&mut self, columns: u32) -> GridBuilder<'_, 'frame> {
        GridBuilder::new(self, columns)
    }

    /// Start a multi-line wrapping flex container (flow/wrap) with a fluent builder (ADR-0105).
    #[inline]
    pub fn wrap(&mut self) -> FlexBuilder<'_, 'frame> {
        let mut b = FlexBuilder::new(self, false);
        b.opts.wrap = true;
        b
    }

    /// Start an in-tree stack (layering) container with a fluent builder (ADR-0105).
    #[inline]
    pub fn stack(&mut self) -> StackBuilder<'_, 'frame> {
        StackBuilder::new(self)
    }

    /// Set the number of columns spanned by the next widget or container.
    #[inline]
    pub fn col_span(&mut self, span: u32) {
        unsafe { sys::optics_ui_col_span(self.ui, span) };
    }

    /// Set the number of rows spanned by the next widget or container.
    #[inline]
    pub fn row_span(&mut self, span: u32) {
        unsafe { sys::optics_ui_row_span(self.ui, span) };
    }

    /// Set explicit 1-based grid position (col, row) for the next widget or container.
    #[inline]
    pub fn grid_at(&mut self, col: i32, row: i32) {
        unsafe { sys::optics_ui_grid_at(self.ui, col, row) };
    }

    /// Center `body` on both axes inside a `width` × `height` box: a
    /// fixed-size row with both [`FlexBuilder::align`] and
    /// [`FlexBuilder::cross`] set to [`Align::Center`].
    pub fn centered<R>(
        &mut self,
        width: f32,
        height: f32,
        body: impl FnOnce(&mut Frame<'_>) -> R,
    ) -> R {
        self.row()
            .width(width)
            .height(height)
            .align(Align::Center)
            .items_center()
            .show_flat(body)
    }

    /// Open a flex container configured via a [`FlexBuilder`].
    pub(crate) fn show_flex<R>(
        &mut self,
        is_col: bool,
        opts: &LayoutOpts,
        id: Option<(&str, &str)>,
        tooltip: Option<&str>,
        body: impl FnOnce(&mut Frame<'_>) -> R,
    ) -> (Response, R) {
        let c_tip = tooltip.map(cstr);
        if let Some((id_str, label_str)) = id {
            let id = cstr(id_str);
            let label = cstr(label_str);
            let mut layout = opts.to_raw();
            layout.box_.id = id.as_ptr();
            layout.box_.tooltip = c_tip.as_ref().map_or(std::ptr::null(), |t| t.as_ptr());
            let raw_opts = sys::optics_ui_pressable_opts {
                layout,
                label: label.as_ptr(),
                // An interactive column must stay a column: the pressable
                // used to be row-only, which silently re-laid out every
                // `column().id(..)` horizontally.
                axis: if is_col {
                    sys::optics_ui_axis::OPTICS_UI_COLUMN
                } else {
                    sys::optics_ui_axis::OPTICS_UI_ROW
                },
                ..Default::default()
            };
            let response =
                Response::from_raw(unsafe { sys::optics_ui_pressable_begin(self.ui, &raw_opts) });
            let result = body(self);
            unsafe { sys::optics_ui_pressable_end(self.ui) };
            (response, result)
        } else if is_col {
            let mut raw_opts = opts.to_raw();
            raw_opts.box_.tooltip = c_tip.as_ref().map_or(std::ptr::null(), |t| t.as_ptr());
            unsafe { sys::optics_ui_column_begin(self.ui, &raw_opts) };
            let r = body(self);
            unsafe { sys::optics_ui_close(self.ui) };
            (Response::default(), r)
        } else {
            let mut raw_opts = opts.to_raw();
            raw_opts.box_.tooltip = c_tip.as_ref().map_or(std::ptr::null(), |t| t.as_ptr());
            unsafe { sys::optics_ui_row_begin(self.ui, &raw_opts) };
            let r = body(self);
            unsafe { sys::optics_ui_close(self.ui) };
            (Response::default(), r)
        }
    }

    /// A fixed empty gap along the main axis.
    pub fn spacer(&mut self, size: f32) {
        // SAFETY: ui is live for the frame.
        unsafe { sys::optics_ui_spacer(self.ui, size) };
    }

    /// A horizontal rule.
    pub fn separator(&mut self) {
        unsafe {
            sys::optics_ui_separator(self.ui, std::ptr::null());
        }
    }

    /// Fix the next node's size (pass 0 for an axis to keep its intrinsic size).
    pub fn size_next(&mut self, w: f32, h: f32) {
        // SAFETY: ui is live for the frame.
        unsafe { sys::optics_ui_size(self.ui, w, h) };
    }

    /// Give the next node a main-axis grow factor (0 = don't grow). Use it to
    /// fill remaining space (e.g. a flexible spacer, or the main content area
    /// beside a fixed-width sidebar).
    pub fn flex(&mut self, grow: f32) {
        // SAFETY: ui is live for the frame.
        unsafe { sys::optics_ui_flex(self.ui, grow) };
    }

    /// Push a style override for child widgets built within this scope.
    pub fn push_style(&mut self, style: Style) {
        unsafe { sys::optics_ui_push_style(self.ui, style.0) };
    }

    /// Pop the most recent style override pushed with [`Frame::push_style`].
    pub fn pop_style(&mut self) {
        unsafe { sys::optics_ui_pop_style(self.ui) };
    }

    /// Draw an icon glyph at `size` logical pixels. Accepts built-in [`Icon`]
    /// or any custom ID returned by [`Ui::register_icon`].
    pub fn icon(&mut self, id: impl Into<sys::optics_ui_icon_id>, size: f32) {
        let opts = sys::optics_ui_icon_opts {
            id: id.into(),
            size,
            ..Default::default()
        };
        unsafe {
            sys::optics_ui_icon(self.ui, &opts);
        }
    }

    /// Draw a borrowed image into the current layout box.
    ///
    /// # Safety
    ///
    /// `image` must be a live `optics_gfx_image` owned by the device backing this
    /// `Ui`, and it must stay alive (and unmodified) for the duration of the
    /// call. A null pointer is accepted by the C layer as "no image", but
    /// passing a dangling or already-released handle is undefined behaviour.
    pub unsafe fn image(&mut self, image: *mut sys::optics_gfx_image, w: f32, h: f32) {
        let opts = sys::optics_ui_image_opts {
            image,
            width: w,
            height: h,
            ..Default::default()
        };
        unsafe {
            sys::optics_ui_image(self.ui, &opts);
        }
    }

    /// Draw a borrowed image into the current layout box, multiplied by `tint`.
    ///
    /// # Safety
    ///
    /// Same contract as [`Self::image`]: `image` must be a live `optics_gfx_image`
    /// owned by this `Ui`'s device, alive and unmodified for the whole call.
    pub unsafe fn image_tinted(
        &mut self,
        image: *mut sys::optics_gfx_image,
        w: f32,
        h: f32,
        tint: Color,
    ) {
        let opts = sys::optics_ui_image_opts {
            image,
            width: w,
            height: h,
            tint: tint.raw(),
            ..Default::default()
        };
        unsafe {
            sys::optics_ui_image(self.ui, &opts);
        }
    }

    /// Draw a borrowed image clipped to a rounded rectangle of `radius`
    /// logical px (artwork, avatars). A radius of `w.min(h) / 2` draws a
    /// circle or a pill.
    ///
    /// # Safety
    ///
    /// Same contract as [`Self::image`]: `image` must be a live `optics_gfx_image`
    /// owned by this `Ui`'s device, alive and unmodified for the whole call.
    pub unsafe fn image_rounded(
        &mut self,
        image: *mut sys::optics_gfx_image,
        w: f32,
        h: f32,
        radius: f32,
    ) {
        let mut opts = sys::optics_ui_image_opts {
            image,
            width: w,
            height: h,
            ..Default::default()
        };
        opts.box_.style.corner_radius = radius.max(0.0);
        opts.box_.style.fields |= sys::optics_ui_style_field::OPTICS_UI_STYLE_CORNER_RADIUS as u32;
        unsafe {
            sys::optics_ui_image(self.ui, &opts);
        }
    }

    /// Draw an icon-only button. Accepts built-in [`Icon`] or any registered
    /// `optics_ui_icon_id`; `active` highlights the selected/toggled state.
    pub fn icon_button(&mut self, id: impl Into<sys::optics_ui_icon_id>, active: bool) -> bool {
        let opts = sys::optics_ui_button_opts {
            icon: id.into(),
            active,
            ..Default::default()
        };
        unsafe { sys::optics_ui_button(self.ui, &opts).clicked }
    }

    /// Draw an icon-only button with an explicit variant and optional hover tooltip.
    pub fn icon_button_with(
        &mut self,
        id: impl Into<sys::optics_ui_icon_id>,
        active: bool,
        variant: ButtonVariant,
        tooltip: Option<&str>,
    ) -> bool {
        let c_tip = tooltip.map(cstr);
        let opts = sys::optics_ui_button_opts {
            box_: sys::optics_ui_box {
                tooltip: c_tip.as_ref().map_or(std::ptr::null(), |s| s.as_ptr()),
                ..Default::default()
            },
            icon: id.into(),
            variant: variant.raw(),
            active,
            ..Default::default()
        };
        unsafe { sys::optics_ui_button(self.ui, &opts).clicked }
    }

    pub fn button(&mut self, label: &str) -> bool {
        self.button_with_variant(label, ButtonVariant::Default)
    }

    /// Renders a button and returns its full [`Response`] (including its
    /// resolved screen-space `rect` for anchoring popups and tooltips).
    pub fn button_response(&mut self, label: &str) -> Response {
        self.button_with_variant_response(label, ButtonVariant::Default)
    }

    pub fn button_with_variant(&mut self, label: &str, variant: ButtonVariant) -> bool {
        self.button_with_variant_response(label, variant).clicked
    }

    /// Renders a styled button and returns its full [`Response`].
    pub fn button_with_variant_response(
        &mut self,
        label: &str,
        variant: ButtonVariant,
    ) -> Response {
        let c = cstr(label);
        let opts = sys::optics_ui_button_opts {
            label: c.as_ptr(),
            variant: variant.raw(),
            ..Default::default()
        };
        Response::from_raw(unsafe { sys::optics_ui_button(self.ui, &opts) })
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

    /// Status pill (ADR-0188 components): a styled label, still ROLE_LABEL.
    pub fn badge(&mut self, text: &str, tone: u32, quiet: bool) {
        let c = cstr(text);
        let opts = sys::optics_ui_badge_opts {
            box_: sys::optics_ui_box::default(),
            text: c.as_ptr(),
            tone,
            size: 0.0,
            quiet,
        };
        unsafe { sys::optics_ui_badge(self.ui, &opts) };
    }

    /// Determinate progress bar (ADR-0188 components). `value` is clamped to
    /// [0, 1]; the node is announced as ROLE_PROGRESS with its percentage.
    pub fn progress(&mut self, value: f32, width: f32, height: f32) {
        let opts = sys::optics_ui_progress_opts {
            box_: sys::optics_ui_box {
                width,
                height,
                ..Default::default()
            },
            value,
            label: std::ptr::null(),
            value_text: std::ptr::null(),
            thickness: 0.0,
            indeterminate: false,
        };
        unsafe { sys::optics_ui_progress(self.ui, &opts) };
    }

    pub fn checkbox(&mut self, label: &str, value: &mut bool) -> bool {
        let c = cstr(label);
        let opts = sys::optics_ui_checkbox_opts {
            label: c.as_ptr(),
            value: value as *mut bool,
            ..Default::default()
        };
        unsafe { sys::optics_ui_checkbox(self.ui, &opts).changed }
    }

    pub fn switch(&mut self, label: &str, value: &mut bool) -> bool {
        let c = cstr(label);
        let opts = sys::optics_ui_checkbox_opts {
            label: c.as_ptr(),
            value: value as *mut bool,
            appearance: sys::optics_ui_checkbox_appearance::OPTICS_UI_CHECKBOX_SWITCH,
            ..Default::default()
        };
        unsafe { sys::optics_ui_checkbox(self.ui, &opts).changed }
    }

    pub fn radio(&mut self, label: &str, value: &mut i32, option: i32) -> bool {
        let c = cstr(label);
        let mut is_on = *value == option;
        let opts = sys::optics_ui_checkbox_opts {
            label: c.as_ptr(),
            value: &mut is_on as *mut bool,
            appearance: sys::optics_ui_checkbox_appearance::OPTICS_UI_CHECKBOX_RADIO,
            ..Default::default()
        };
        let r = unsafe { sys::optics_ui_checkbox(self.ui, &opts) };
        if r.changed && is_on {
            *value = option;
            true
        } else {
            false
        }
    }

    pub fn slider(&mut self, label: &str, value: &mut f32, min: f32, max: f32) -> bool {
        self.slider_with(label, value, min, max, &SliderOpts::default())
    }

    pub fn slider_with(
        &mut self,
        label: &str,
        value: &mut f32,
        min: f32,
        max: f32,
        opts: &SliderOpts,
    ) -> bool {
        let c = cstr(label);
        let raw = sys::optics_ui_slider_opts {
            label: c.as_ptr(),
            value: value as *mut f32,
            min,
            max,
            step: if opts.step.is_finite() && opts.step > 0.0 {
                opts.step
            } else {
                0.0
            },
            axis: if opts.vertical {
                sys::optics_ui_axis::OPTICS_UI_COLUMN
            } else {
                sys::optics_ui_axis::OPTICS_UI_ROW
            },
            ..Default::default()
        };
        unsafe { sys::optics_ui_slider(self.ui, &raw).changed }
    }

    pub fn dropdown(&mut self, label: &str, selected: &mut i32, items: &[&str]) -> bool {
        let mut changed = false;
        let menu_id = format!("{}_dropdown_menu", label);
        let curr_label = if *selected >= 0 && (*selected as usize) < items.len() {
            items[*selected as usize]
        } else {
            label
        };
        let trigger = self.button_response(curr_label);
        if trigger.clicked {
            self.place_toggle(&menu_id);
        }
        if !self.place_is_open(&menu_id) {
            return false;
        }
        let theme = self.theme();
        let popup_r = if theme.corner_radius() > 0.0 {
            theme.corner_radius() + 2.0
        } else {
            6.0
        };
        let mut opts = PlaceOpts::anchored(trigger.rect);
        opts.layout = LayoutOpts {
            min_width: trigger.rect.w,
            bg: theme.surface_elevated(),
            border: theme.border(),
            border_width: theme.border_width(),
            corner_radii: CornerRadii::uniform(popup_r),
            shadow: theme.overlay_shadow(),
            padding: Insets::all(4.0),
            gap: 2.0,
            ..Default::default()
        };
        self.place(&menu_id, &opts, |frame| {
            for (i, &item) in items.iter().enumerate() {
                if frame.selectable(item, *selected == i as i32) {
                    *selected = i as i32;
                    changed = true;
                    frame.place_close(&menu_id);
                }
            }
        });
        changed
    }

    pub fn setting_switch(
        &mut self,
        id: &str,
        label: &str,
        description: &str,
        value: &mut bool,
        disabled: bool,
    ) -> Response {
        let (resp, _) = self.row().id(id).cross(Align::Center).show(|frame| {
            frame.column().flex(1.0).show(|frame| {
                frame.label(label);
                if !description.is_empty() {
                    let muted_color = frame.theme().fg().with_alpha(160);
                    frame.push_style(Style::new().with_fg(muted_color));
                    frame.label_with(
                        description,
                        &LabelOpts {
                            size: frame.theme().font_size_sm(),
                            ..Default::default()
                        },
                    );
                    frame.pop_style();
                }
            });
            if !disabled {
                frame.switch(label, value);
            }
        });
        resp
    }

    /// Renders a native segmented control across an array of textual options.
    pub fn segmented(&mut self, id: &str, selected: &mut usize, items: &[&str]) -> bool {
        // Labels-only control: no item array is built, so this path allocates
        // nothing at all.
        patterns::SegmentedControl::new(id).show_labels(self, items, selected)
    }

    /// Renders a settings-row pattern containing a label, description, and segmented control.
    pub fn setting_segmented(
        &mut self,
        id: &str,
        label: &str,
        description: &str,
        selected: &mut usize,
        items: &[&str],
    ) -> bool {
        let mut changed = false;
        self.row().id(id).cross(Align::Center).show(|frame| {
            frame.column().flex(1.0).show(|frame| {
                frame.label(label);
                if !description.is_empty() {
                    let muted_color = frame.theme().fg().with_alpha(160);
                    frame.push_style(Style::new().with_fg(muted_color));
                    frame.label_with(
                        description,
                        &LabelOpts {
                            size: frame.theme().font_size_sm(),
                            ..Default::default()
                        },
                    );
                    frame.pop_style();
                }
            });
            changed = frame.segmented(id, selected, items);
        });
        changed
    }

    pub fn label(&mut self, text: &str) {
        self.label_with(text, &LabelOpts::default());
    }

    pub fn label_with(&mut self, text: &str, opts: &LabelOpts) {
        let c = cstr(text);
        let raw = sys::optics_ui_label_opts {
            box_: sys::optics_ui_box {
                max_width: if opts.max_width.is_finite() && opts.max_width > 0.0 {
                    opts.max_width
                } else {
                    0.0
                },
                ..Default::default()
            },
            text: c.as_ptr(),
            size: if opts.size.is_finite() && opts.size > 0.0 {
                opts.size
            } else {
                0.0
            },
            weight: if opts.weight.is_finite() && opts.weight > 0.0 {
                opts.weight
            } else {
                0.0
            },
            wrap: opts.wrap,
            align: opts.align.raw(),
            overflow: opts.overflow.raw(),
            justify: opts.justify,
            spans: std::ptr::null(),
            span_count: 0,
        };
        unsafe {
            sys::optics_ui_label(self.ui, &raw);
        }
    }

    pub fn heading(&mut self, text: &str, level: i32) {
        let theme = self.theme();
        let size = match level {
            1 => theme.0.font_size_h1,
            2 => theme.0.font_size_h2,
            3 => theme.0.font_size_h3,
            _ => theme.0.font_size_h3,
        };
        self.label_with(
            text,
            &LabelOpts {
                size,
                weight: theme.0.font_weight_bold,
                ..Default::default()
            },
        );
    }

    pub fn selectable(&mut self, label: &str, selected: bool) -> bool {
        let c = cstr(label);
        let opts = sys::optics_ui_selectable_opts {
            label: c.as_ptr(),
            selected,
            ..Default::default()
        };
        unsafe { sys::optics_ui_selectable(self.ui, &opts).clicked }
    }

    /// Build a selectable row with full orthogonal options (icon, cursor, ellipsis).
    pub fn selectable_with(
        &mut self,
        label: &str,
        selected: bool,
        opts: &SelectableOpts,
    ) -> Response {
        let c = cstr(label);
        let raw = sys::optics_ui_selectable_opts {
            label: c.as_ptr(),
            selected,
            icon: opts
                .icon
                .unwrap_or(sys::optics_ui_icon_id::OPTICS_UI_ICON_NONE),
            icon_size: if opts.icon_size.is_finite() && opts.icon_size > 0.0 {
                opts.icon_size
            } else {
                0.0
            },
            cursor: opts.cursor.raw(),
            overflow: opts.overflow.raw(),
            ..Default::default()
        };
        let r = unsafe { sys::optics_ui_selectable(self.ui, &raw) };
        Response::from_raw(r)
    }

    pub fn selectable_with_icon(
        &mut self,
        label: &str,
        icon: impl Into<sys::optics_ui_icon_id>,
        selected: bool,
        icon_size: f32,
    ) -> bool {
        let c = cstr(label);
        let opts = sys::optics_ui_selectable_opts {
            label: c.as_ptr(),
            icon: icon.into(),
            selected,
            icon_size,
            ..Default::default()
        };
        unsafe { sys::optics_ui_selectable(self.ui, &opts).clicked }
    }

    pub fn textfield(&mut self, label: &str, buf: &mut TextBuf) -> bool {
        self.textedit(label, buf, &TextEditOpts::default()).changed
    }

    pub fn response(&self) -> Response {
        Response::from_raw(unsafe { sys::optics_ui_get_response(self.ui as *const sys::optics_ui) })
    }

    pub fn scroll<R>(&mut self, id: &str, body: impl FnOnce(&mut Frame<'_>) -> R) -> R {
        let c = cstr(id);
        let opts = sys::optics_ui_scroll_opts {
            box_: sys::optics_ui_box {
                id: c.as_ptr(),
                ..Default::default()
            },
            ..Default::default()
        };
        unsafe { sys::optics_ui_scroll_begin(self.ui, &opts) };
        let r = body(self);
        unsafe { sys::optics_ui_scroll_end(self.ui) };
        r
    }

    pub fn place<R>(
        &mut self,
        id: &str,
        opts: &PlaceOpts,
        body: impl FnOnce(&mut Frame<'_>) -> R,
    ) -> Option<R> {
        let c = cstr(id);
        let mut raw = opts.to_raw();
        raw.layout.box_.id = c.as_ptr();
        let open = unsafe { sys::optics_ui_place_begin(self.ui, &raw) };
        if open {
            let r = body(self);
            unsafe { sys::optics_ui_place_end(self.ui) };
            Some(r)
        } else {
            None
        }
    }

    pub fn place_open(&mut self, id: &str) {
        let c = cstr(id);
        unsafe { sys::optics_ui_place_open(self.ui, c.as_ptr()) };
    }

    pub fn place_close(&mut self, id: &str) {
        let c = cstr(id);
        unsafe { sys::optics_ui_place_close(self.ui, c.as_ptr()) };
    }

    pub fn place_toggle(&mut self, id: &str) {
        let c = cstr(id);
        unsafe { sys::optics_ui_place_toggle(self.ui, c.as_ptr()) };
    }

    pub fn place_is_open(&self, id: &str) -> bool {
        let c = cstr(id);
        unsafe { sys::optics_ui_place_is_open(self.ui as *const sys::optics_ui, c.as_ptr()) }
    }

    pub fn place_close_all(&mut self) {
        unsafe { sys::optics_ui_place_close_all(self.ui) };
    }

    pub fn node_bounds(&self, id: &str) -> Option<Rect> {
        let c = cstr(id);
        let raw_id = unsafe { sys::optics_ui_current_id(self.ui, c.as_ptr()) };
        if raw_id == 0 {
            return None;
        }
        let node = unsafe { sys::optics_ui_find(self.ui, raw_id) };
        if node.is_null() {
            return None;
        }
        Some(Rect::from_raw(unsafe { sys::optics_ui_node_bounds(node) }))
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
            select_all_on_focus: opts.select_all_on_focus,
            readonly: opts.readonly,
            accept_tab: opts.accept_tab,
            submit_on_enter: opts.submit_on_enter,
            rest_at_end: opts.rest_at_end,
            leading_icon: opts
                .leading_icon
                .unwrap_or(sys::optics_ui_icon_id::OPTICS_UI_ICON_NONE),
            leading_icon_size: opts.leading_icon_size,
        };
        Response::from_raw(unsafe { sys::optics_ui_textedit(self.ui, &raw) })
    }

    pub fn set_cursor_hint(&mut self, hint: CursorHint) {
        unsafe { sys::optics_ui_set_cursor_hint(self.ui, hint.raw()) };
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

/// A ui operation failed.
///
/// Carries the *gfx diagnostic*, not just the result code. The code alone
/// (`OPTICS_GFX_ERROR_INVALID_ARGUMENT`) cannot distinguish a degenerate rect from an
/// out-of-bounds one from a double-begun pass, and every one of those needs a
/// different fix. gfx records which entry point failed, at which source line,
/// with a human-readable message, and discards it unless the caller reads it at
/// the failure site — so the read has to happen here, in the constructor, and
/// the detail has to travel with the error.
///
/// This is why the type is not `#[error("... {0:?}")]` over a bare
/// `optics_gfx_result`: that shape throws the diagnostic away at exactly the moment it
/// is the only thing that can explain the failure.
#[derive(Debug)]
pub enum Error {
    /// `optics_ui_create` returned a non-OK `optics_gfx_result`.
    Create(GfxDiagnostic),
    /// Snapshot publication or execution returned a non-OK `optics_gfx_result`.
    Render(GfxDiagnostic),
}

/// The gfx diagnostic behind a failed ui call.
///
/// `optics_ui_sys` binds the enum from its own build of the C headers, so its
/// `optics_gfx_result` is a nominally distinct type from `optics_gfx::sys`'s even though both
/// mirror the same C enum. Bridging on the discriminant would need a
/// `TryFrom<i32>` that bindgen does not emit, and would be a conversion whose
/// only purpose is to satisfy the type checker. Carrying the code plus gfx's
/// own rendered diagnostic instead keeps the information and skips the dance: the
/// message is what a human needs, and it comes from the same thread-local slot
/// either way.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct GfxDiagnostic {
    /// The `optics_gfx_result` discriminant, as gfx reported it.
    pub code: i32,
    /// `"{OPTICS_GFX_ERROR_...}"` — the enum's own name, so logs stay greppable.
    pub code_name: String,
    /// gfx entry point that failed, e.g. `"optics_gfx_canvas_begin"`.
    pub function: Option<String>,
    /// Source file inside gfx, and the line in it.
    pub file: Option<String>,
    pub line: i32,
    /// Human-readable detail: which argument, which bound, which state.
    pub message: Option<String>,
    /// Backend result (e.g. `VkResult` as i32) when relevant.
    pub backend_code: i32,
}

impl GfxDiagnostic {
    /// Build a diagnostic from a raw result, for tests and for any binding that
    /// needs to render a failure it captured itself.
    ///
    /// Public because the *contract* — losing the detail is a silent regression —
    /// can only be pinned by a test, and a test has no access to the private
    /// `Error` constructors.
    #[doc(hidden)]
    pub fn for_test(rc: sys::optics_gfx_result) -> Self {
        Self::read(rc)
    }

    fn read(rc: sys::optics_gfx_result) -> Self {
        /* Read the thread-local slot *here*, at the failure site: gfx overwrites
         * it on the next failing call, so a later read would describe a different
         * error — or none. `last()` returns `None` when the slot is empty or
         * holds an unrelated code, which is the "no detail recorded" case. */
        match optics_gfx::ErrorInfo::last() {
            Some(info) => GfxDiagnostic {
                code: rc as i32,
                code_name: format!("{rc:?}"),
                function: info.function,
                file: info.file,
                line: info.line,
                message: info.message,
                backend_code: info.backend_code,
            },
            None => GfxDiagnostic {
                code: rc as i32,
                code_name: format!("{rc:?}"),
                function: None,
                file: None,
                line: 0,
                message: None,
                backend_code: 0,
            },
        }
    }
}

impl std::fmt::Display for GfxDiagnostic {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "{}", self.code_name)?;
        if let Some(function) = &self.function {
            write!(f, " at {function}")?;
            if let Some(file) = &self.file {
                write!(f, " ({file}:{})", self.line)?;
            }
        }
        if let Some(message) = &self.message {
            write!(f, ": {message}")?;
        }
        Ok(())
    }
}

impl Error {
    /// Build from a gfx result, reading the thread-local diagnostic while it
    /// still describes *this* call.
    ///
    /// `optics_gfx::ErrorInfo::last_if` declines a stale diagnostic whose code belongs
    /// to a different call, so a missing detail means "gfx did not record one
    /// for this code" rather than "the detail was lost on the way here".
    pub(crate) fn from_result(ctor: fn(GfxDiagnostic) -> Self, rc: sys::optics_gfx_result) -> Self {
        ctor(GfxDiagnostic::read(rc))
    }
}

impl std::fmt::Display for Error {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Error::Create(info) => write!(f, "optics_ui_create failed: {info}"),
            Error::Render(info) => write!(f, "snapshot operation failed: {info}"),
        }
    }
}

impl std::error::Error for Error {}

/// The built-in default skin for a widget kind (ADR-0059). Useful for
/// wrapping: a custom skin can call the default to keep the stock chrome
/// and then add its own. Returns `None` for kinds outside the enum.
pub fn default_skin(kind: WidgetKind) -> SkinFn {
    // SAFETY: pure table lookup.
    unsafe { sys::optics_ui_default_skin(kind) }
}

/// Push a filled rect from inside a skin (ADR-0059). `rel` is node-local;
/// a zero w/h spans the full node box.
///
/// # Safety
/// `ui` and `node` must be the values the skin was called with, during
/// that call.
/// Borrow a node's retained skin scratch (ADR-0061): four floats, zeroed on
/// the node's first touch, living and dying with the node. Mechanism, not
/// animation — a caller-owned skin stores its own state (a spring's
/// position/velocity) here; the library never integrates anything.
///
/// # Safety
/// `node` must be a live ui node obtained inside the current frame (e.g.
/// the node passed to a skin callback); the returned pointer is valid until
/// the node is reclaimed by the store GC.
pub unsafe fn skin_scratch(ui: *mut sys::optics_ui, node: *mut sys::optics_ui_node) -> *mut f32 {
    // SAFETY: forwarded contract — the caller guarantees a live node.
    unsafe { sys::optics_ui_skin_scratch(ui, node) }
}
/// Push a filled rounded rect from inside a skin.
///
/// # Safety
/// `ui` and `node` must be the values the skin was called with, during
/// that call.
pub unsafe fn skin_rect(
    ui: *mut sys::optics_ui,
    node: *mut sys::optics_ui_node,
    rel: Rect,
    color: Color,
    corner_radii: impl Into<CornerRadii>,
    corner_curvature: f32,
) {
    let opts = sys::optics_ui_skin_rect_opts {
        node,
        rel: rel.to_raw(),
        color: color.raw(),
        corner_radii: types::raw_corner_radii(corner_radii.into()),
        corner_curvature: types::clamp_curvature(corner_curvature),
    };
    // SAFETY: forwarded contract from the caller.
    unsafe { sys::optics_ui_skin_rect(ui, &opts) };
}

/// Push a border stroke from inside a skin. Same contract as [`skin_rect`].
///
/// # Safety
/// `ui` and `node` must be the values the skin was called with, during
/// that call.
pub unsafe fn skin_border(
    ui: *mut sys::optics_ui,
    node: *mut sys::optics_ui_node,
    rel: Rect,
    color: Color,
    corner_radii: impl Into<CornerRadii>,
    corner_curvature: f32,
    width: f32,
) {
    let opts = sys::optics_ui_skin_border_opts {
        node,
        rel: rel.to_raw(),
        color: color.raw(),
        corner_radii: types::raw_corner_radii(corner_radii.into()),
        corner_curvature: types::clamp_curvature(corner_curvature),
        width,
    };
    // SAFETY: forwarded contract from the caller.
    unsafe { sys::optics_ui_skin_border(ui, &opts) };
}

/// Text emitted by a skin through [`skin_text`]. Mirrors
/// `optics_ui_skin_text_opts`.
#[derive(Debug, Clone, Copy, Default)]
pub struct SkinTextOpts<'a> {
    /// Node-local placement. A negative `w`/`h` centres the run in the
    /// resolved node rect at render time.
    pub rel: Rect,
    pub color: Color,
    pub text: &'a str,
    pub size_px: f32,
    /// `0.0` = theme default weight.
    pub weight: f32,
    /// [`TextOverflow::Ellipsis`] fits the run after layout to the solved
    /// node width minus [`SkinTextOpts::fit_inset`] (ADR-0180).
    pub overflow: TextOverflow,
    /// Horizontal node-box space the run may not occupy (padding, icon column).
    pub fit_inset: f32,
}

/// Push text from inside a skin. Same contract as [`skin_rect`].
///
/// # Safety
/// `ui` and `node` must be the values the skin was called with, during
/// that call; ui copies the text into its frame arena.
pub unsafe fn skin_text(
    ui: *mut sys::optics_ui,
    node: *mut sys::optics_ui_node,
    opts: &SkinTextOpts<'_>,
) {
    let c = cstr(opts.text);
    let finite = |v: f32| if v.is_finite() && v > 0.0 { v } else { 0.0 };
    let opts = sys::optics_ui_skin_text_opts {
        node,
        rel: opts.rel.to_raw(),
        color: opts.color.raw(),
        utf8: c.as_ptr(),
        size_px: opts.size_px,
        weight: opts.weight,
        overflow: opts.overflow.raw(),
        fit_inset: finite(opts.fit_inset),
    };
    // SAFETY: forwarded contract from the caller; c outlives the call.
    unsafe { sys::optics_ui_skin_text(ui, &opts) };
}

/// Push a vector icon glyph from inside a skin. `icon` is a raw
/// `optics_ui_icon_id`, so runtime-registered glyphs ([`Ui::register_icon`])
/// work alongside the built-in [`Icon`] set. Same contract as
/// [`skin_rect`].
///
/// # Safety
/// `ui` and `node` must be the values the skin was called with, during
/// that call.
pub unsafe fn skin_icon(
    ui: *mut sys::optics_ui,
    node: *mut sys::optics_ui_node,
    rel: Rect,
    color: Color,
    stroke: f32,
    icon: sys::optics_ui_icon_id,
) {
    let opts = sys::optics_ui_skin_icon_opts {
        node,
        rel: rel.to_raw(),
        color: color.raw(),
        stroke,
        icon,
    };
    // SAFETY: forwarded contract from the caller.
    unsafe { sys::optics_ui_skin_icon(ui, &opts) };
}

/// Push a nested logical clip from inside a skin (e.g. per-cell clips in a
/// table skin). Balanced with [`skin_clip_pop`]; the rect is intersected
/// with the enclosing clip at render time. Same contract as [`skin_rect`].
///
/// # Safety
/// `ui` and `node` must be the values the skin was called with, during
/// that call.
pub unsafe fn skin_clip_push(ui: *mut sys::optics_ui, node: *mut sys::optics_ui_node, rel: Rect) {
    let opts = sys::optics_ui_skin_clip_push_opts {
        node,
        rel: rel.to_raw(),
    };
    // SAFETY: forwarded contract from the caller.
    unsafe { sys::optics_ui_skin_clip_push(ui, &opts) };
}

/// Pop a clip pushed with [`skin_clip_push`]. Same contract as
/// [`skin_rect`].
///
/// # Safety
/// `ui` and `node` must be the values the skin was called with, during
/// that call, and every pop must balance an earlier push.
pub unsafe fn skin_clip_pop(ui: *mut sys::optics_ui, node: *mut sys::optics_ui_node) {
    // SAFETY: forwarded contract from the caller.
    unsafe { sys::optics_ui_skin_clip_pop(ui, node) };
}

/// The ui version string reported by the linked C library.
pub fn version() -> &'static str {
    // SAFETY: optics_ui_version_string returns a static NUL-terminated string.
    let p = unsafe { sys::optics_ui_version_string() };
    unsafe { std::ffi::CStr::from_ptr(p) }
        .to_str()
        .unwrap_or("<invalid>")
}

/// The linked library's packed version number — identical layout to
/// gfx's (`major << 16 | minor << 8 | patch`).
pub fn version_number() -> u32 {
    unsafe { sys::optics_ui_version_number() }
}

/// True when the linked library can stand in for the one compiled
/// against: same major, and its (minor, patch) >= the requested pair.
pub fn version_check(major: i32, minor: i32, patch: i32) -> bool {
    unsafe { sys::optics_ui_version_check(major, minor, patch) }
}

/// A zero-allocation fluent builder for Flexbox containers (rows, columns, and
/// custom layout boxes).
///
/// Combines layout options, visual styling (background, border, radius), and
/// optional interactive target semantics (`id` / pressable) into a single,
/// unified container primitive.
pub struct FlexBuilder<'a, 'frame> {
    frame: &'a mut Frame<'frame>,
    is_col: bool,
    opts: LayoutOpts,
    id: Option<(&'a str, &'a str)>,
    tooltip: Option<&'a str>,
}

impl<'a, 'frame> FlexBuilder<'a, 'frame> {
    pub(crate) fn new(frame: &'a mut Frame<'frame>, is_col: bool) -> Self {
        Self {
            frame,
            is_col,
            opts: LayoutOpts::new(),
            id: None,
            tooltip: None,
        }
    }

    /// Main-axis distribution of the children: `Start` (default) packs them
    /// first, `Center` centres them, `End` packs them last.
    #[inline]
    pub fn align(mut self, align: Align) -> Self {
        self.opts.align = align;
        self
    }

    /// This container's own placement inside its parent, overriding the
    /// parent's `align` (main axis) and `cross` for this item only.
    #[inline]
    pub fn self_align(mut self, main: Option<Align>, cross: Option<Align>) -> Self {
        self.opts.self_align = main;
        self.opts.self_cross = cross;
        self
    }

    /// Per-call style atoms, e.g. [`Style::with_bg_hover`] /
    /// [`Style::with_bg_pressed`] for an interactive row's hover feedback.
    #[inline]
    pub fn style(mut self, style: Style) -> Self {
        self.opts.style = style;
        self
    }

    /// Hover tooltip for the container.
    #[inline]
    pub fn tooltip(mut self, tip: &'a str) -> Self {
        self.tooltip = Some(tip);
        self
    }

    /// Disable the container and everything in it (non-interactive, dimmed).
    #[inline]
    pub fn disabled(mut self, disabled: bool) -> Self {
        self.opts.disabled = disabled;
        self
    }

    /// Validation-error styling.
    #[inline]
    pub fn error(mut self, error: bool) -> Self {
        self.opts.error = error;
        self
    }

    /// Set main-axis gap between children in logical px.
    #[inline]
    pub fn gap(mut self, px: f32) -> Self {
        self.opts.gap = px;
        self
    }

    /// Set padding in logical px. Accepts `f32` (uniform), `(f32, f32)` `(h, v)`,
    /// `[f32; 4]` `[t, r, b, l]`, or [`Insets`].
    #[inline]
    pub fn padding(mut self, insets: impl Into<Insets>) -> Self {
        self.opts.padding = insets.into();
        self
    }

    /// Set horizontal and vertical padding in logical px.
    #[inline]
    pub fn padding_xy(mut self, h: f32, v: f32) -> Self {
        self.opts.padding = Insets::xy(h, v);
        self
    }

    /// Center children along the cross-axis.
    #[inline]
    pub fn items_center(mut self) -> Self {
        self.opts.cross = Align::Center;
        self
    }

    /// Set cross-axis alignment.
    #[inline]
    pub fn cross(mut self, align: Align) -> Self {
        self.opts.cross = align;
        self
    }

    /// Set flex grow factor.
    #[inline]
    pub fn flex(mut self, factor: f32) -> Self {
        self.opts.flex = factor;
        self
    }

    /// Set background fill color.
    #[inline]
    pub fn bg(mut self, color: Color) -> Self {
        self.opts.bg = color;
        self
    }

    /// Set independent per-corner radii `(tl, tr, br, bl)` in logical px.
    /// Accepts `f32` (uniform), `[f32; 4]`, or [`CornerRadii`].
    #[inline]
    pub fn corner_radii(mut self, radii: impl Into<CornerRadii>) -> Self {
        self.opts.corner_radii = radii.into();
        self
    }

    /// Set continuous corner curvature (`0.0` = circular arc, `1.0` = G2 squircle).
    #[inline]
    pub fn corner_curvature(mut self, curvature: f32) -> Self {
        self.opts.corner_curvature = curvature;
        self
    }

    /// Set border stroke color.
    #[inline]
    pub fn border(mut self, color: Color) -> Self {
        self.opts.border = color;
        self
    }

    /// Set border stroke width in logical px.
    #[inline]
    pub fn border_width(mut self, w: f32) -> Self {
        self.opts.border_width = w;
        self
    }

    /// Restrict border stroke to specific container edges.
    #[inline]
    pub fn border_edges(mut self, edges: BorderEdges) -> Self {
        self.opts.border_edges = edges;
        self
    }

    /// Set optional soft elevation drop shadow under the container background.
    #[inline]
    pub fn shadow(mut self, shadow: Shadow) -> Self {
        self.opts.shadow = shadow;
        self
    }

    /// Set explicit width in logical px.
    #[inline]
    pub fn width(mut self, w: f32) -> Self {
        self.opts.width = w;
        self
    }

    /// Set explicit height in logical px.
    #[inline]
    pub fn height(mut self, h: f32) -> Self {
        self.opts.height = h;
        self
    }

    /// Set minimum resolved width in logical px.
    #[inline]
    pub fn min_width(mut self, w: f32) -> Self {
        self.opts.min_width = w;
        self
    }

    /// Set minimum resolved height in logical px.
    #[inline]
    pub fn min_height(mut self, h: f32) -> Self {
        self.opts.min_height = h;
        self
    }

    /// Set maximum resolved width in logical px.
    #[inline]
    pub fn max_width(mut self, w: f32) -> Self {
        self.opts.max_width = w;
        self
    }

    /// Set maximum resolved height in logical px.
    #[inline]
    pub fn max_height(mut self, h: f32) -> Self {
        self.opts.max_height = h;
        self
    }

    /// Set columns spanned in an enclosing 2D grid.
    #[inline]
    pub fn col_span(mut self, span: i32) -> Self {
        self.opts.col_span = span;
        self
    }

    /// Set rows spanned in an enclosing 2D grid.
    #[inline]
    pub fn row_span(mut self, span: i32) -> Self {
        self.opts.row_span = span;
        self
    }

    /// Set explicit 1-based grid position (col, row).
    #[inline]
    pub fn grid_at(mut self, col: i32, row: i32) -> Self {
        self.opts.grid_col = col;
        self.opts.grid_row = row;
        self
    }

    /// Apply all options from a [`LayoutOpts`] descriptor.
    #[inline]
    pub fn with_opts(mut self, opts: &LayoutOpts) -> Self {
        self.opts = *opts;
        self
    }

    /// Assign an interaction ID to turn this container into an interactive
    /// click/hover target.
    #[inline]
    pub fn id(mut self, id: &'a str) -> Self {
        self.id = Some((id, ""));
        self
    }

    /// Assign an interaction ID and accessibility label.
    #[inline]
    pub fn id_label(mut self, id: &'a str, label: &'a str) -> Self {
        self.id = Some((id, label));
        self
    }

    /// Enable or disable multi-line wrapping (ADR-0105).
    #[inline]
    pub fn wrapping(mut self, enabled: bool) -> Self {
        self.opts.wrap = enabled;
        self
    }

    /// Set vertical gap between wrapped lines in logical px (ADR-0105).
    #[inline]
    pub fn row_gap(mut self, gap: f32) -> Self {
        self.opts.row_gap = gap;
        self
    }

    /// Open the container scope, execute `body` with the child frame, and
    /// return a tuple of `(Response, R)`.
    pub fn show<R>(self, body: impl FnOnce(&mut Frame<'_>) -> R) -> (Response, R) {
        self.frame
            .show_flex(self.is_col, &self.opts, self.id, self.tooltip, body)
    }

    /// Open the container scope, execute `body`, and return only the closure result `R`.
    #[inline]
    pub fn show_flat<R>(self, body: impl FnOnce(&mut Frame<'_>) -> R) -> R {
        self.show(body).1
    }

    /// Render an empty container node and return its interaction response.
    #[inline]
    pub fn empty(self) -> Response {
        self.show(|_| ()).0
    }
}

/// Fluent builder for in-tree layering stack containers (ADR-0105).
pub struct StackBuilder<'a, 'frame> {
    frame: &'a mut Frame<'frame>,
    opts: LayoutOpts,
}

impl<'a, 'frame> StackBuilder<'a, 'frame> {
    #[inline]
    pub fn new(frame: &'a mut Frame<'frame>) -> Self {
        Self {
            frame,
            opts: LayoutOpts {
                cross: Align::Start,
                ..LayoutOpts::default()
            },
        }
    }

    #[inline]
    pub fn align(mut self, align: Align) -> Self {
        self.opts.align = align;
        self
    }

    #[inline]
    pub fn cross(mut self, align: Align) -> Self {
        self.opts.cross = align;
        self
    }

    #[inline]
    pub fn padding(mut self, insets: impl Into<Insets>) -> Self {
        self.opts.padding = insets.into();
        self
    }

    #[inline]
    pub fn padding_xy(mut self, h: f32, v: f32) -> Self {
        self.opts.padding = Insets::xy(h, v);
        self
    }

    #[inline]
    pub fn bg(mut self, color: Color) -> Self {
        self.opts.bg = color;
        self
    }

    #[inline]
    pub fn corner_radii(mut self, radii: impl Into<CornerRadii>) -> Self {
        self.opts.corner_radii = radii.into();
        self
    }

    #[inline]
    pub fn corner_curvature(mut self, curvature: f32) -> Self {
        self.opts.corner_curvature = curvature;
        self
    }

    #[inline]
    pub fn border(mut self, color: Color) -> Self {
        self.opts.border = color;
        self
    }

    #[inline]
    pub fn border_width(mut self, w: f32) -> Self {
        self.opts.border_width = w;
        self
    }

    #[inline]
    pub fn width(mut self, w: f32) -> Self {
        self.opts.width = w;
        self
    }

    #[inline]
    pub fn height(mut self, h: f32) -> Self {
        self.opts.height = h;
        self
    }

    #[inline]
    pub fn with_opts(mut self, opts: &LayoutOpts) -> Self {
        self.opts = *opts;
        self
    }

    pub fn show<R>(self, body: impl FnOnce(&mut Frame<'_>) -> R) -> R {
        let raw = self.opts.to_raw();
        unsafe { sys::optics_ui_stack_begin(self.frame.ui, &raw) };
        let r = body(self.frame);
        unsafe { sys::optics_ui_stack_end(self.frame.ui) };
        r
    }
}

/// Fluent builder for 2D grid containers (ADR-0104).
pub struct GridBuilder<'a, 'frame> {
    frame: &'a mut Frame<'frame>,
    opts: sys::optics_ui_grid_opts,
}

impl<'a, 'frame> GridBuilder<'a, 'frame> {
    #[inline]
    fn finite_pos(v: f32) -> f32 {
        if v.is_finite() && v > 0.0 { v } else { 0.0 }
    }

    pub(crate) fn new(frame: &'a mut Frame<'frame>, columns: u32) -> Self {
        let mut opts: sys::optics_ui_grid_opts = unsafe { std::mem::zeroed() };
        opts.columns = columns.max(1) as std::os::raw::c_int;
        opts.cross = sys::optics_ui_align::OPTICS_UI_STRETCH;
        Self { frame, opts }
    }

    /// Set horizontal gap between columns in logical px.
    #[inline]
    pub fn col_gap(mut self, px: f32) -> Self {
        self.opts.col_gap = Self::finite_pos(px);
        self
    }

    /// Set vertical gap between rows in logical px.
    #[inline]
    pub fn row_gap(mut self, px: f32) -> Self {
        self.opts.row_gap = Self::finite_pos(px);
        self
    }

    /// Set both column and row gaps to the same value.
    #[inline]
    pub fn gap(mut self, px: f32) -> Self {
        let g = Self::finite_pos(px);
        self.opts.col_gap = g;
        self.opts.row_gap = g;
        self
    }

    /// Set container padding in logical px. Accepts `f32`, `(f32, f32)`, `[f32; 4]`, or [`Insets`].
    #[inline]
    pub fn padding(mut self, insets: impl Into<Insets>) -> Self {
        self.opts.padding = insets.into().to_raw();
        self
    }

    /// Set horizontal and vertical container padding in logical px.
    #[inline]
    pub fn padding_xy(mut self, h: f32, v: f32) -> Self {
        self.opts.padding = Insets::xy(h, v).to_raw();
        self
    }

    /// Set uniform row height (0 = content-measured).
    #[inline]
    pub fn row_height(mut self, px: f32) -> Self {
        self.opts.row_height = Self::finite_pos(px);
        self
    }

    /// Set cross-axis alignment.
    #[inline]
    pub fn cross(mut self, align: Align) -> Self {
        self.opts.cross = align.raw();
        self
    }

    /// Set cell horizontal alignment.
    #[inline]
    pub fn align(mut self, align: Align) -> Self {
        self.opts.align = align.raw();
        self
    }

    /// Set columns spanned in an enclosing grid.
    #[inline]
    pub fn col_span(mut self, span: i32) -> Self {
        self.opts.box_.col_span = span.max(0);
        self
    }

    /// Set rows spanned in an enclosing grid.
    #[inline]
    pub fn row_span(mut self, span: i32) -> Self {
        self.opts.box_.row_span = span.max(0);
        self
    }

    /// Set explicit 1-based grid position (col, row).
    #[inline]
    pub fn grid_at(mut self, col: i32, row: i32) -> Self {
        self.opts.box_.grid_col = col.max(0);
        self.opts.box_.grid_row = row.max(0);
        self
    }

    /// Set explicit width in logical px.
    #[inline]
    pub fn width(mut self, w: f32) -> Self {
        self.opts.box_.width = Self::finite_pos(w);
        self
    }

    /// Set explicit height in logical px.
    #[inline]
    pub fn height(mut self, h: f32) -> Self {
        self.opts.box_.height = Self::finite_pos(h);
        self
    }

    /// Set flex grow factor.
    #[inline]
    pub fn flex(mut self, factor: f32) -> Self {
        self.opts.box_.flex = Self::finite_pos(factor);
        self
    }

    /// Set background fill color.
    #[inline]
    pub fn bg(mut self, color: Color) -> Self {
        self.opts.bg = color.raw();
        self
    }

    /// Set independent per-corner radii `(tl, tr, br, bl)` in logical px.
    /// Accepts `f32` (uniform), `[f32; 4]`, or [`CornerRadii`].
    #[inline]
    pub fn corner_radii(mut self, radii: impl Into<CornerRadii>) -> Self {
        self.opts.corner_radii = types::raw_corner_radii(radii.into());
        self
    }

    /// Set continuous corner curvature (`0.0` = circular arc, `1.0` = G2 squircle).
    #[inline]
    pub fn corner_curvature(mut self, curvature: f32) -> Self {
        self.opts.corner_curvature = types::clamp_curvature(curvature);
        self
    }

    /// Set border stroke color.
    #[inline]
    pub fn border(mut self, color: Color) -> Self {
        self.opts.border = color.raw();
        self
    }

    /// Set border stroke width in logical px.
    #[inline]
    pub fn border_width(mut self, width: f32) -> Self {
        self.opts.border_width = Self::finite_pos(width);
        self
    }

    /// Restrict border stroke to specific edges.
    #[inline]
    pub fn border_edges(mut self, edges: BorderEdges) -> Self {
        self.opts.border_edges = edges.0;
        self
    }

    /// Set optional soft elevation drop shadow under the grid background.
    #[inline]
    pub fn shadow(mut self, shadow: Shadow) -> Self {
        self.opts.shadow = shadow.to_raw();
        self
    }

    /// Execute the body within the grid container.
    pub fn show<R>(self, body: impl FnOnce(&mut Frame<'_>) -> R) -> R {
        unsafe { sys::optics_ui_grid_begin(self.frame.ui, &self.opts) };
        let r = body(self.frame);
        unsafe { sys::optics_ui_grid_end(self.frame.ui) };
        r
    }
}

/// Length of the inline buffer [`NulTerminated`] hands to C.
///
/// Widget ids and the labels that ride on them are short; 128 bytes covers
/// every id in practice and the overwhelming majority of labels. Longer text
/// (a track title, a paragraph) falls back to the heap.
pub(crate) const CSTR_INLINE: usize = 128;

/// A NUL-terminated view of a `&str` for the C surface.
///
/// `CString::new` allocates, and every widget call passes at least one id — a
/// page with forty widgets paid ~120 mallocs per frame from this binding alone.
/// That defeats the zero-allocation steady-state frame the C side guarantees
/// (ADR-0109): `tests/ui/test_zero_alloc.c` interposes the C allocator and
/// cannot see allocations the Rust wrapper makes on its way in, so the
/// invariant held in C and leaked out here.
///
/// The buffer is inline for short strings and heap-backed otherwise. Usage is
/// unchanged (`c.as_ptr()`), and the pointer is valid for as long as the value
/// lives — which is the enclosing call, exactly like the `CString` it replaces.
pub(crate) struct NulTerminated<const N: usize> {
    inline: [u8; N],
    heap: Option<CString>,
}

impl<const N: usize> NulTerminated<N> {
    pub(crate) fn new(value: &str) -> Self {
        // An interior NUL would silently truncate the C string; that is a
        // programming error in the caller's id or label, not a runtime
        // condition, so it is loud.
        assert!(
            !value.as_bytes().contains(&0),
            "string passed to a widget contains an interior NUL"
        );
        if value.len() < N {
            let mut inline = [0_u8; N];
            inline[..value.len()].copy_from_slice(value.as_bytes());
            Self { inline, heap: None }
        } else {
            Self {
                inline: [0_u8; N],
                heap: Some(CString::new(value).expect("interior NUL checked above")),
            }
        }
    }

    pub(crate) fn as_ptr(&self) -> *const std::ffi::c_char {
        match &self.heap {
            Some(heap) => heap.as_ptr(),
            None => self.inline.as_ptr().cast(),
        }
    }
}

/// Build a NUL-terminated view, panicking on an interior NUL (a programming
/// error in the caller's literal, not a runtime condition).
pub(crate) fn cstr(s: &str) -> NulTerminated<CSTR_INLINE> {
    NulTerminated::new(s)
}

#[cfg(test)]
mod transition_tests {
    use super::*;

    #[test]
    fn approach_snaps_on_first_frame_eases_and_respects_reduced_motion() {
        let mut ui = Ui::headless().expect("headless ui");
        let input = Input::new((320.0, 200.0), 1.0 / 60.0);

        // First observation snaps directly to target without pending animation.
        let mut first = 0.0;
        ui.frame(&input, |frame| {
            first = frame.approach("##lift", 1.0, 12.0);
        });
        assert!((first - 1.0).abs() < 1e-5);
        assert!(!ui.anim_pending());

        // Changing target eases smoothly and marks anim_pending until settled.
        let mut prev = first;
        let mut settled = false;
        for _ in 0..90 {
            let mut cur = 0.0;
            ui.frame(&input, |frame| {
                cur = frame.approach("##lift", 0.0, 12.0);
            });
            assert!(cur <= prev && cur >= 0.0);
            prev = cur;
            if !ui.anim_pending() {
                settled = true;
                break;
            }
        }
        assert!(settled);
        assert!(prev.abs() < 1e-4);

        // Reduced motion resolves in a single frame with anim_pending == false.
        ui.set_reduced_motion(true);
        let mut snapped = 0.0;
        ui.frame(&input, |frame| {
            assert!(frame.reduced_motion());
            snapped = frame.approach("##lift", 1.0, 12.0);
        });
        assert!((snapped - 1.0).abs() < 1e-5);
        assert!(!ui.anim_pending());
    }

    #[test]
    fn node_motion_tracks_hover_and_active_even_with_transparent_hover_bg() {
        let mut ui = Ui::headless().expect("headless ui");
        let mut input = Input::new((320.0, 200.0), 1.0 / 60.0);

        let build = |frame: &mut Frame<'_>| -> (NodeMotion, Response) {
            let mut pre = NodeMotion::default();
            let mut resp = Response::default();
            frame.column().width(320.0).height(200.0).show(|frame| {
                pre = frame.motion("##custom-btn");
                let (r, ()) = frame
                    .row()
                    .id_label("##custom-btn", "Play")
                    .width(60.0)
                    .height(40.0)
                    .bg(Color::TRANSPARENT)
                    .show(|frame| {
                        frame.label("Play");
                    });
                resp = r;
            });
            (pre, resp)
        };

        let run_frame = |ui: &mut Ui, input: &Input| -> (NodeMotion, Response) {
            let out = ui.frame(input, build);
            let snap = ui.snapshot().expect("snapshot");
            ui.activate(&snap).expect("activate");
            out
        };

        // Frame 1: lay out a frameless pressable row.
        let (first_motion, _) = run_frame(&mut ui, &input);
        assert_eq!(first_motion, NodeMotion::default());

        // Frame 2: read arranged rect from response and hover its center on Frame 3.
        let (_, r2) = run_frame(&mut ui, &input);
        let rect = r2.rect;
        assert!(rect.w > 0.0 && rect.h > 0.0, "arranged rect={rect:?}");

        // Frame 3: hover inside rect and verify eased hover_t > 0.
        input.set_cursor(rect.x + rect.w * 0.5, rect.y + rect.h * 0.5);
        let (_, r3) = run_frame(&mut ui, &input);
        assert!(r3.hovered, "expected hovered inside {rect:?}");
        assert!(
            r3.hover_t > 0.0 && r3.hover_t < 1.0,
            "expected eased hover_t in (0,1), got {}",
            r3.hover_t
        );
        assert!(ui.anim_pending());

        // Frame 4: reading frame.motion("##custom-btn") before building returns the eased value.
        let (pre_motion, _) = run_frame(&mut ui, &input);
        assert!(pre_motion.hover_t > 0.0);
    }

    #[test]
    fn memo_skips_clean_subtree_and_rebuilds_on_version_change() {
        let mut ui = Ui::headless().expect("headless ui");
        let mut input = Input::new((640.0, 480.0), 1.0 / 60.0);
        input.set_cursor(600.0, 450.0);

        let mut runs = 0u32;
        let rebuilt1 = ui.frame(&input, |f| {
            f.memo("sidebar", 1, |f| {
                runs += 1;
                f.label("Static");
                let _ = f.button("Click");
            })
        });
        assert!(rebuilt1);
        assert_eq!(runs, 1);

        let rebuilt2 = ui.frame(&input, |f| {
            f.memo("sidebar", 1, |f| {
                runs += 1;
                f.label("Static");
                let _ = f.button("Click");
            })
        });
        assert!(!rebuilt2);
        assert_eq!(runs, 1);

        let rebuilt3 = ui.frame(&input, |f| {
            f.memo("sidebar", 2, |f| {
                runs += 1;
                f.label("Updated");
                let _ = f.button("Click");
            })
        });
        assert!(rebuilt3);
        assert_eq!(runs, 2);
    }

    #[test]
    fn for_each_and_caller_scope_produce_zero_duplicate_ids() {
        let mut ui = Ui::headless().expect("headless ui");
        let input = Input::new((640.0, 480.0), 1.0 / 60.0);
        let items = [(10u64, "Same"), (20u64, "Same"), (30u64, "Same")];

        ui.frame(&input, |f| {
            f.column().show(|f| {
                f.for_each(
                    items,
                    |(id, _)| *id,
                    |f, (_, label)| {
                        let _ = f.button(label);
                    },
                );
                f.caller_scope(|f| {
                    let _ = f.button("Same");
                });
                f.caller_scope(|f| {
                    let _ = f.button("Same");
                });
            });
        });

        let stats = ui.stats();
        assert_eq!(stats.duplicate_count, 0);
    }

    #[test]
    fn reactive_memo_view_tracks_signal_version_automatically() {
        use std::cell::Cell;
        use std::rc::Rc;

        let mut ui = Ui::headless().expect("headless ui");
        let mut input = Input::new((640.0, 480.0), 1.0 / 60.0);
        input.set_cursor(600.0, 450.0);

        let (count, set_count) = crate::reactive::create_signal(1u32);
        let renders = Rc::new(Cell::new(0u32));

        struct CountingView {
            renders: Rc<Cell<u32>>,
            count: crate::reactive::ReadSignal<u32>,
        }
        impl crate::view::View for CountingView {
            fn render(&self, frame: &mut Frame<'_>) {
                self.renders.set(self.renders.get() + 1);
                frame.label(&format!("count={}", self.count.get_untracked()));
            }
        }

        let memo = crate::view::MemoView::reactive(
            "reactive-panel",
            vec![count.version_handle()],
            CountingView {
                renders: renders.clone(),
                count: count.clone(),
            },
        );

        ui.frame(&input, |f| crate::view::View::render(&memo, f));
        assert_eq!(renders.get(), 1);

        // Clean frame: signal unchanged -> skipped!
        ui.frame(&input, |f| crate::view::View::render(&memo, f));
        assert_eq!(renders.get(), 1);

        // Mutate signal -> version bumps automatically -> rebuilds!
        set_count.set(2);
        ui.frame(&input, |f| crate::view::View::render(&memo, f));
        assert_eq!(renders.get(), 2);
    }

    #[test]
    #[should_panic(expected = "duplicate sibling ID")]
    fn panic_on_duplicate_id_catches_collisions() {
        let mut ui = Ui::headless().expect("headless ui");
        ui.set_panic_on_duplicate_id(true);
        let input = Input::new((640.0, 480.0), 1.0 / 60.0);
        ui.frame(&input, |f| {
            f.column().show(|f| {
                let _ = f.button("Same");
                let _ = f.button("Same");
            });
        });
    }
}
