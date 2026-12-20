//! Modal dialog pattern: scrim + centered elevation surface + title/close
//! chrome compiled from the same `place`/band primitives every host uses
//! (ADR-0060). The host owns visibility and the body; the pattern owns the
//! overlay stacking and size presets (matching the desktop dialog scale).

use crate::{Align, Band, Color, Frame, IconId, LayoutOpts, PlaceMode, PlaceOpts, Rect};

/// Canonical modal dialog sizes in logical pixels. Prefer a preset over
/// ad-hoc dimensions so dialogs feel consistent across an application.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct DialogSize {
    pub width: f32,
    pub height: f32,
}

impl DialogSize {
    /// Small confirmation / compact form.
    pub const NORMAL: Self = Self {
        width: 480.0,
        height: 368.0,
    };
    /// Standard dialog with room for a list or form.
    pub const LARGE: Self = Self {
        width: 680.0,
        height: 600.0,
    };
    /// Wide settings/manager surface.
    pub const XLARGE: Self = Self {
        width: 880.0,
        height: 680.0,
    };

    pub const fn new(width: f32, height: f32) -> Self {
        Self { width, height }
    }
}

/// Result of one dialog frame.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct DialogChrome {
    /// The title-row close button was activated this frame.
    pub close_clicked: bool,
}

/// Builder for a modal dialog shell.
#[derive(Debug, Clone)]
pub struct Dialog<'a> {
    id: &'a str,
    title: &'a str,
    size: DialogSize,
    close_icon: Option<IconId>,
    scrim_color: Color,
}

impl<'a> Dialog<'a> {
    pub fn new(id: &'a str, title: &'a str) -> Self {
        Self {
            id,
            title,
            size: DialogSize::LARGE,
            close_icon: None,
            scrim_color: Color::rgba(0, 0, 0, 110),
        }
    }

    pub fn size(mut self, size: DialogSize) -> Self {
        self.size = size;
        self
    }

    /// Glyph for the title-row close button. When `None`, a text `Close`
    /// button is used so the chrome remains usable without an icon pack.
    pub fn close_icon(mut self, icon: IconId) -> Self {
        self.close_icon = Some(icon);
        self
    }

    pub fn scrim_color(mut self, color: Color) -> Self {
        self.scrim_color = color;
        self
    }

    /// Draw the scrim, elevated surface, and title/close row, then invoke
    /// `body` inside the dialog's column. Returns `None` only if the placed
    /// surface could not be opened.
    pub fn show<R>(
        &self,
        frame: &mut Frame<'_>,
        display: (f32, f32),
        body: impl FnOnce(&mut Frame<'_>) -> R,
    ) -> Option<(DialogChrome, R)> {
        let theme = frame.theme();
        let viewport = Rect {
            x: 0.0,
            y: 0.0,
            w: display.0.max(1.0),
            h: display.1.max(1.0),
        };
        frame.push_id(self.id);
        let scrim_opts = PlaceOpts {
            band: Band::Backdrop,
            mode: PlaceMode::Exact,
            rect: viewport,
            interactive: true,
            layout: LayoutOpts {
                bg: self.scrim_color,
                ..LayoutOpts::default()
            },
            ..PlaceOpts::default()
        };
        let _ = frame.place("scrim", &scrim_opts, |_| {});

        let layout = LayoutOpts {
            width: self.size.width.min((viewport.w - 32.0).max(160.0)),
            height: self.size.height.min((viewport.h - 32.0).max(120.0)),
            gap: 8.0,
            padding: 14.0.into(),
            bg: theme.surface_elevated(),
            border: theme.border(),
            border_width: 1.0,
            corner_radii: (theme.corner_radius() + 6.0).into(),
            shadow: theme.overlay_shadow(),
            cross: Align::Stretch,
            ..LayoutOpts::default()
        };
        let surface_opts = PlaceOpts {
            band: Band::Modal,
            mode: PlaceMode::Centered,
            bounds: viewport,
            interactive: true,
            layout,
            ..PlaceOpts::default()
        };
        let out = frame.place("surface", &surface_opts, |frame| {
            let mut close_clicked = false;
            frame.row().items_center().gap(8.0).show(|f| {
                f.heading(self.title, 2);
                f.flex(1.0);
                match self.close_icon {
                    Some(icon) => {
                        if f.icon_action("close", icon)
                            .subtle()
                            .size(28.0, 28.0)
                            .tooltip("Close")
                            .show()
                            .clicked
                        {
                            close_clicked = true;
                        }
                    }
                    None => {
                        if f.action("Close")
                            .id("close")
                            .subtle()
                            .size(68.0, 28.0)
                            .show()
                            .clicked
                        {
                            close_clicked = true;
                        }
                    }
                }
            });
            frame.separator();
            let body_result = body(frame);
            (close_clicked, body_result)
        });
        frame.pop_id();
        out.map(|(close_clicked, body)| (DialogChrome { close_clicked }, body))
    }
}
