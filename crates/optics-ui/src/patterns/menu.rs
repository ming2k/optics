//! Menu patterns: a popup menu and a menubar.
//!
//! Binding contract: a steady-state frame must not allocate. A popup menu is
//! *drawn* on every frame it stays open, so its staging buffers cannot be owned
//! per call. Labels and shortcuts borrow (`Cow`) — they are almost always
//! `&'static str` or a borrowed title — and the C staging buffers are reused
//! per thread. The previous shape allocated a `CString` per label, a
//! `CString` per shortcut, three `Vec`s and an owned `String` per item, on the
//! thread that draws the UI, for as long as the user kept the menu open.

use crate::{CSTR_INLINE, Frame, NulTerminated, Rect, cstr};
use std::borrow::Cow;
use std::cell::RefCell;

/// An item in a popup menu.
#[derive(Clone, Debug)]
pub struct MenuItem<'a> {
    pub label: Cow<'a, str>,
    pub icon: optics_ui_sys::optics_ui_icon_id,
    pub shortcut: Option<Cow<'a, str>>,
    pub disabled: bool,
    pub is_separator: bool,
    pub children: std::ops::Range<usize>,
    pub checked: bool,
    pub keep_open: bool,
}

impl<'a> MenuItem<'a> {
    pub fn new(label: impl Into<Cow<'a, str>>) -> Self {
        Self {
            label: label.into(),
            icon: optics_ui_sys::optics_ui_icon_id(0),
            shortcut: None,
            children: 0..0,
            checked: false,
            keep_open: false,
            disabled: false,
            is_separator: false,
        }
    }

    pub fn separator() -> Self {
        Self {
            label: Cow::Borrowed(""),
            icon: optics_ui_sys::optics_ui_icon_id(0),
            shortcut: None,
            children: 0..0,
            checked: false,
            keep_open: false,
            disabled: true,
            is_separator: true,
        }
    }

    pub fn icon(mut self, icon: impl Into<optics_ui_sys::optics_ui_icon_id>) -> Self {
        self.icon = icon.into();
        self
    }

    pub fn shortcut(mut self, shortcut: impl Into<Cow<'a, str>>) -> Self {
        self.shortcut = Some(shortcut.into());
        self
    }

    /// Forward range in the full item slice, after the current level.
    pub fn submenu(mut self, children: std::ops::Range<usize>) -> Self {
        self.children = children;
        self
    }

    /// Expose checked state to assistive technology. Supply the visible icon separately.
    pub fn checked(mut self, checked: bool) -> Self {
        self.checked = checked;
        self
    }

    /// Keep the entire menu open when this leaf is invoked.
    pub fn keep_open(mut self, keep_open: bool) -> Self {
        self.keep_open = keep_open;
        self
    }

    pub fn disabled(mut self, disabled: bool) -> Self {
        self.disabled = disabled;
        self
    }
}

thread_local! {
    /// Reused NUL-terminated labels/shortcuts and the C item array.
    /// `take`/`replace` rather than `borrow_mut`, so a nested menu borrows a
    /// second set instead of panicking on a re-entrant borrow.
    static LABELS: RefCell<Vec<NulTerminated<CSTR_INLINE>>> = const { RefCell::new(Vec::new()) };
    static SHORTCUTS: RefCell<Vec<NulTerminated<CSTR_INLINE>>> = const { RefCell::new(Vec::new()) };
    static ITEMS: RefCell<Vec<optics_ui_sys::optics_ui_menu_item>> = const { RefCell::new(Vec::new()) };
}

/// Builder for an anchored popup menu (`optics_ui_popup_menu`): opens and
/// closes like any place, by its id (`Frame::place_toggle`), in the same id
/// scope as the `show` call.
#[derive(Clone, Debug)]
pub struct PopupMenu<'a> {
    id: &'a str,
    width: f32,
    item_height: f32,
    root_count: usize,
}

impl<'a> PopupMenu<'a> {
    pub fn new(id: &'a str) -> Self {
        Self {
            id,
            width: 0.0,
            item_height: 0.0,
            root_count: 0,
        }
    }

    /// Menu width in logical px (`0.0` = the 180 px default).
    pub fn width(mut self, width: f32) -> Self {
        self.width = width;
        self
    }

    /// Row height in logical px (`0.0` = the 28 px default).
    pub fn item_height(mut self, height: f32) -> Self {
        self.item_height = height;
        self
    }

    /// Number of leading items at the root. Zero displays the entire slice.
    pub fn root_count(mut self, count: usize) -> Self {
        self.root_count = count;
        self
    }

    /// Draw the menu if open. Returns the leaf index in the full slice.
    pub fn show(
        &self,
        frame: &mut Frame<'_>,
        anchor: Rect,
        items: &[MenuItem<'_>],
    ) -> Option<usize> {
        show_menu(frame, self, anchor, items)
    }
}

fn show_menu(
    frame: &mut Frame<'_>,
    menu: &PopupMenu<'_>,
    anchor: Rect,
    items: &[MenuItem<'_>],
) -> Option<usize> {
    let id_c = cstr(menu.id);

    let mut labels = LABELS.with(RefCell::take);
    labels.clear();
    labels.reserve(items.len());
    for item in items {
        labels.push(cstr(&item.label));
    }

    let mut shortcuts = SHORTCUTS.with(RefCell::take);
    shortcuts.clear();
    shortcuts.reserve(items.len());
    for item in items {
        shortcuts.push(cstr(item.shortcut.as_deref().unwrap_or("")));
    }

    let mut raw_items = ITEMS.with(RefCell::take);
    raw_items.clear();
    raw_items.reserve(items.len());
    for (index, item) in items.iter().enumerate() {
        raw_items.push(optics_ui_sys::optics_ui_menu_item {
            label: labels[index].as_ptr(),
            icon: item.icon,
            // A null shortcut is the "no shortcut" spelling the control reads.
            shortcut: item
                .shortcut
                .as_ref()
                .map_or(std::ptr::null(), |_| shortcuts[index].as_ptr()),
            disabled: item.disabled,
            is_separator: item.is_separator,
            child_start: u32::try_from(item.children.start).unwrap_or(u32::MAX),
            child_count: u32::try_from(item.children.len()).unwrap_or(u32::MAX),
            checked: item.checked,
            keep_open: item.keep_open,
        });
    }

    let raw_opts = optics_ui_sys::optics_ui_menu_opts {
        id: id_c.as_ptr(),
        anchor: anchor.to_raw(),
        root_count: u32::try_from(menu.root_count).unwrap_or(u32::MAX),
        items: raw_items.as_ptr(),
        item_count: u32::try_from(raw_items.len()).unwrap_or(0),
        width: if menu.width.is_finite() && menu.width > 0.0 {
            menu.width
        } else {
            0.0
        },
        item_height: if menu.item_height.is_finite() && menu.item_height > 0.0 {
            menu.item_height
        } else {
            0.0
        },
    };

    // SAFETY: `frame` is a live frame; every pointer in `raw_opts` outlives the
    // call, and the control copies what it keeps into the frame arena.
    let chosen = unsafe { optics_ui_sys::optics_ui_popup_menu(frame.as_raw(), &raw_opts) };

    LABELS.with(|scratch| scratch.replace(labels));
    SHORTCUTS.with(|scratch| scratch.replace(shortcuts));
    ITEMS.with(|scratch| scratch.replace(raw_items));

    if chosen < 0 {
        None
    } else {
        usize::try_from(chosen).ok()
    }
}
/// A menubar entry: a title and the id of the popup it opens.
#[derive(Clone, Debug)]
pub struct MenubarItem<'a> {
    pub title: Cow<'a, str>,
    pub menu_id: Cow<'a, str>,
}

impl<'a> MenubarItem<'a> {
    pub fn new(title: impl Into<Cow<'a, str>>, menu_id: impl Into<Cow<'a, str>>) -> Self {
        Self {
            title: title.into(),
            menu_id: menu_id.into(),
        }
    }
}

thread_local! {
    static BAR_TITLES: RefCell<Vec<NulTerminated<CSTR_INLINE>>> = const { RefCell::new(Vec::new()) };
    static BAR_IDS: RefCell<Vec<NulTerminated<CSTR_INLINE>>> = const { RefCell::new(Vec::new()) };
    static BAR_ITEMS: RefCell<Vec<optics_ui_sys::optics_ui_menubar_item>> =
        const { RefCell::new(Vec::new()) };
}

/// Render a horizontal menu bar. Returns the active open menu index (if any)
/// and its anchor rect.
pub fn menubar(
    frame: &mut Frame<'_>,
    id: &str,
    items: &[MenubarItem<'_>],
) -> (Option<usize>, Option<Rect>) {
    let id_c = cstr(id);

    let mut titles = BAR_TITLES.with(RefCell::take);
    titles.clear();
    titles.reserve(items.len());
    let mut menu_ids = BAR_IDS.with(RefCell::take);
    menu_ids.clear();
    menu_ids.reserve(items.len());
    for item in items {
        titles.push(cstr(&item.title));
        menu_ids.push(cstr(&item.menu_id));
    }

    let mut raw_items = BAR_ITEMS.with(RefCell::take);
    raw_items.clear();
    raw_items.reserve(items.len());
    for index in 0..items.len() {
        raw_items.push(optics_ui_sys::optics_ui_menubar_item {
            title: titles[index].as_ptr(),
            menu_id: menu_ids[index].as_ptr(),
        });
    }

    let mut anchor_rect = optics_ui_sys::optics_gfx_rect {
        x: 0.0,
        y: 0.0,
        w: 0.0,
        h: 0.0,
    };

    let opts = optics_ui_sys::optics_ui_menubar_opts {
        id: id_c.as_ptr(),
        items: raw_items.as_ptr(),
        item_count: u32::try_from(raw_items.len()).unwrap_or(0),
        out_anchor: &mut anchor_rect,
    };
    // SAFETY: `frame` is live; every pointer in `opts` outlives the call.
    let open_idx = unsafe { optics_ui_sys::optics_ui_menubar(frame.as_raw(), &opts) };

    BAR_TITLES.with(|scratch| scratch.replace(titles));
    BAR_IDS.with(|scratch| scratch.replace(menu_ids));
    BAR_ITEMS.with(|scratch| scratch.replace(raw_items));

    if open_idx < 0 {
        return (None, None);
    }
    (
        usize::try_from(open_idx).ok(),
        Some(Rect::from_raw(anchor_rect)),
    )
}
