//! Higher-level interaction patterns and compound protocols.

pub mod combobox;
pub mod datagrid;
pub mod dialog;
pub mod menu;
pub mod nav;
pub mod palette;
pub mod segmented;
pub mod split;
pub mod tabs;
pub mod toast;
pub mod tree;
pub mod virtual_grid;

pub use combobox::{ComboBox, ComboBoxItem, ComboBoxResult};
pub use datagrid::{DataGrid, DataGridAction, DataGridCol, SortDir};
pub use dialog::{Dialog, DialogChrome, DialogSize};
pub use menu::{MenuItem, MenubarItem, PopupMenu, menubar};
pub use nav::{Nav, NavResult, nav_back, nav_forward, nav_push, nav_replace};
pub use palette::{Palette, PaletteCommand, PaletteResult};
pub use segmented::{SegmentedControl, SegmentedItem};
pub use split::{SplitOpts, split_handle};
pub use tabs::{TabAction, TabItem, TabStrip};
pub use toast::{ToastLevel, ToastQueue};
pub use tree::{TreeAction, TreeItem, TreeView};
pub use virtual_grid::{VirtualGridPlan, virtual_grid_calc};
