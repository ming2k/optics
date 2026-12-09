//! Runtime vector icons: a typed id and a safe path builder (ADR-0203).
//!
//! Optics ships no icon pack (ADR-0174): applications describe their glyphs
//! as vector paths in a 24×24 box and register them on a context, once —
//! from [`crate::Ui::register_icon`] at startup or [`crate::Frame::register_icon`]
//! on the first frame. Every builder that takes an icon accepts an [`IconId`],
//! a built-in [`crate::Icon`], or a raw `optics_ui_icon_id`.

use crate::Color;
use optics_ui_sys as sys;

/// A registered (or built-in) icon. `IconId::NONE` draws nothing.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]
pub struct IconId(pub sys::optics_ui_icon_id);

impl IconId {
    pub const NONE: Self = Self(sys::optics_ui_icon_id::OPTICS_UI_ICON_NONE);

    #[inline]
    pub fn raw(self) -> sys::optics_ui_icon_id {
        self.0
    }

    #[inline]
    pub fn is_none(self) -> bool {
        self == Self::NONE
    }
}

impl Default for IconId {
    fn default() -> Self {
        Self::NONE
    }
}

impl From<IconId> for sys::optics_ui_icon_id {
    fn from(id: IconId) -> Self {
        id.0
    }
}

impl From<sys::optics_ui_icon_id> for IconId {
    fn from(id: sys::optics_ui_icon_id) -> Self {
        Self(id)
    }
}

impl From<crate::Icon> for IconId {
    fn from(icon: crate::Icon) -> Self {
        Self(icon.raw())
    }
}

/// One path in a 24×24 icon box, built by chaining commands.
#[derive(Debug, Clone, Default)]
pub struct IconPath {
    cmds: Vec<sys::optics_ui_icon_cmd>,
}

impl IconPath {
    pub fn new() -> Self {
        Self::default()
    }

    fn push(mut self, kind: sys::optics_ui_icon_cmd_kind, params: &[f32]) -> Self {
        let mut p = [0.0f32; 6];
        p[..params.len()].copy_from_slice(params);
        self.cmds.push(sys::optics_ui_icon_cmd {
            kind,
            _pad: [0; 3],
            params: p,
        });
        self
    }

    pub fn move_to(self, x: f32, y: f32) -> Self {
        self.push(
            sys::optics_ui_icon_cmd_kind::OPTICS_UI_ICON_CMD_MOVE,
            &[x, y],
        )
    }

    pub fn line_to(self, x: f32, y: f32) -> Self {
        self.push(
            sys::optics_ui_icon_cmd_kind::OPTICS_UI_ICON_CMD_LINE,
            &[x, y],
        )
    }

    pub fn quad_to(self, cx: f32, cy: f32, x: f32, y: f32) -> Self {
        self.push(
            sys::optics_ui_icon_cmd_kind::OPTICS_UI_ICON_CMD_QUAD,
            &[cx, cy, x, y],
        )
    }

    pub fn cubic_to(self, c1x: f32, c1y: f32, c2x: f32, c2y: f32, x: f32, y: f32) -> Self {
        self.push(
            sys::optics_ui_icon_cmd_kind::OPTICS_UI_ICON_CMD_CUBIC,
            &[c1x, c1y, c2x, c2y, x, y],
        )
    }

    pub fn close(self) -> Self {
        self.push(sys::optics_ui_icon_cmd_kind::OPTICS_UI_ICON_CMD_CLOSE, &[])
    }

    pub fn circle(self, cx: f32, cy: f32, r: f32) -> Self {
        self.push(
            sys::optics_ui_icon_cmd_kind::OPTICS_UI_ICON_CMD_CIRCLE,
            &[cx, cy, r],
        )
    }

    pub fn rect(self, x: f32, y: f32, w: f32, h: f32) -> Self {
        self.push(
            sys::optics_ui_icon_cmd_kind::OPTICS_UI_ICON_CMD_RECT,
            &[x, y, w, h],
        )
    }

    pub fn is_empty(&self) -> bool {
        self.cmds.is_empty()
    }
}

/// A vector icon: one or more stroked or filled paths, each in the widget's
/// foreground colour or a fixed one.
#[derive(Debug, Clone, Default)]
pub struct VectorIcon {
    cmds: Vec<sys::optics_ui_icon_cmd>,
    runs: Vec<sys::optics_ui_icon_run>,
}

impl VectorIcon {
    pub fn new() -> Self {
        Self::default()
    }

    fn add(mut self, path: IconPath, paint: sys::optics_ui_icon_paint, color: Color) -> Self {
        if path.cmds.is_empty() {
            return self;
        }
        let first = u32::try_from(self.cmds.len()).unwrap_or(u32::MAX);
        let count = u32::try_from(path.cmds.len()).unwrap_or(u32::MAX);
        self.cmds.extend(path.cmds);
        self.runs.push(sys::optics_ui_icon_run {
            first_cmd: first,
            count,
            color: color.raw(),
            paint,
            _pad: [0; 3],
        });
        self
    }

    /// Stroke `path` in the widget's foreground colour.
    pub fn stroke(self, path: IconPath) -> Self {
        self.add(
            path,
            sys::optics_ui_icon_paint::OPTICS_UI_ICON_PAINT_STROKE,
            Color::TRANSPARENT,
        )
    }

    /// Fill `path` in the widget's foreground colour.
    pub fn fill(self, path: IconPath) -> Self {
        self.add(
            path,
            sys::optics_ui_icon_paint::OPTICS_UI_ICON_PAINT_FILL,
            Color::TRANSPARENT,
        )
    }

    /// Stroke `path` in a fixed colour.
    pub fn stroke_colored(self, path: IconPath, color: Color) -> Self {
        self.add(
            path,
            sys::optics_ui_icon_paint::OPTICS_UI_ICON_PAINT_STROKE,
            color,
        )
    }

    /// Fill `path` in a fixed colour.
    pub fn fill_colored(self, path: IconPath, color: Color) -> Self {
        self.add(
            path,
            sys::optics_ui_icon_paint::OPTICS_UI_ICON_PAINT_FILL,
            color,
        )
    }

    pub fn is_empty(&self) -> bool {
        self.cmds.is_empty()
    }

    /// Register on the context `ui`; shared by `Ui` and `Frame`.
    pub(crate) fn register(&self, ui: *mut sys::optics_ui) -> Option<IconId> {
        if self.cmds.is_empty() {
            return None;
        }
        let desc = sys::optics_ui_icon_desc {
            cmds: self.cmds.as_ptr(),
            count: u32::try_from(self.cmds.len()).ok()?,
            runs: self.runs.as_ptr(),
            run_count: u32::try_from(self.runs.len()).ok()?,
            paint: self.runs[0].paint,
            _pad: [0; 3],
        };
        // SAFETY: `ui` is a live context (the callers' invariant); the command
        // and run arrays outlive the call and are deep-copied by C.
        let id = unsafe { sys::optics_ui_icon_register(ui, &desc) };
        (id != sys::optics_ui_icon_id::OPTICS_UI_ICON_NONE).then_some(IconId(id))
    }
}
