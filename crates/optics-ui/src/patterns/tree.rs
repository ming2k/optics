//! TreeView pattern.

use crate::Frame;
use std::ffi::CString;

/// Item configuration for TreeView.
#[derive(Clone, Debug)]
pub struct TreeItem {
    /// Stable identity, unique within the list. Rows are keyed on it, so focus,
    /// hover and the keyboard cursor stay on the item when a sibling collapses
    /// or the list reorders. 0 leaves the item keyed by position.
    pub id: u64,
    pub label: String,
    pub icon: optics_ui_sys::optics_ui_icon_id,
    pub depth: u32,
    pub is_leaf: bool,
    pub expanded: bool,
    pub selected: bool,
    pub badge: Option<String>,
}

impl TreeItem {
    pub fn new(label: impl Into<String>) -> Self {
        Self {
            id: 0,
            label: label.into(),
            icon: optics_ui_sys::optics_ui_icon_id(0),
            depth: 0,
            is_leaf: false,
            expanded: false,
            selected: false,
            badge: None,
        }
    }

    /// Give the item a stable identity (see [`TreeItem::id`]).
    pub fn id(mut self, id: u64) -> Self {
        self.id = id;
        self
    }

    pub fn depth(mut self, depth: u32) -> Self {
        self.depth = depth;
        self
    }

    pub fn leaf(mut self, is_leaf: bool) -> Self {
        self.is_leaf = is_leaf;
        self
    }

    pub fn expanded(mut self, expanded: bool) -> Self {
        self.expanded = expanded;
        self
    }

    pub fn selected(mut self, selected: bool) -> Self {
        self.selected = selected;
        self
    }

    pub fn icon(mut self, icon: impl Into<optics_ui_sys::optics_ui_icon_id>) -> Self {
        self.icon = icon.into();
        self
    }

    pub fn badge(mut self, badge: impl Into<String>) -> Self {
        self.badge = Some(badge.into());
        self
    }
}

/// Action resulting from tree view interaction.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum TreeAction {
    None,
    Select(usize),
    Toggle(usize),
    Activate(usize),
}

/// Builder for TreeView presentation.
#[derive(Clone, Debug)]
pub struct TreeView {
    id: String,
    label: Option<String>,
    height: f32,
    row_height: f32,
    indent_per_level: f32,
    focus_selected: bool,
}

impl TreeView {
    pub fn new(id: impl Into<String>) -> Self {
        Self {
            id: id.into(),
            label: None,
            height: 0.0,
            row_height: 26.0,
            indent_per_level: 16.0,
            focus_selected: false,
        }
    }

    /// Accessible name of the tree, announced by assistive technology.
    pub fn label(mut self, label: impl Into<String>) -> Self {
        self.label = Some(label.into());
        self
    }

    pub fn height(mut self, h: f32) -> Self {
        self.height = h;
        self
    }

    pub fn row_height(mut self, h: f32) -> Self {
        self.row_height = h;
        self
    }

    pub fn indent_per_level(mut self, indent: f32) -> Self {
        self.indent_per_level = indent;
        self
    }

    /// Move keyboard focus to the selected row this frame (e.g. after the
    /// selection changed outside the tree), so arrow keys act on it at once.
    pub fn focus_selected(mut self, focus: bool) -> Self {
        self.focus_selected = focus;
        self
    }

    pub fn show(&self, frame: &mut Frame<'_>, items: &mut [TreeItem]) -> TreeAction {
        let id_c = CString::new(self.id.as_str()).unwrap_or_default();
        let label_c = self.label.as_deref().and_then(|l| CString::new(l).ok());
        let label_cstrings: Vec<CString> = items
            .iter()
            .map(|it| CString::new(it.label.as_str()).unwrap_or_default())
            .collect();

        let badge_cstrings: Vec<Option<CString>> = items
            .iter()
            .map(|it| it.badge.as_deref().and_then(|b| CString::new(b).ok()))
            .collect();

        let mut raw_items: Vec<optics_ui_sys::optics_ui_tree_item> = items
            .iter()
            .enumerate()
            .map(|(i, it)| optics_ui_sys::optics_ui_tree_item {
                id: it.id,
                label: label_cstrings[i].as_ptr(),
                icon: it.icon,
                depth: it.depth,
                is_leaf: it.is_leaf,
                expanded: it.expanded,
                selected: it.selected,
                badge: badge_cstrings[i]
                    .as_ref()
                    .map(|cs| cs.as_ptr())
                    .unwrap_or(std::ptr::null()),
            })
            .collect();

        let raw_opts = optics_ui_sys::optics_ui_tree_opts {
            id: id_c.as_ptr(),
            label: label_c
                .as_ref()
                .map(|cs| cs.as_ptr())
                .unwrap_or(std::ptr::null()),
            items: raw_items.as_mut_ptr(),
            item_count: raw_items.len() as u32,
            height: self.height,
            row_height: self.row_height,
            indent_per_level: self.indent_per_level,
            focus_selected: self.focus_selected,
        };

        let act = unsafe { optics_ui_sys::optics_ui_tree_view(frame.as_raw(), &raw_opts) };

        // Copy back expanded state
        for (it, raw) in items.iter_mut().zip(&raw_items) {
            it.expanded = raw.expanded;
        }

        match act.kind {
            optics_ui_sys::optics_ui_tree_action_kind::OPTICS_UI_TREE_ACTION_SELECT => {
                TreeAction::Select(act.index as usize)
            }
            optics_ui_sys::optics_ui_tree_action_kind::OPTICS_UI_TREE_ACTION_TOGGLE => {
                TreeAction::Toggle(act.index as usize)
            }
            optics_ui_sys::optics_ui_tree_action_kind::OPTICS_UI_TREE_ACTION_ACTIVATE => {
                TreeAction::Activate(act.index as usize)
            }
            _ => TreeAction::None,
        }
    }
}
