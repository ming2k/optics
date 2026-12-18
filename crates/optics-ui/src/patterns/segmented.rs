//! Segmented control pattern.
//!
//! Binding contract: a steady-state frame must not allocate. The C control
//! reads a caller-owned array of `(label, icon, disabled)` and copies what it
//! needs into its frame arena, so the wrapper's only job is to present that
//! array. Doing it with owned `String`s and one `CString` per label — as this
//! module used to — cost every segmented control in the app one allocation per
//! item per frame, for labels that are almost always `&'static str`.
//!
//! Labels are therefore borrowed (`Cow`), NUL termination is stack-based
//! ([`crate::cstr`]), and both staging buffers are reused across calls.

use crate::{CSTR_INLINE, Frame, NulTerminated, cstr};
use std::borrow::Cow;
use std::cell::RefCell;

/// An item in a segmented control.
#[derive(Clone, Debug)]
pub struct SegmentedItem<'a> {
    pub label: Option<Cow<'a, str>>,
    pub icon: optics_ui_sys::optics_ui_icon_id,
    pub disabled: bool,
}

impl<'a> SegmentedItem<'a> {
    pub fn text(label: impl Into<Cow<'a, str>>) -> Self {
        Self {
            label: Some(label.into()),
            icon: optics_ui_sys::optics_ui_icon_id::OPTICS_UI_ICON_NONE,
            disabled: false,
        }
    }

    pub fn icon(icon: impl Into<optics_ui_sys::optics_ui_icon_id>) -> Self {
        Self {
            label: None,
            icon: icon.into(),
            disabled: false,
        }
    }

    pub fn icon_text(
        icon: impl Into<optics_ui_sys::optics_ui_icon_id>,
        label: impl Into<Cow<'a, str>>,
    ) -> Self {
        Self {
            label: Some(label.into()),
            icon: icon.into(),
            disabled: false,
        }
    }
}

thread_local! {
    /// Reused NUL-terminated labels. `take`/`replace` rather than `borrow_mut`
    /// so a nested segmented control borrows a second buffer instead of
    /// panicking on a re-entrant borrow.
    static LABEL_SCRATCH: RefCell<Vec<NulTerminated<CSTR_INLINE>>> = const { RefCell::new(Vec::new()) };
    /// Reused C item array presented to the control.
    static ITEM_SCRATCH: RefCell<Vec<optics_ui_sys::optics_ui_segmented_item>> =
        const { RefCell::new(Vec::new()) };
}

/// Builder for segmented control presentation.
#[derive(Clone, Debug)]
pub struct SegmentedControl<'a> {
    id: Cow<'a, str>,
    height: f32,
    min_item_width: f32,
    compact: bool,
}

impl<'a> SegmentedControl<'a> {
    pub fn new(id: impl Into<Cow<'a, str>>) -> Self {
        Self {
            id: id.into(),
            height: 0.0,
            min_item_width: 0.0,
            compact: true,
        }
    }

    pub fn height(mut self, height: f32) -> Self {
        self.height = height;
        self
    }

    pub fn min_item_width(mut self, min_w: f32) -> Self {
        self.min_item_width = min_w;
        self
    }

    pub fn compact(mut self, compact: bool) -> Self {
        self.compact = compact;
        self
    }

    /// Show the control from plain labels and return whether the selection
    /// changed.
    ///
    /// The common case is a row of text tabs. Taking `&[&str]` directly skips
    /// the `Vec<SegmentedItem>` the general form needs, so a labels-only
    /// control does not allocate at all.
    pub fn show_labels(
        &self,
        frame: &mut Frame<'_>,
        labels: &[&str],
        selected_index: &mut usize,
    ) -> bool {
        let mut label_bufs = LABEL_SCRATCH.with(RefCell::take);
        label_bufs.clear();
        label_bufs.reserve(labels.len());
        for label in labels {
            label_bufs.push(cstr(label));
        }

        let mut c_items = ITEM_SCRATCH.with(RefCell::take);
        c_items.clear();
        c_items.reserve(labels.len());
        for label in &label_bufs {
            c_items.push(optics_ui_sys::optics_ui_segmented_item {
                label: label.as_ptr(),
                icon: optics_ui_sys::optics_ui_icon_id::OPTICS_UI_ICON_NONE,
                disabled: false,
            });
        }

        let changed = self.present(frame, &c_items, selected_index);
        LABEL_SCRATCH.with(|scratch| scratch.replace(label_bufs));
        ITEM_SCRATCH.with(|scratch| scratch.replace(c_items));
        changed
    }

    /// Hand one staged item array to the control and report its answer.
    fn present(
        &self,
        frame: &mut Frame<'_>,
        c_items: &[optics_ui_sys::optics_ui_segmented_item],
        selected_index: &mut usize,
    ) -> bool {
        let id_c = cstr(&self.id);
        let mut raw_sel = u32::try_from(*selected_index).unwrap_or(0);
        let opts = optics_ui_sys::optics_ui_segmented_opts {
            id: id_c.as_ptr(),
            items: c_items.as_ptr(),
            item_count: u32::try_from(c_items.len()).unwrap_or(0),
            selected_index: &mut raw_sel,
            height: self.height,
            min_item_width: self.min_item_width,
            compact: self.compact,
        };

        // SAFETY: `frame` is a live frame; every pointer in `opts` outlives the
        // call, and the control copies what it keeps into the frame arena.
        let changed = unsafe { optics_ui_sys::optics_ui_segmented_control(frame.as_raw(), &opts) };
        if changed {
            *selected_index = raw_sel as usize;
        }
        changed
    }

    /// Show the segmented control and return whether the selection changed.
    pub fn show(
        &self,
        frame: &mut Frame<'_>,
        items: &[SegmentedItem<'_>],
        selected_index: &mut usize,
    ) -> bool {
        let mut labels = LABEL_SCRATCH.with(RefCell::take);
        labels.clear();
        labels.reserve(items.len());
        for item in items {
            labels.push(cstr(item.label.as_deref().unwrap_or("")));
        }

        let mut c_items = ITEM_SCRATCH.with(RefCell::take);
        c_items.clear();
        c_items.reserve(items.len());
        for (index, item) in items.iter().enumerate() {
            c_items.push(optics_ui_sys::optics_ui_segmented_item {
                // An icon-only item reports a null label, as before.
                label: item
                    .label
                    .as_ref()
                    .map_or(std::ptr::null(), |_| labels[index].as_ptr()),
                icon: item.icon,
                disabled: item.disabled,
            });
        }

        let changed = self.present(frame, &c_items, selected_index);
        LABEL_SCRATCH.with(|scratch| scratch.replace(labels));
        ITEM_SCRATCH.with(|scratch| scratch.replace(c_items));
        changed
    }
}
