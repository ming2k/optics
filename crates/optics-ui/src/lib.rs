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
//! Widget `.tooltip()` hints expose an accessible description immediately.
//! After 500 ms over the same widget, the hint opens by the pointer and
//! stays there until dismissal. [`PlaceOpts::tooltip`] places an explicit
//! overlay at a rectangle and leaves its lifetime to the caller.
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

mod a11y;
pub mod builders;
mod context;
mod error;
mod feedback;
mod frame;
mod icon;
mod input;
mod layout;
pub mod motion;
pub mod patterns;
pub mod reactive;
mod skin;
mod snapshot;
mod strings;
#[cfg(test)]
mod tests;
mod theme;
mod types;
pub mod view;

pub use a11y::{A11yNode, A11yRole, AnnouncementPriority, a11y_flags};
pub use builders::{
    ButtonBuilder, ImageBuilder, ImageFit, LabelBuilder, ScrollAnchor, ScrollBuilder,
    SelectableBuilder, SpanHit, TextEditBuilder, TextSpan, ViewportBuilder,
};
pub use context::Ui;
pub use error::{Error, GfxDiagnostic};
pub use feedback::{FeedbackEvent, FeedbackKind};
pub use frame::{FlexBuilder, Frame, GridBuilder, StackBuilder, TextBuf};
pub use icon::{IconId, IconPath, VectorIcon};
pub use input::{CanvasDrag, Input, KeyEvent, MouseButton, PointerKind, key, mods};
pub use layout::{
    Band, BorderEdges, Insets, LayoutOpts, PlaceMode, PlaceOpts, Shadow, TextOverflow,
};
pub use optics_gfx::CornerRadii;
pub use patterns::{SegmentedControl, SegmentedItem};
pub use skin::*;
pub use snapshot::Snapshot;
use strings::{CSTR_INLINE, NulTerminated, cstr};
pub use theme::{Style, Theme};
pub use types::{
    Align, ButtonVariant, CheckboxAppearance, Color, CursorHint, CursorPolicy, DndDropInfo,
    FontFaceDesc, FontFamily, Icon, KeyConvention, LabelOpts, NodeMotion, Overflow, PreeditMark,
    Rect, Response, SelectableOpts, SkinFn, SliderOpts, Stats, StyleResolved, TextEditOpts,
    TextLine, TextMetrics, WidgetContent, WidgetKind, WidgetRecord, WidgetState,
};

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
