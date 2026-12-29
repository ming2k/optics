/*
 * ui/patterns.h — high-level interaction patterns and compound protocols.
 *
 * Patterns compose primitive widgets into cohesive interaction models:
 *   - Segmented control: contiguous exclusive choice with unified frame.
 *   - Virtual layout math: precise range and padding computation for lists/grids.
 *   - Tab strip: managed tabs with close buttons, elastic item widths, and actions.
 *   - Split pane: interactive divider with clamp and dragging.
 */

#ifndef OPTICS_UI_PATTERNS_H
#define OPTICS_UI_PATTERNS_H

#include <optics/ui.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ================================================================== */
/*  Segmented Control (ADR-0188)                               */
/* ================================================================== */

typedef struct optics_ui_segmented_item {
    const char *label;      /* text or label string (nullptr if icon-only) */
    optics_ui_icon_id icon; /* OPTICS_UI_ICON_NONE if text-only */
    bool disabled;
} optics_ui_segmented_item;

typedef struct optics_ui_segmented_opts {
    const char *id;                        /* identity seed; nullptr = "segmented" */
    const optics_ui_segmented_item *items; /* required */
    uint32_t item_count;
    uint32_t *selected_index; /* required, in-out: the active item */
    float height;             /* 0.0 = resolved theme control height (e.g. 32-38px) */
    float min_item_width;     /* 0.0 = auto intrinsic size per item */
    bool compact;             /* true = compact density */
} optics_ui_segmented_opts;

/* Render a segmented control. Returns true if the active index changed this frame. */
OPTICS_UI_API bool optics_ui_segmented_control(optics_ui *ui, const optics_ui_segmented_opts *opts);

/* ================================================================== */
/*  Virtual Layout Computation (ADR-0188)                      */
/* ================================================================== */

typedef struct optics_ui_virtual_grid_plan {
    uint32_t columns;           /* Resolved number of columns >= 1 */
    float column_width;         /* Actual allocated width per column item */
    float column_gap;           /* Actual horizontal gap between columns */
    float row_pitch;            /* Total vertical step per row (item_height + row_gap) */
    uint32_t total_rows;        /* Total row count */
    uint32_t visible_row_start; /* First visible row index (including overscan) */
    uint32_t visible_row_end;   /* Non-inclusive end visible row index */
    float top_padding;          /* Spacer height before visible range */
    float bottom_padding;       /* Spacer height after visible range */
} optics_ui_virtual_grid_plan;

typedef struct optics_ui_virtual_grid_calc_opts {
    float available_width;
    float viewport_height;
    float scroll_y;
    uint32_t total_items;
    float min_col_width;
    float max_col_width;
    float item_height;
    float target_gap;
    uint32_t overscan_rows;
} optics_ui_virtual_grid_calc_opts;

/* Compute exact virtual grid metrics for a given available width & scroll offset. */
OPTICS_UI_API optics_ui_virtual_grid_plan
optics_ui_virtual_grid_calc(const optics_ui_virtual_grid_calc_opts *opts);

/* ================================================================== */
/*  Tab Strip Pattern (ADR-0188)                               */
/* ================================================================== */

typedef struct optics_ui_tab_item {
    const char *title;
    optics_ui_icon_id icon;
    bool closable;
} optics_ui_tab_item;

typedef enum optics_ui_tab_action_kind : uint32_t {
    OPTICS_UI_TAB_ACTION_NONE = 0,
    OPTICS_UI_TAB_ACTION_SELECT,
    OPTICS_UI_TAB_ACTION_CLOSE,
    OPTICS_UI_TAB_ACTION_NEW,
    OPTICS_UI_TAB_ACTION_MOVE,
} optics_ui_tab_action_kind;

typedef struct optics_ui_tab_action {
    optics_ui_tab_action_kind kind;
    uint32_t index;      /* relevant for SELECT, CLOSE and MOVE (source) */
    uint32_t to;         /* relevant for MOVE: insertion slot AFTER removal of
                            `index` (post-removal coordinates), < previous count */
    bool pressed_on_tab; /* a pointer press landed on an interactive strip
                            element (tab, close or new button) this frame;
                            CSD hosts use it to suppress window dragging so
                            tab drags are not swallowed by the move grab */
} optics_ui_tab_action;

typedef struct optics_ui_tab_strip_opts {
    const char *id;                 /* identity seed; nullptr = "tab_strip" */
    const optics_ui_tab_item *tabs; /* required */
    uint32_t tab_count;
    uint32_t active_index;
    float height;                 /* 0.0 = default ~36px */
    float min_tab_width;          /* e.g. 100.0 */
    float max_tab_width;          /* e.g. 220.0 */
    bool show_new_button;         /* show '+' trailing button */
    optics_ui_icon_id close_icon; /* optional close icon asset */
    optics_ui_icon_id new_icon;   /* optional new-tab icon asset */
} optics_ui_tab_strip_opts;

OPTICS_UI_API optics_ui_tab_action optics_ui_tab_strip(optics_ui *ui,
                                                       const optics_ui_tab_strip_opts *opts);

/* ================================================================== */
/*  Split Pane Divider Pattern (ADR-0188)                      */
/* ================================================================== */

typedef struct optics_ui_split_opts {
    /* Axis the two panes are laid out along. OPTICS_UI_ROW (default): side by
     * side, a vertical bar dragged in x. OPTICS_UI_COLUMN: stacked, a
     * horizontal bar dragged in y. Match the enclosing container's axis. */
    optics_ui_axis axis;
    float min_size;     /* Minimum pane size; <= 0 = 120 */
    float max_size;     /* Maximum pane size; <= min_size = 600 */
    float handle_width; /* Base hit width and optional stroke thickness; <= 0 = 1 */
    float hit_expand;   /* Extra hit width on each side of the boundary; <= 0 = 3 */
} optics_ui_split_opts;

/* Add a resize target centred on the trailing edge of the preceding pane.
 * The handle takes no layout space. Its hit width is handle_width +
 * 2 * hit_expand, and pointer hover and dragging use the resize cursor.
 * A scoped BORDER colour can paint a persistent stroke at the edge.
 * `size` is the in-out width (ROW) or height (COLUMN) of the preceding pane.
 * The pointer delta is applied to that size and clamped to the given limits.
 * The handle is a Tab stop. The arrow keys along its axis move it by 8px,
 * and Home/End jump to the limits. Returns true when `size` changes. */
OPTICS_UI_API bool optics_ui_split_handle(optics_ui *ui, const char *id, float *size,
                                          const optics_ui_split_opts *opts);

/* ================================================================== */
/*  DataGrid Pattern (ADR-0188)                                */
/* ================================================================== */

typedef enum optics_ui_sort_dir : uint32_t {
    OPTICS_UI_SORT_NONE = 0,
    OPTICS_UI_SORT_ASC = 1,
    OPTICS_UI_SORT_DESC = 2,
} optics_ui_sort_dir;

typedef struct optics_ui_datagrid_col {
    const char *title;
    float width;             /* Column width in pixels (0.0 = default 120.0f) */
    float min_width;         /* Minimum constraint (0.0 = 40.0f) */
    optics_ui_sort_dir sort; /* Current sort state */
    bool sortable;           /* Header click triggers sort */
    bool resizable;          /* Divider handle is draggable */
    optics_ui_align align;   /* Cell text alignment */
} optics_ui_datagrid_col;

typedef enum optics_ui_datagrid_action_kind : uint32_t {
    OPTICS_UI_DATAGRID_ACTION_NONE = 0,
    OPTICS_UI_DATAGRID_ACTION_ROW_CLICKED,
    OPTICS_UI_DATAGRID_ACTION_ROW_DOUBLE_CLICKED,
    OPTICS_UI_DATAGRID_ACTION_SORT_CHANGED,
    OPTICS_UI_DATAGRID_ACTION_COL_RESIZED,
} optics_ui_datagrid_action_kind;

typedef struct optics_ui_datagrid_action {
    optics_ui_datagrid_action_kind kind;
    uint32_t row_index;
    uint32_t col_index;
    optics_ui_sort_dir sort_dir;
} optics_ui_datagrid_action;

typedef struct optics_ui_datagrid_opts {
    const char *id;               /* identity seed; nullptr = "datagrid" */
    optics_ui_datagrid_col *cols; /* required, in-out: drag-resizing writes `.width` */
    uint32_t col_count;
    const char *const *cell_texts; /* row-major: cell_texts[row * col_count + col] */
    uint32_t row_count;
    uint32_t *selected_row; /* optional, in-out: the active row */
    float height;           /* Total container height (0.0 = auto/fill) */
    float header_height;    /* Header row height (0.0 = default 32.0f) */
    float row_height;       /* Body row height (0.0 = default 28.0f) */
    bool striped;           /* Alternating zebra background */
} optics_ui_datagrid_opts;

/* Render an interactive data grid with virtualized rows, column resizing,
 * and header sorting. */
OPTICS_UI_API optics_ui_datagrid_action optics_ui_datagrid(optics_ui *ui,
                                                           const optics_ui_datagrid_opts *opts);

/* ================================================================== */
/*  Tree View Pattern (ADR-0188)                               */
/* ================================================================== */

typedef struct optics_ui_tree_item {
    const char *label;
    optics_ui_icon_id icon; /* OPTICS_UI_ICON_NONE = none */
    uint32_t depth;         /* Indentation level (0 = root) */
    bool is_leaf;           /* True if leaf (no expansion chevron) */
    bool expanded;          /* In-out: subtree expanded */
    bool selected;          /* True if row is selected */
    const char *badge;      /* Optional trailing metadata string (nullptr if none) */
    /* Stable identity of this item, unique within the array; 0 = unnamed.
     *
     * Rows are keyed on it, so focus, hover and the keyboard cursor follow the
     * item when a sibling collapses, the list reorders, or an ancestor's subtree
     * disappears — keyed by position they would silently jump to whatever item
     * ends up at that index. An unnamed item falls back to its position and
     * therefore has neither property. Appended, so the fields above keep their
     * offsets (api.md descriptor policy). */
    optics_ui_id id;
} optics_ui_tree_item;

typedef enum optics_ui_tree_action_kind : uint32_t {
    OPTICS_UI_TREE_ACTION_NONE = 0,
    OPTICS_UI_TREE_ACTION_SELECT,
    OPTICS_UI_TREE_ACTION_TOGGLE,
    OPTICS_UI_TREE_ACTION_ACTIVATE,
} optics_ui_tree_action_kind;

typedef struct optics_ui_tree_action {
    optics_ui_tree_action_kind kind;
    uint32_t index; /* Item index in caller's array */
} optics_ui_tree_action;

typedef struct optics_ui_tree_opts {
    const char *id;             /* identity seed; nullptr = "tree_view" */
    optics_ui_tree_item *items; /* required, in-out: toggling writes expansion state */
    uint32_t item_count;
    float height;           /* Container height (0.0 = auto/fill) */
    float row_height;       /* Row height (0.0 = default 26.0f) */
    float indent_per_level; /* Indent in pixels per depth (0.0 = default 16.0f) */
    /* Move keyboard focus to the selected row this frame (e.g. after the
     * selection changed outside the tree), so arrow keys act on it at once. */
    bool focus_selected;
    /* Accessible name of the tree; nullptr = unnamed. Appended (api.md). */
    const char *label;
} optics_ui_tree_opts;

/* Render a tree of `items` (pre-order, each with its depth). Rows under a
 * collapsed item are hidden; a click on a row's chevron toggles it (TOGGLE,
 * with `expanded` already written), a click elsewhere selects it (SELECT). The
 * caller owns selection: mark `selected` on the chosen item, and a change it
 * makes is adopted and scrolled into view. Between such changes the keyboard
 * cursor is the tree's own, so arrow keys are not undone by a selection left
 * behind; a selection inside a collapsed subtree can never be the cursor (it has
 * no row) and the cursor falls back to the collapsed ancestor. The tree is one
 * Tab stop; while focus is inside it, Up/Down/Home/End move the selection,
 * Left collapses or steps to the parent, Right expands or steps to the first
 * child, and Return activates (ACTIVATE). The selected row is scrolled into
 * view whenever it changes. Assistive technology sees a TREE container of
 * TREEITEM rows carrying SELECTED/EXPANDED, as the WAI-ARIA tree pattern
 * expects. Returns the frame's action (kind NONE if none). */
OPTICS_UI_API optics_ui_tree_action optics_ui_tree_view(optics_ui *ui,
                                                        const optics_ui_tree_opts *opts);

/* ================================================================== */
/*  Cascading Menu & MenuBar Pattern (ADR-0188)                */
/* ================================================================== */

typedef struct optics_ui_menu_item {
    const char *label;
    optics_ui_icon_id icon;
    const char *shortcut; /* Trailing shortcut label, e.g. "Ctrl+S" (nullptr if none) */
    bool disabled;
    bool is_separator;
    /* A branch references a forward slice in the same array, wholly after
     * its containing level. Zero count denotes a leaf. */
    uint32_t child_start;
    uint32_t child_count;
    bool checked;   /* accessibility state; supply the desired icon */
    bool keep_open; /* leaf activation leaves the menu chain open */
} optics_ui_menu_item;

typedef struct optics_ui_menu_opts {
    const char *id;                   /* required: the popup's identity */
    optics_gfx_rect anchor;           /* rectangle the menu attaches to */
    const optics_ui_menu_item *items; /* required */
    uint32_t item_count;
    float width;         /* Menu width (0.0 = default 180.0f) */
    float item_height;   /* Menu item height (0.0 = default 28.0f) */
    uint32_t root_count; /* leading root items; zero means all item_count */
} optics_ui_menu_opts;

/* Render an anchored popup menu in OPTICS_UI_BAND_POPUP with auto-flip and transient dismissal.
 * Returns activated leaf index in the full array, or -1 if no item was activated this frame. */
OPTICS_UI_API int32_t optics_ui_popup_menu(optics_ui *ui, const optics_ui_menu_opts *opts);

typedef struct optics_ui_menubar_item {
    const char *title;
    const char *menu_id;
} optics_ui_menubar_item;

typedef struct optics_ui_menubar_opts {
    const char *id;
    const optics_ui_menubar_item *items;
    uint32_t item_count;
    optics_gfx_rect *out_anchor;
} optics_ui_menubar_opts;

/* Render a horizontal menu bar.
 * When an item is clicked, its corresponding menu_id is opened/toggled in OPTICS_UI_BAND_POPUP.
 * Returns index of currently open menu (or -1 if all closed).
 * `opts->out_anchor` receives the bounding rectangle of the active menubar item for popup
 * placement. */
OPTICS_UI_API int32_t optics_ui_menubar(optics_ui *ui, const optics_ui_menubar_opts *opts);

/* ================================================================== */
/*  Command palette (ADR-0188)                                        */
/* ================================================================== */

/* A modal search surface over a host-owned command table. Filtering is a
 * case-insensitive substring match on the label; the query is an ordinary
 * textedit (so selection, IME and paste work), and Up/Down/Enter/Escape are
 * handled by the palette before the field sees them. */
typedef struct optics_ui_palette_command {
    const char *label; /* required */
    const char *hint;  /* optional: shortcut or category, right-aligned */
    optics_ui_icon_id icon;
    bool disabled;
} optics_ui_palette_command;

typedef struct optics_ui_palette_opts {
    const char *id; /* identity seed; nullptr = "palette" */
    bool *open;     /* required, in-out */
    char *query;    /* required, in-out NUL-terminated */
    size_t query_cap;
    const optics_ui_palette_command *commands; /* required */
    uint32_t command_count;
    int32_t *highlight; /* optional out: highlighted command index, -1 = none */
    float width;        /* 0 = 520 logical px */
    float max_height;   /* 0 = 360 logical px (list scrolls inside) */
    /* Accessible name of the dialog; nullptr = "Command palette". Appended. */
    const char *label;
    /* Search input placeholder; nullptr = "Type a command…". Appended. */
    const char *placeholder;
    /* Empty-state text when no command matches; nullptr = "No matching commands". Appended. */
    const char *empty_text;
} optics_ui_palette_opts;

typedef struct optics_ui_palette_result {
    int32_t activated;      /* index into commands activated this frame, or -1 */
    bool open;              /* state after this frame */
    uint32_t visible_count; /* commands matching the query */
} optics_ui_palette_result;

OPTICS_UI_API optics_ui_palette_result optics_ui_palette(optics_ui *ui,
                                                         const optics_ui_palette_opts *opts);

/* ================================================================== */
/*  Toast queue (ADR-0188)                                            */
/* ================================================================== */

/* Bounded, host-owned notification queue. Pushing is allocation-free (the
 * text is copied into the item); rendering ages each item by the frame delta
 * and drops the expired ones. Capacity is compile-time so a queue is a plain
 * value the host can keep in its own state. */
typedef enum optics_ui_toast_level : uint32_t {
    OPTICS_UI_TOAST_INFO = 0,
    OPTICS_UI_TOAST_SUCCESS = 1,
    OPTICS_UI_TOAST_WARNING = 2,
    OPTICS_UI_TOAST_ERROR = 3,
} optics_ui_toast_level;

#define OPTICS_UI_TOAST_CAPACITY 4u
#define OPTICS_UI_TOAST_TEXT_MAX 192u

typedef struct optics_ui_toast_item {
    char text[OPTICS_UI_TOAST_TEXT_MAX];
    optics_ui_toast_level level;
    float remaining_s; /* <= 0 after the next tick: dropped */
    uint32_t serial;   /* stable identity for the card's widget ids */
} optics_ui_toast_item;

typedef struct optics_ui_toast_queue {
    optics_ui_toast_item items[OPTICS_UI_TOAST_CAPACITY];
    uint32_t count;  /* items[0..count-1], oldest first */
    uint32_t serial; /* next identity to hand out */
} optics_ui_toast_queue;

typedef struct optics_ui_toast_desc {
    const char *text; /* required; truncated to OPTICS_UI_TOAST_TEXT_MAX - 1 */
    optics_ui_toast_level level;
    float duration_s; /* 0 = 4 seconds */
} optics_ui_toast_desc;

/* Enqueue one toast. When the queue is full the OLDEST item is dropped, so a
 * burst of errors never hides the newest. */
OPTICS_UI_API void optics_ui_toast_push(optics_ui_toast_queue *queue,
                                        const optics_ui_toast_desc *desc);

typedef struct optics_ui_toast_opts {
    const char *id;               /* identity seed; nullptr = "toasts" */
    optics_ui_toast_queue *queue; /* required */
    float width;                  /* 0 = 320 logical px */
    float margin;                 /* 0 = 16 logical px from the window edges */
} optics_ui_toast_opts;

/* Age the queue by this frame's dt, then render the surviving toasts as one
 * BAND_NOTIFY stack docked bottom-right. Each card has a level accent on its
 * leading edge and a close affordance. Returns the number still queued. */
OPTICS_UI_API uint32_t optics_ui_toast(optics_ui *ui, const optics_ui_toast_opts *opts);

/* ================================================================== */
/*  Progress (ADR-0188 components)                                    */
/* ================================================================== */

/* A read-only determinate progress bar. The value is clamped to [0, 1]; the
 * a11y node is OPTICS_UI_ROLE_PROGRESS with the percentage (or `value_text`)
 * as its value, so a screen reader announces it as a progress indicator, not a
 * slider. */
typedef struct optics_ui_progress_opts {
    optics_ui_box box;
    float value;            /* clamped to [0, 1] */
    const char *label;      /* a11y name; nullptr = "Progress" */
    const char *value_text; /* a11y value; nullptr = "NN%" (or "in progress") */
    float thickness;        /* 0 = 8 logical px; box.height wins when set */
    /* An indeterminate bar advances a fixed-width segment across the track and
     * marks the frame as animating; the host's pacer decides the cadence. */
    bool indeterminate;
} optics_ui_progress_opts;

OPTICS_UI_API optics_ui_response optics_ui_progress(optics_ui *ui,
                                                    const optics_ui_progress_opts *opts);

/* ================================================================== */
/*  Badge (ADR-0188 components)                                       */
/* ================================================================== */

/* A short status pill: filled with tone (default theme accent) with the
 * theme's on-accent text, or outlined in quiet mode. A row container (box.id,
 * geometry and surface style atoms) holds a label, so semantics stay
 * OPTICS_UI_ROLE_LABEL and the text is read exactly as written. Style atoms
 * the caller sets on box.style (BG, FG, BORDER, BORDER_WIDTH, CORNER_RADIUS)
 * override the badge look. The response is the label's. */
typedef struct optics_ui_badge_opts {
    optics_ui_box box;
    const char *text;      /* required */
    optics_gfx_color tone; /* 0 = theme accent */
    float size;            /* 0 = theme font size * 0.8 */
    bool quiet;            /* outlined instead of filled */
} optics_ui_badge_opts;

OPTICS_UI_API optics_ui_response optics_ui_badge(optics_ui *ui, const optics_ui_badge_opts *opts);

/* ================================================================== */
/*  Combobox (ADR-0188)                                               */
/* ================================================================== */

/* Trigger + popup list: one exclusive choice from `items`, opened by clicking
 * the trigger (or Enter/Space on it) and driven by Up/Down/Enter while open.
 * The popup is a transient BAND_POPUP overlay, so the engine's dismissal pass
 * (Escape, click-outside) closes it without the host tracking state. */
typedef struct optics_ui_combobox_item {
    const char *label;      /* required */
    optics_ui_icon_id icon; /* OPTICS_UI_ICON_NONE = none */
    bool disabled;
} optics_ui_combobox_item;

typedef struct optics_ui_combobox_opts {
    const char *id;                       /* identity seed; nullptr = "combobox" */
    const optics_ui_combobox_item *items; /* required */
    uint32_t item_count;
    int32_t *selected;       /* required, in-out; -1 = nothing selected */
    const char *placeholder; /* shown while *selected < 0 */
    optics_ui_box box;       /* trigger geometry; width 0 = 200 logical px */
    float item_height;       /* 0 = 28 logical px */
    float popup_width;       /* 0 = trigger width */
} optics_ui_combobox_opts;

typedef struct optics_ui_combobox_result {
    optics_ui_id id;         /* trigger node id (for focus/automation) */
    optics_gfx_rect trigger; /* trigger rect from the last solved frame */
    bool open;               /* popup is open after this frame's build */
    bool changed;            /* *selected changed this frame */
} optics_ui_combobox_result;

OPTICS_UI_API optics_ui_combobox_result optics_ui_combobox(optics_ui *ui,
                                                           const optics_ui_combobox_opts *opts);

/* A searchable exclusive choice. The query is local to each opening.
 * Selection indices always refer to the unfiltered items. The optional
 * item icon is shown as a trailing sample beside the selection check. */
typedef struct optics_ui_search_select_opts {
    optics_ui_combobox_opts combo;
    const char *label; /* accessible trigger name */
    const char *search_hint;
    const char *empty_text;
    optics_ui_icon_id search_icon;
} optics_ui_search_select_opts;

[[nodiscard]] OPTICS_UI_API optics_ui_combobox_result
optics_ui_search_select(optics_ui *ui, const optics_ui_search_select_opts *opts);

/* ================================================================== */
/*  Navigation Stack (ADR-0188)                                       */
/* ================================================================== */

/* A bounded history of opaque route indices with focus save/restore. The host
 * owns the route table and the meaning of each index; ui stores only indices
 * in [0, route_count) and never parses a string. Depth is bounded by
 * OPTICS_UI_NAV_MAX_DEPTH; pushing past it drops the oldest entry. A push
 * after back() truncates the forward tail (browser semantics).
 *
 * The stack lives in the nav scope's retained node state, so it survives
 * frames without a host-side struct, but what a route OWNS stays with the
 * host: out_reachable says what to keep. `route` is the single source of truth:
 * navigation functions write it, and an external write between frames is
 * adopted as a replace() on the current entry (deep links). */
#define OPTICS_UI_NAV_MAX_DEPTH 16

/* The routes the history can still reach (ADR-0198): the current route and
 * every back/forward entry, each once, oldest history position first. Written
 * by optics_ui_nav_end every frame, after every command the frame ran.
 *
 * This is the host's disposal rule, and it is a level, not an event: keep
 * what you hold per route (a view model, loaded data, GPU images) while its
 * route is reachable; dispose it once it is not. Because the whole answer
 * arrives every frame, the rule holds however many commands ran and in what
 * order. A page built this frame and then redirected away (push R, R's build
 * calls replace(S)) is unreachable and gets disposed; a frame the host did
 * not read loses nothing.
 *
 * Bounded by construction: the history holds at most OPTICS_UI_NAV_MAX_DEPTH
 * entries. After a route-table change the history restarts from the current
 * route alone; the host changed the table and drops models keyed by old
 * indices itself.
 *
 * When the nav scope itself stops being built, its history is reaped with it
 * (ADR-0038) and nothing is reported: there is no later nav_end to report
 * through. The host that stopped building the scope knows it did, and
 * disposes everything it kept for that scope. */
typedef struct optics_ui_nav_reachable {
    uint32_t count;
    uint32_t routes[OPTICS_UI_NAV_MAX_DEPTH];
} optics_ui_nav_reachable;

typedef struct optics_ui_nav_opts {
    const char *id;               /* identity seed; nullptr = "nav" */
    uint32_t route_count;         /* required, > 0: size of the host's route table */
    uint32_t *route;              /* required, in-out: current route index */
    optics_ui_layout_opts layout; /* page container geometry/style */
    bool *out_back;               /* optional: history available behind */
    bool *out_forward;            /* optional: history available ahead */
    bool *out_changed;            /* optional: edge-triggered for one frame */
    /* Optional page titles, one per route. A route change announces the new
     * title on ui's polite live-region channel (ADR-0191), so a screen reader
     * hears the page it landed on. */
    const char *const *route_titles;
    /* Optional: written by optics_ui_nav_end, every frame. Read it after
     * optics_ui_nav_end returns and dispose what no listed route owns. */
    optics_ui_nav_reachable *out_reachable;
} optics_ui_nav_opts;

/* Open the navigation scope for this frame (a column container holding the
 * current route's page). Returns false without opening when `ui`/`opts`/
 * `route` is null or `route_count == 0`; call optics_ui_nav_end only when it
 * returned true. */
OPTICS_UI_NODISCARD OPTICS_UI_API bool optics_ui_nav_begin(optics_ui *ui,
                                                           const optics_ui_nav_opts *opts);
OPTICS_UI_API void optics_ui_nav_end(optics_ui *ui);

/* Navigation commands. Legal only inside an open nav scope. Return false (and
 * change nothing) for an out-of-range route or no open scope. */
OPTICS_UI_API bool optics_ui_nav_push(optics_ui *ui, uint32_t route);
OPTICS_UI_API bool optics_ui_nav_replace(optics_ui *ui, uint32_t route);
OPTICS_UI_API bool optics_ui_nav_back(optics_ui *ui);
OPTICS_UI_API bool optics_ui_nav_forward(optics_ui *ui);

#ifdef __cplusplus
}
#endif

#endif /* OPTICS_UI_PATTERNS_H */
