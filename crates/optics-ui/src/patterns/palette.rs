//! Command palette: modal search over a host-owned command table (ADR-0188).

use crate::{Frame, TextBuf};
use optics_ui_sys as sys;
use std::ffi::CString;

/// One command the palette can activate.
#[derive(Clone, Debug)]
pub struct PaletteCommand {
    pub label: String,
    pub hint: Option<String>,
    pub icon: sys::optics_ui_icon_id,
    pub disabled: bool,
}

impl PaletteCommand {
    pub fn new(label: impl Into<String>) -> Self {
        Self {
            label: label.into(),
            hint: None,
            icon: sys::optics_ui_icon_id::OPTICS_UI_ICON_NONE,
            disabled: false,
        }
    }

    pub fn hint(mut self, hint: impl Into<String>) -> Self {
        self.hint = Some(hint.into());
        self
    }

    pub fn icon(mut self, icon: impl Into<optics_ui_sys::optics_ui_icon_id>) -> Self {
        self.icon = icon.into();
        self
    }

    pub fn disabled(mut self, disabled: bool) -> Self {
        self.disabled = disabled;
        self
    }
}

/// What the palette did this frame.
#[derive(Debug, Clone, Copy)]
pub struct PaletteResult {
    /// Index into the command slice activated this frame, or -1.
    pub activated: i32,
    pub open: bool,
    pub visible_count: u32,
}

/// Builder for a command palette.
#[derive(Clone, Debug)]
pub struct Palette {
    id: String,
    label: Option<String>,
    placeholder: Option<String>,
    empty_text: Option<String>,
    width: f32,
    max_height: f32,
}

impl Palette {
    pub fn new(id: impl Into<String>) -> Self {
        Self {
            id: id.into(),
            label: None,
            placeholder: None,
            empty_text: None,
            width: 0.0,
            max_height: 0.0,
        }
    }

    /// Accessible name of the dialog announced by assistive technology.
    pub fn label(mut self, label: impl Into<String>) -> Self {
        self.label = Some(label.into());
        self
    }

    /// Search input placeholder text (defaults to `"Type a command…"`).
    pub fn placeholder(mut self, placeholder: impl Into<String>) -> Self {
        self.placeholder = Some(placeholder.into());
        self
    }

    /// Empty-state text shown when no command matches (defaults to `"No matching commands"`).
    pub fn empty_text(mut self, empty_text: impl Into<String>) -> Self {
        self.empty_text = Some(empty_text.into());
        self
    }

    pub fn width(mut self, width: f32) -> Self {
        self.width = width;
        self
    }

    pub fn max_height(mut self, height: f32) -> Self {
        self.max_height = height;
        self
    }

    /// Show the palette. `open` is the host-owned visibility flag; the palette
    /// clears it on activation or Escape. `query` is the persistent search
    /// text the field edits (keep it across frames so the filter survives).
    pub fn show(
        &self,
        frame: &mut Frame<'_>,
        commands: &[PaletteCommand],
        open: &mut bool,
        query: &mut TextBuf,
    ) -> PaletteResult {
        let id_c = CString::new(self.id.as_str()).unwrap_or_default();
        let label_c = self.label.as_deref().and_then(|l| CString::new(l).ok());
        let placeholder_c = self
            .placeholder
            .as_deref()
            .and_then(|p| CString::new(p).ok());
        let empty_text_c = self
            .empty_text
            .as_deref()
            .and_then(|e| CString::new(e).ok());
        let labels: Vec<CString> = commands
            .iter()
            .map(|c| CString::new(c.label.as_str()).unwrap_or_default())
            .collect();
        let hints: Vec<Option<CString>> = commands
            .iter()
            .map(|c| {
                c.hint
                    .as_ref()
                    .map(|h| CString::new(h.as_str()).unwrap_or_default())
            })
            .collect();
        let c_cmds: Vec<sys::optics_ui_palette_command> = commands
            .iter()
            .enumerate()
            .map(|(i, c)| sys::optics_ui_palette_command {
                label: labels[i].as_ptr(),
                hint: hints[i].as_ref().map_or(std::ptr::null(), |h| h.as_ptr()),
                icon: c.icon,
                disabled: c.disabled,
            })
            .collect();

        let (qptr, qcap) = query.raw_parts_mut();
        let opts = sys::optics_ui_palette_opts {
            id: id_c.as_ptr(),
            label: label_c
                .as_ref()
                .map(|c| c.as_ptr())
                .unwrap_or(std::ptr::null()),
            placeholder: placeholder_c
                .as_ref()
                .map(|c| c.as_ptr())
                .unwrap_or(std::ptr::null()),
            empty_text: empty_text_c
                .as_ref()
                .map(|c| c.as_ptr())
                .unwrap_or(std::ptr::null()),
            open: open as *mut bool,
            query: qptr,
            query_cap: qcap,
            commands: c_cmds.as_ptr(),
            command_count: c_cmds.len() as u32,
            highlight: std::ptr::null_mut(),
            width: self.width,
            max_height: self.max_height,
        };
        let r = unsafe { sys::optics_ui_palette(frame.as_raw(), &opts) };
        PaletteResult {
            activated: r.activated,
            open: r.open,
            visible_count: r.visible_count,
        }
    }
}
