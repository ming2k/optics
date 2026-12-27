//! Combobox pattern: trigger plus a transient popup list (ADR-0188).

use crate::Frame;
use crate::Rect;
use optics_ui_sys as sys;
use std::ffi::CString;

/// One row in a combobox popup.
#[derive(Clone, Debug)]
pub struct ComboBoxItem {
    pub label: String,
    pub icon: sys::optics_ui_icon_id,
    pub disabled: bool,
}

impl ComboBoxItem {
    pub fn new(label: impl Into<String>) -> Self {
        Self {
            label: label.into(),
            icon: sys::optics_ui_icon_id::OPTICS_UI_ICON_NONE,
            disabled: false,
        }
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

/// What the combobox did this frame.
#[derive(Debug, Clone, Copy)]
pub struct ComboBoxResult {
    /// Trigger node id (for focus and automation).
    pub id: sys::optics_ui_id,
    /// Trigger rect from the last solved frame.
    pub trigger: Rect,
    pub open: bool,
    pub changed: bool,
}

/// Builder for a combobox trigger.
#[derive(Clone, Debug)]
pub struct ComboBox {
    id: String,
    search: Option<Search>,
    placeholder: Option<String>,
    width: f32,
    height: f32,
    item_height: f32,
    popup_width: f32,
}

#[derive(Clone, Debug)]
struct Search {
    label: CString,
    hint: CString,
    empty: CString,
    icon: crate::IconId,
}

impl ComboBox {
    /// Open a filtered, virtualized list with a focused search field.
    /// Items retain their original indices. Their icons appear after the labels.
    pub fn searchable(
        mut self,
        label: &str,
        hint: &str,
        empty: &str,
        icon: impl Into<crate::IconId>,
    ) -> Self {
        self.search = Some(Search {
            label: CString::new(label).unwrap_or_default(),
            hint: CString::new(hint).unwrap_or_default(),
            empty: CString::new(empty).unwrap_or_default(),
            icon: icon.into(),
        });
        self
    }

    pub fn new(id: impl Into<String>) -> Self {
        Self {
            id: id.into(),
            search: None,
            placeholder: None,
            width: 200.0,
            height: 32.0,
            item_height: 0.0,
            popup_width: 0.0,
        }
    }

    pub fn placeholder(mut self, text: impl Into<String>) -> Self {
        self.placeholder = Some(text.into());
        self
    }

    pub fn width(mut self, width: f32) -> Self {
        self.width = width;
        self
    }

    pub fn height(mut self, height: f32) -> Self {
        self.height = height;
        self
    }

    pub fn item_height(mut self, height: f32) -> Self {
        self.item_height = height;
        self
    }

    pub fn popup_width(mut self, width: f32) -> Self {
        self.popup_width = width;
        self
    }

    /// Show the combobox. `selected` is `-1` for "nothing selected" and is
    /// clamped into the item range by the engine.
    pub fn show(
        &self,
        frame: &mut Frame<'_>,
        items: &[ComboBoxItem],
        selected: &mut i32,
    ) -> ComboBoxResult {
        let id_c = CString::new(self.id.as_str()).unwrap_or_default();
        let placeholder = self
            .placeholder
            .as_ref()
            .map(|s| CString::new(s.as_str()).unwrap_or_default());
        let labels: Vec<CString> = items
            .iter()
            .map(|i| CString::new(i.label.as_str()).unwrap_or_default())
            .collect();
        let c_items: Vec<sys::optics_ui_combobox_item> = items
            .iter()
            .enumerate()
            .map(|(i, item)| sys::optics_ui_combobox_item {
                label: labels[i].as_ptr(),
                icon: item.icon,
                disabled: item.disabled,
            })
            .collect();

        let opts = sys::optics_ui_combobox_opts {
            id: id_c.as_ptr(),
            items: c_items.as_ptr(),
            item_count: c_items.len() as u32,
            selected: selected as *mut i32,
            placeholder: placeholder
                .as_ref()
                .map_or(std::ptr::null(), |c| c.as_ptr()),
            box_: sys::optics_ui_box {
                width: self.width,
                height: self.height,
                ..Default::default()
            },
            item_height: self.item_height,
            popup_width: self.popup_width,
        };

        let r = if let Some(search) = &self.search {
            let filter = sys::optics_ui_search_select_opts {
                combo: opts,
                label: search.label.as_ptr(),
                search_hint: search.hint.as_ptr(),
                empty_text: search.empty.as_ptr(),
                search_icon: search.icon.raw(),
            };
            // SAFETY: all strings, items and the selection live through this call.
            unsafe { sys::optics_ui_search_select(frame.as_raw(), &filter) }
        } else {
            unsafe { sys::optics_ui_combobox(frame.as_raw(), &opts) }
        };
        ComboBoxResult {
            id: r.id,
            trigger: Rect::from_raw(r.trigger),
            open: r.open,
            changed: r.changed,
        }
    }
}
