//! Fluent, self-contained widget builders backed 1:1 by C23 `optics_ui_box`
//! descriptors (ADR-0082, ADR-0181).
//!
//! Every layout hint (`id`, `flex`, `width`, `height`, `style`, `tooltip`,
//! `disabled`) travels directly on the widget's single descriptor rather than
//! through floating `push_id` / `size_next` / `flex` / `push_style` state.

mod action;
mod image;
mod label;
mod textedit;
mod viewport;

pub use action::{ButtonBuilder, SelectableBuilder};
pub use image::{ImageBuilder, ImageFit};
pub use label::{LabelBuilder, SpanHit, TextSpan};
pub use textedit::TextEditBuilder;
pub use viewport::{ScrollAnchor, ScrollBuilder, ViewportBuilder};

use crate::layout::finite_pos;
use crate::{CSTR_INLINE, NulTerminated, Style, sys};

fn fill_box(
    box_: &mut sys::optics_ui_box,
    id: &Option<NulTerminated<CSTR_INLINE>>,
    tooltip: &Option<NulTerminated<CSTR_INLINE>>,
    style: Option<Style>,
) {
    if let Some(c) = id {
        box_.id = c.as_ptr();
    }
    if let Some(c) = tooltip {
        box_.tooltip = c.as_ptr();
    }
    if let Some(st) = style {
        box_.style = st.raw();
    }
}
