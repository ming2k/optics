use crate::{Rect, sys};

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

/// One node from [`crate::Snapshot::accessibility_nodes`].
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

/// Live-region priority (ADR-0191): Polite waits for an idle opportunity,
/// Assertive interrupts current speech.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum AnnouncementPriority {
    Polite,
    Assertive,
}

impl AnnouncementPriority {
    /// Convert from the raw C `optics_ui_announcement_priority` discriminant.
    #[must_use]
    pub fn from_raw(raw: sys::optics_ui_announcement_priority) -> Self {
        match raw {
            sys::optics_ui_announcement_priority::OPTICS_UI_ANNOUNCEMENT_ASSERTIVE => {
                Self::Assertive
            }
            _ => Self::Polite,
        }
    }

    /// Convert to the raw C `optics_ui_announcement_priority` discriminant.
    #[must_use]
    pub fn to_raw(self) -> sys::optics_ui_announcement_priority {
        match self {
            Self::Polite => sys::optics_ui_announcement_priority::OPTICS_UI_ANNOUNCEMENT_POLITE,
            Self::Assertive => {
                sys::optics_ui_announcement_priority::OPTICS_UI_ANNOUNCEMENT_ASSERTIVE
            }
        }
    }
}
