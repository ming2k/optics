/*
 * ui/ui.h — immediate-mode façade over a retained-mode core.
 *
 * One library (liboptics_ui), one umbrella header. You write immediate-mode
 * code each frame; ui reconciles it against a retained tree that owns
 * layout, interaction, animation, and the draw list.
 *
 * Design contract (see docs/adr):
 *   - Public symbols are `optics_ui_*`; library internals use an
 *     `optics_ui__*` prefix and are not exported (ADR-0031, ADR-0170).
 *   - Every widget call computes a stable optics_ui_id from an id stack; the
 *     id keys the retained store (ADR-0026, ADR-0027).
 *   - ui draws only through <optics/gfx/canvas.h> (ADR-0025).
 *   - Per frame:
 *       optics_ui_begin(ui, &input) ->
 *       build (optics_ui_row_begin / optics_ui_button / ...) ->
 *       optics_ui_end(ui)            (reconcile, layout, interaction) ->
 *       optics_ui_snapshot_create(...) -> optics_ui_snapshot_submit(...) ->
 * optics_ui_snapshot_activate(...)
 */

#ifndef OPTICS_UI_H
#define OPTICS_UI_H

/* Self-contained: ui.h uses bool, uint32_t, size_t directly and must
 * not rely on gfx headers happening to provide them first. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <optics/gfx/canvas.h>
#include <optics/gfx/core.h>
#include <optics/gfx/math.h>
#include <optics/ui/export.h> /* OPTICS_UI_API — single source of truth */
#include <optics/ui/icon.h>
#include <optics/ui/motion.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ================================================================== */
/*  Visibility                                                        */
/* ================================================================== */
/* OPTICS_UI_API is defined in <optics/ui/export.h>, included above. Do not define */
/* it here: two spellings of one export macro drift apart.              */

#define OPTICS_UI_VERSION_MAJOR 0
#define OPTICS_UI_VERSION_MINOR 0
#define OPTICS_UI_VERSION_PATCH 137

/* Expand macro arguments before stringification. */
#define OPTICS_UI_STRINGIFY_(x) #x
#define OPTICS_UI_STRINGIFY(x) OPTICS_UI_STRINGIFY_(x)

/* Packed integer version, monotonic — identical layout to
 * OPTICS_GFX_VERSION_NUMBER (major in bits 16..23, minor 8..15, patch 0..7).
 * The whole stack shares one versioning scheme so a consumer can check
 * every library it loads the same way. */
#define OPTICS_UI_VERSION_NUMBER                                                                   \
    (((uint32_t)OPTICS_UI_VERSION_MAJOR << 16) | ((uint32_t)OPTICS_UI_VERSION_MINOR << 8) |        \
     (uint32_t)OPTICS_UI_VERSION_PATCH)

OPTICS_UI_API void optics_ui_version(int *major, int *minor, int *patch);
OPTICS_UI_API uint32_t optics_ui_version_number(void);
/* Requires the same major and at least the requested (minor, patch).
 * Pre-1.0 ABI compatibility requires an exact version match. */
OPTICS_UI_API bool optics_ui_version_check(int major, int minor, int patch);
OPTICS_UI_API const char *optics_ui_version_string(void);

/* ================================================================== */
/*  Core types                                                        */
/* ================================================================== */

typedef struct optics_ui optics_ui;           /* opaque context (the retained core) */
typedef struct optics_ui_node optics_ui_node; /* opaque retained node slot          */
typedef struct optics_ui_font optics_ui_font; /* opaque font handle (text seam)     */

typedef uint64_t optics_ui_id; /* stable widget identity; 0 == none  */

typedef enum optics_ui_axis : uint32_t { OPTICS_UI_ROW = 0, OPTICS_UI_COLUMN = 1 } optics_ui_axis;
typedef enum optics_ui_align : uint32_t {
    OPTICS_UI_START = 0,
    OPTICS_UI_CENTER = 1,
    OPTICS_UI_END = 2,
    OPTICS_UI_STRETCH = 3
} optics_ui_align;

/* Per-edge spacing (ADR-0180): independent top / right / bottom / left logical
 * pixels. Mirrors CSS / optics_gfx_corner_radii so containers can express
 * asymmetric horizontal/vertical padding (toolbars, badges, cards) cleanly.
 * Its helpers build the value in a named local rather than a compound literal,
 * because this header is also compiled as C++, which has none. */
typedef struct optics_ui_insets {
    float top;
    float right;
    float bottom;
    float left;
} optics_ui_insets;

OPTICS_UI_INLINE optics_ui_insets optics_ui_insets_all(float v) {
    const optics_ui_insets r = {v, v, v, v};
    return r;
}

OPTICS_UI_INLINE optics_ui_insets optics_ui_insets_xy(float h, float v) {
    const optics_ui_insets r = {v, h, v, h};
    return r;
}

OPTICS_UI_INLINE optics_ui_insets optics_ui_insets_trbl(float t, float r, float b, float l) {
    const optics_ui_insets out = {t, r, b, l};
    return out;
}

/* Edge bitmask for selective container borders (ADR-0180). Zero defaults to
 * OPTICS_UI_EDGE_ALL whenever border_width > 0. */
typedef enum optics_ui_edge : uint32_t {
    OPTICS_UI_EDGE_NONE = 0,
    OPTICS_UI_EDGE_TOP = 1u << 0,
    OPTICS_UI_EDGE_RIGHT = 1u << 1,
    OPTICS_UI_EDGE_BOTTOM = 1u << 2,
    OPTICS_UI_EDGE_LEFT = 1u << 3,
    OPTICS_UI_EDGE_ALL = 0xFu,
} optics_ui_edge;

/* Soft elevation drop shadow for containers and overlays (ADR-0180). Disabled
 * when blur <= 0 or color alpha == 0. */
typedef struct optics_ui_shadow {
    float offset_x;
    float offset_y;
    float blur;
    float spread;
    optics_gfx_color color;
} optics_ui_shadow;

/* Single-line text overflow policy for labels and selectables (ADR-0180).
 * ELLIPSIS is fitted after layout against the solved box, so a run that a
 * flex parent shrinks is truncated in the same frame — never one frame late. */
typedef enum optics_ui_text_overflow : uint32_t {
    OPTICS_UI_TEXT_OVERFLOW_CLIP = 0,
    OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS = 1,
} optics_ui_text_overflow;

typedef enum optics_ui_mouse_button : uint32_t {
    OPTICS_UI_MOUSE_LEFT = 0,
    OPTICS_UI_MOUSE_RIGHT = 1,
    OPTICS_UI_MOUSE_MIDDLE = 2,
} optics_ui_mouse_button;
#define OPTICS_UI_MOUSE_COUNT 3

typedef enum optics_ui_node_phase : uint32_t {
    OPTICS_UI_NODE_ENTERING = 0, /* first frame this id was seen        */
    OPTICS_UI_NODE_STABLE = 1,   /* seen this frame and last frame      */
    OPTICS_UI_NODE_LEAVING = 2,  /* not seen this frame; in grace window */
} optics_ui_node_phase;

/* ================================================================== */
/*  Input snapshot (ADR-0029)                                         */
/* ================================================================== */

#define OPTICS_UI_INPUT_MAX_KEYS 16

/* Portable key sentinels. The application maps platform keycodes to
 * these when filling optics_ui_key_event.key. Codes outside this range pass
 * through untouched (custom shortcuts).
 *
 * Printable ASCII (0x20-0x7E) arrives as key events carrying the ASCII
 * codepoint itself (unshifted: 'a' not 'A') — the window backends
 * guarantee this on every platform, so character shortcuts ('z', ',',
 * space) can be matched straight off optics_ui_key_event.key. Non-ASCII
 * printable input never arrives as a key event; it only enters
 * text_utf8 through the IME/layout commit path. */
#define OPTICS_UI_KEY_ESCAPE 256
#define OPTICS_UI_KEY_TAB 258
#define OPTICS_UI_KEY_RETURN 259
#define OPTICS_UI_KEY_BACKSPACE 260
#define OPTICS_UI_KEY_DELETE 261
#define OPTICS_UI_KEY_LEFT 262
#define OPTICS_UI_KEY_RIGHT 263
#define OPTICS_UI_KEY_HOME 264
#define OPTICS_UI_KEY_END 265
#define OPTICS_UI_KEY_UP 266
#define OPTICS_UI_KEY_DOWN 267
#define OPTICS_UI_KEY_F1 280
#define OPTICS_UI_KEY_F2 281
#define OPTICS_UI_KEY_F3 282
#define OPTICS_UI_KEY_F4 283
#define OPTICS_UI_KEY_F5 284
#define OPTICS_UI_KEY_F6 285
#define OPTICS_UI_KEY_F7 286
#define OPTICS_UI_KEY_F8 287
#define OPTICS_UI_KEY_F9 288
#define OPTICS_UI_KEY_F10 289
#define OPTICS_UI_KEY_F11 290
#define OPTICS_UI_KEY_F12 291

/* Modifier masks for optics_ui_input.mods. */
#define OPTICS_UI_MOD_SHIFT (1u << 0)
#define OPTICS_UI_MOD_CTRL (1u << 1)
#define OPTICS_UI_MOD_ALT (1u << 2)
#define OPTICS_UI_MOD_SUPER (1u << 3)

typedef struct optics_ui_key_event {
    int key;      /* platform keycode */
    bool pressed; /* down edge if true, up edge if false */
    bool repeat;
} optics_ui_key_event;

#define OPTICS_UI_PREEDIT_MAX 256

/* Portable key levels from focus snapshots and accepted non-repeat edges.
 * The level persists across frames and clears on focus loss. The history
 * flag applies only to this frame. Custom ids above F12 are edge-only. */
typedef struct optics_ui_key_state {
    uint32_t down[OPTICS_UI_KEY_F12 / 32 + 1];
    bool overflowed;
} optics_ui_key_state;

typedef enum optics_ui_pointer_kind : uint32_t {
    OPTICS_UI_POINTER_MOUSE = 0,
    OPTICS_UI_POINTER_TOUCH = 1,
    OPTICS_UI_POINTER_PEN = 2,
} optics_ui_pointer_kind;

typedef struct optics_ui_input {
    optics_gfx_point cursor; /* UI-space pixels */
    optics_ui_pointer_kind pointer_kind;
    bool mouse_down[OPTICS_UI_MOUSE_COUNT];
    bool mouse_pressed[OPTICS_UI_MOUSE_COUNT];
    bool mouse_released[OPTICS_UI_MOUSE_COUNT];
    float scroll_x, scroll_y; /* wheel-step deltas */

    uint32_t mods;       /* modifier bitmask */
    char text_utf8[256]; /* committed text this frame; sized for
                            full-sentence IME conversion, not just
                            key-at-a-time input */

    optics_ui_key_event keys[OPTICS_UI_INPUT_MAX_KEYS];
    uint32_t key_count; /* clamped to OPTICS_UI_INPUT_MAX_KEYS on begin */

    optics_gfx_point display_size; /* layout root extent */
    float dt_seconds;              /* frame delta, drives animation */

    /* IME composition in progress this frame; empty when none (ADR-0036).
     * The committed result still arrives through `text_utf8`. */
    char preedit_utf8[OPTICS_UI_PREEDIT_MAX];
    uint32_t preedit_cursor; /* caret byte-offset in preedit */
    uint32_t preedit_sel_lo; /* active clause, byte range    */
    uint32_t preedit_sel_hi;

    /* Precise surface-local pixel deltas from touchpads or other continuous
     * sources. Kept separate from wheel steps so widgets do not multiply
     * finger motion by their line-scroll factor. */
    float scroll_pixels_x, scroll_pixels_y;

    /* IME `delete_surrounding_text` request (ADR: text-input-v3 full).
     * Set by the host when the IME asks the application to remove bytes
     * immediately before/after the current caret; textfield/textarea
     * consume it during their IME update. Both are byte counts in the
     * UTF-8 buffer the host most recently reported via text_utf8 /
     * preedit_utf8; zero means no deletion requested this frame. */
    uint32_t ime_delete_before;
    uint32_t ime_delete_after;
    /* An asynchronous editor can scope changes to one focused widget.
     * Zero accepts the current focus. Selection offsets apply after commit. */
    uint64_t ime_field_id;
    bool ime_selection;
    uint32_t ime_cursor, ime_anchor; /* UTF-8 byte offsets */

    /* A frame can carry both mouse and tablet input. pen_active means the
     * tool is in proximity and down. Report pressure in [0, 1], or 1 for a
     * tool without pressure support. pen_eraser distinguishes the eraser end. */
    bool pen_active;
    float pen_pressure;
    bool pen_eraser;
    optics_ui_key_state key_state;
} optics_ui_input;

[[nodiscard]] static inline bool optics_ui_input_key_down(const optics_ui_input *in, int key) {
    return in && key > 0 && key <= OPTICS_UI_KEY_F12 &&
           (in->key_state.down[key / 32] & (UINT32_C(1) << (key % 32))) != 0;
}

/* Host clipboard interface (ADR-0036). Supplied in optics_ui_desc; optional.
 * Paste is asynchronous (matches Wayland wl_data_device): a request is
 * answered later by the host calling optics_ui_paste. */
typedef struct optics_ui_clipboard {
    void (*request_text)(void *user); /* -> optics_ui_paste */
    void (*set_text)(const char *utf8, size_t len, void *user);
    void *user;
} optics_ui_clipboard;

/* Host Drag-and-Drop interface (ADR-0086). Supplied in optics_ui_desc; optional. */
typedef struct optics_ui_dnd_host {
    int (*start_drag)(const char *text, size_t len, uint32_t actions, void *user);
    void *user;
} optics_ui_dnd_host;

/* ================================================================== */
/*  Interaction result (ADR-0029; state bits ADR-0058)                */
/* ================================================================== */

/* Widget state bits, OR'd into optics_ui_response.state. The interaction core
 * (optics_ui__interact) produces HOVERED/PRESSED/FOCUSED/FOCUS_VISIBLE/DISABLED
 * for every widget; each widget ORs in the bits only it can know —
 * SELECTED from a selection argument, ACTIVE from a toggle value, DRAGGED
 * while a captured pointer drives a value. FOCUS_VISIBLE is FOCUSED via
 * keyboard navigation (Tab traversal); a pointer press focuses without it,
 * so chrome can show a focus ring only for keyboard users. */
typedef enum optics_ui_widget_state : uint32_t {
    OPTICS_UI_STATE_NONE = 0,
    OPTICS_UI_STATE_HOVERED = 1u << 0,       /* cursor over the widget          */
    OPTICS_UI_STATE_PRESSED = 1u << 1,       /* held: captured by the pointer   */
    OPTICS_UI_STATE_FOCUSED = 1u << 2,       /* holds keyboard focus            */
    OPTICS_UI_STATE_FOCUS_VISIBLE = 1u << 3, /* focused via keyboard navigation */
    OPTICS_UI_STATE_DISABLED = 1u << 4,      /* non-interactive                 */
    OPTICS_UI_STATE_SELECTED = 1u << 5,      /* picked out of a set (selectable) */
    OPTICS_UI_STATE_ACTIVE = 1u << 6,        /* on-state of a toggle            */
    OPTICS_UI_STATE_DRAGGED = 1u << 7,       /* captured pointer drives a value */
    OPTICS_UI_STATE_DROP_TARGET = 1u << 8,   /* cursor or drop over target zone */
} optics_ui_widget_state;

typedef struct optics_ui_response {
    optics_ui_id id;
    optics_gfx_rect rect; /* last frame's final_rect (what was hit-tested) */
    bool hovered;
    bool pressed;        /* left button held this frame */
    bool clicked;        /* left press + release inside */
    bool right_clicked;  /* right press + release inside */
    bool middle_clicked; /* middle press + release inside */
    bool changed;        /* value mutated this frame */
    bool focused;
    bool submitted; /* textedit: Return pressed on single-line input */
    bool tabbed;    /* textedit: Tab pressed when accept_tab enabled */
    uint32_t state; /* optics_ui_widget_state bits (ADR-0058) */
    float hover_t;  /* eased hover progress in [0, 1] */
    float active_t; /* eased active/press progress in [0, 1] */
} optics_ui_response;

/* Eased interaction progress for a retained node, read via
 * optics_ui_node_motion_get before opening a custom container or control. */
typedef struct optics_ui_node_motion {
    float hover_t;
    float active_t;
} optics_ui_node_motion;

/* Semantic cursor requested by the hovered ui widget. ui only reports
 * intent; the windowing host remains responsible for mapping it to the
 * platform cursor API once per frame. */
typedef enum optics_ui_cursor_hint : uint32_t {
    OPTICS_UI_CURSOR_DEFAULT = 0,
    OPTICS_UI_CURSOR_POINTER,
    OPTICS_UI_CURSOR_TEXT,
    OPTICS_UI_CURSOR_RESIZE_EW,
    OPTICS_UI_CURSOR_RESIZE_NS,
    OPTICS_UI_CURSOR_GRAB,
    OPTICS_UI_CURSOR_GRABBING,
    OPTICS_UI_CURSOR_BUSY,
    OPTICS_UI_CURSOR_CROSSHAIR,
    OPTICS_UI_CURSOR_NOT_ALLOWED,
    OPTICS_UI_CURSOR_RESIZE_NWSE,
    OPTICS_UI_CURSOR_RESIZE_NESW,
    OPTICS_UI_CURSOR_MOVE,
    OPTICS_UI_CURSOR_COPY,
    OPTICS_UI_CURSOR_ZOOM_IN,
    OPTICS_UI_CURSOR_ZOOM_OUT,
    OPTICS_UI_CURSOR_HIDDEN,
} optics_ui_cursor_hint;

/* ================================================================== */
/*  Accessibility semantics (ADR-0035)                                */
/* ================================================================== */

typedef enum optics_ui_role : uint32_t {
    OPTICS_UI_ROLE_NONE = 0, /* decorative; not surfaced to assistive tech */
    OPTICS_UI_ROLE_GROUP,    /* a semantic grouping container              */
    OPTICS_UI_ROLE_LABEL,
    OPTICS_UI_ROLE_BUTTON,
    OPTICS_UI_ROLE_CHECKBOX,
    OPTICS_UI_ROLE_SLIDER,
    OPTICS_UI_ROLE_DISCLOSURE, /* collapsing header                         */
    OPTICS_UI_ROLE_SCROLLAREA,
    OPTICS_UI_ROLE_TEXTFIELD, /* single-line text input                    */
    OPTICS_UI_ROLE_TEXTAREA,  /* multi-line text input                   */
    OPTICS_UI_ROLE_MENU,      /* popup menu (ADR-0040)                     */
    OPTICS_UI_ROLE_RADIO,
    OPTICS_UI_ROLE_DIALOG,        /* modal dialog window (ADR-0039)            */
    OPTICS_UI_ROLE_PROGRESS,      /* progress indicator; read-only value, NOT a slider */
    OPTICS_UI_ROLE_TABLE,         /* grid container; rows/cells nest beneath   */
    OPTICS_UI_ROLE_ROW,           /* a row inside a TABLE                      */
    OPTICS_UI_ROLE_MENUITEM,      /* item inside a MENU (distinct from BUTTON) */
    OPTICS_UI_ROLE_LINK,          /* inline navigation action (distinct from BUTTON) */
    OPTICS_UI_ROLE_COLUMN_HEADER, /* sortable column of a TABLE             */
    OPTICS_UI_ROLE_TREE,          /* hierarchical container; TREEITEMs nest beneath */
    OPTICS_UI_ROLE_TREEITEM,      /* a row of a TREE (distinct from a TABLE ROW)   */
} optics_ui_role;

/* State bits for optics_ui_semantics.flags. */
enum : uint32_t {
    OPTICS_UI_A11Y_FOCUSED = 1u << 0,
    OPTICS_UI_A11Y_DISABLED = 1u << 1,
    OPTICS_UI_A11Y_CHECKED = 1u << 2,
    OPTICS_UI_A11Y_EXPANDED = 1u << 3,
    OPTICS_UI_A11Y_READONLY = 1u << 4,
    OPTICS_UI_A11Y_SELECTED = 1u << 5, /* selected row/tab/item            */
};

typedef struct optics_ui_semantics {
    optics_ui_role role;
    const char *name;  /* accessible name; arena-owned for the frame */
    const char *value; /* slider readout, field contents, ...        */
    uint32_t flags;
    /* Secondary text assistive technology reads after the name: what a control
     * *is* rather than what it is called (a column's sort direction, a hint).
     * AT-SPI exposes it as Accessible.Description (ADR-0035). Appended, never
     * inserted: api.md freezes the existing offsets of a public value struct. */
    const char *description;
} optics_ui_semantics;

/* Override or enrich the semantics of the most recently built widget —
 * for icon-only controls whose visible label is not the accessible name.
 * Zeroed fields are left at the widget's default; `flags` are OR'd on. */
typedef struct optics_ui_a11y_desc {
    optics_ui_role role;     /* OPTICS_UI_ROLE_NONE = keep the widget default */
    const char *name;        /* nullptr = keep                            */
    const char *value;       /* nullptr = keep                            */
    uint32_t flags;          /* added to the existing state bits        */
    const char *description; /* nullptr = keep; appended (see api.md)  */
} optics_ui_a11y_desc;

OPTICS_UI_API void optics_ui_a11y(optics_ui *ui, const optics_ui_a11y_desc *desc);

/* Read-only walk of the activated snapshot. Failed or skipped presentation
 * leaves its geometry and semantic content unchanged. Visits every node carrying non-decorative
 * semantics in pre-order with its solved bounds and its nearest semantic ancestor. The platform
 * AT-SPI bridge (or a test) consumes it; ui calls no assistive API itself (same host separation
 * as input, ADR-0029). */
typedef void (*optics_ui_a11y_visit_fn)(const optics_ui_semantics *s, optics_gfx_rect bounds,
                                        optics_ui_id id, optics_ui_id parent, void *user);
OPTICS_UI_API void optics_ui_accessibility_walk(const optics_ui *ui, optics_ui_a11y_visit_fn visit,
                                                void *user);

/* Request activation of a widget by id (ADR-0062) — the write direction of
 * the a11y seam. The host's AT bridge (window's AT-SPI Action.DoAction)
 * calls this when an assistive client activates a control; ui records a
 * single pending activation id and the next frame's build reports
 * `clicked` for that node through the normal interaction path
 * (optics_ui__interact), so every focusable widget is activatable without
 * per-widget code.
 *
 * Semantics: the request fires once (single-shot). It is respected only
 * for a node that is focusable and not disabled when built; pointer
 * occlusion does not block it (AT users navigate the semantic tree, not
 * pixels). An unconsumed request is dropped at frame end — a widget that
 * vanished or is disabled simply never fires. Focus moves to the
 * activated node. Threading is the same as optics_ui_paste: the host's main
 * thread, outside optics_ui_begin/end is the intended window, though a call
 * mid-build takes effect for widgets built after it. */
OPTICS_UI_API void optics_ui_a11y_activate(optics_ui *ui, optics_ui_id id);

/* ================================================================== */
/*  Theme tokens                                                      */
/* ================================================================== */

/* Each colour is literal, including transparent (zero). Geometry tokens
 * use their documented fallbacks. To change a few tokens, copy a preset
 * and edit those fields. */
typedef struct optics_ui_theme {
    optics_gfx_color color_bg;
    optics_gfx_color color_fg;
    optics_gfx_color color_accent;
    optics_gfx_color color_border;
    optics_gfx_color color_hover;
    optics_gfx_color color_active;   /* pressed and selected surface fill */
    optics_gfx_color color_disabled; /* also the quiet ink for placeholder text
                                      * and field adornments: the lowest-emphasis
                                      * colour that still reads */
    optics_gfx_color color_error;

    /* Semantic surface tokens (ADR-0105). A borderless theme (border_width
     * == 0) draws control boundaries with these steps instead of strokes, so
     * `color_surface_sunken` must read clearly darker than `color_surface`
     * and `color_bg` — text fields, segmented tracks, sliders and unchecked
     * boxes are filled with it, and a well the colour of its container is an
     * invisible control. */
    optics_gfx_color color_surface;          /* card / container resting surface */
    optics_gfx_color color_surface_sunken;   /* input field / segmented track sunken surface */
    optics_gfx_color color_surface_elevated; /* popup / tooltip / menu elevated surface */

    /* Spacing tokens, with distinct jobs: `padding` is the inset of a
     * CONTAINER (a card or a panel holds its content off its own edge by
     * this much), `gap` is the space between a surface and what it holds —
     * which is what a control row insets by (optics_ui_selectable), so list
     * rows stay rows and do not inflate to the height of a card's inset. */
    float padding;
    float gap;
    float corner_radius;
    float border_width;

    optics_ui_font *font;
    float font_size;
    float icon_size; /* Default glyph/icon box size. 0 = fall back to font_size. */

    /* Non-positive sizes use 24, 20, 16 and 14 scaled by font_size / 14. */
    float font_size_title;
    float font_size_h1;
    float font_size_h2;
    float font_size_h3;

    /* Non-positive weights fall back to 400/700. */
    float font_weight;
    float font_weight_bold;

    /* Scrollbar styling for scroll areas. The thumb sits inset from the
     * container's trailing edge by `scrollbar_edge_inset` and keeps at least
     * `scrollbar_content_gap` of clear breathing room from scrollable content
     * (`scrollbar_width + scrollbar_edge_inset + scrollbar_content_gap` total
     * trailing reservation, satisfied by any trailing scroll padding first).
     * `scrollbar_radius` is the pill corner roundness (use width*0.5 for a
     * fully rounded pill). `scrollbar_min_thumb_h` keeps very long lists
     * grabbable. The three thumb colours are the rest / hover / drag states;
     * `color_scrollbar_track` fills the track height — set its alpha to 0 to
     * hide the track entirely. */
    float scrollbar_width;       /* <= 0 uses 8 */
    float scrollbar_radius;      /* < 0 uses half the width */
    float scrollbar_min_thumb_h; /* <= 0 uses 28 */
    float scrollbar_edge_inset;  /* negative or non-finite uses 0 */
    float scrollbar_content_gap; /* negative or non-finite uses 0 */
    optics_gfx_color color_scrollbar_track;
    optics_gfx_color color_scrollbar_thumb;
    optics_gfx_color color_scrollbar_thumb_hover;
    optics_gfx_color color_scrollbar_thumb_active;
    /* When true, each scroll container fades its own scrollbar in on scroll
     * activity or track hover, holds briefly, and fades back out independently
     * of sibling and ancestor scroll areas. False (default) keeps bars visible. */
    bool scrollbar_auto_hide;

    /* Slider styling. Non-positive geometry tokens fall back to 6 logical px
     * for the track and 14 logical px for the knob. Colour tokens are literal
     * (ADR-0196) and every preset sets them; keeping the knob separate from
     * the fill lets value controls use a high-contrast handle without losing
     * the application's accent on the filled range. */
    float slider_track_thickness;
    float slider_knob_size;
    optics_gfx_color color_slider_track;
    optics_gfx_color color_slider_fill;
    optics_gfx_color color_slider_knob;

    /* Status tones for notifications. Literal, like every other colour. */
    optics_gfx_color color_success;
    optics_gfx_color color_warning;
    /* The one elevation every floating surface (menu, combobox popup, toast,
     * command palette) casts. Disabled when blur <= 0 or alpha == 0. */
    optics_ui_shadow shadow_overlay;
    /* Opt-in focus highlight ring width (logical px). 0.0f (default) keeps
     * minimalist borderless controls free of focus rings; set > 0 (e.g. 1.5f)
     * to draw an accent focus outline. */
    float focus_ring_width;
} optics_ui_theme;

OPTICS_UI_API optics_ui_theme optics_ui_theme_default(void);
OPTICS_UI_API optics_ui_theme optics_ui_theme_dark(void);

/* ================================================================== */
/*  Style cascade (ADR-0058, amended by ADR-0061)                     */
/*                                                                    */
/*  Every field of optics_ui_style is optional. The library reads    */
/*  only fields whose bits are set in the `fields` mask.             */
/*                                                                    */
/*  Resolution is one fixed per-field cascade (ADR-0061):             */
/*      per-call style (optics_ui_box.style)                               */
/*        > nearest enclosing scope (optics_ui_push_style)                 */
/*        > theme                                                     */
/*  Unset fields fall through each layer; the resolver's derivation   */
/*  order (hover/pressed derivation, disabled dim) is unchanged and   */
/*  remains the only adjustment site. With nothing set anywhere the   */
/*  output is the verbatim theme, so default rendering is unchanged.  */
/* ================================================================== */

/* Field tags for optics_ui_style.fields — one bit per optional field. */
typedef enum optics_ui_style_field : uint32_t {
    OPTICS_UI_STYLE_BG = 1u << 0,         /* resting surface           */
    OPTICS_UI_STYLE_BG_HOVER = 1u << 1,   /* hovered surface           */
    OPTICS_UI_STYLE_BG_PRESSED = 1u << 2, /* pressed/selected surface  */
    OPTICS_UI_STYLE_FG = 1u << 3,         /* foreground (text, glyphs) */
    OPTICS_UI_STYLE_BORDER = 1u << 4,     /* border stroke             */
    OPTICS_UI_STYLE_ACCENT = 1u << 5,     /* accent (emphasis colour)    */
    OPTICS_UI_STYLE_CORNER_RADIUS = 1u << 6,
    OPTICS_UI_STYLE_BORDER_WIDTH = 1u << 7,
    OPTICS_UI_STYLE_PADDING = 1u << 8,
    OPTICS_UI_STYLE_GAP = 1u << 9,
    OPTICS_UI_STYLE_FONT_SIZE = 1u << 10,
    OPTICS_UI_STYLE_ICON_SIZE = 1u << 11,     /* glyph/icon box size        */
    OPTICS_UI_STYLE_OUTLINE_COLOR = 1u << 12, /* foreground contour colour  */
    OPTICS_UI_STYLE_OUTLINE_WIDTH = 1u << 13, /* contour radius, logical px */
} optics_ui_style_field;

typedef struct optics_ui_style {
    uint32_t fields; /* OPTICS_UI_STYLE_* mask: which fields below are set */
    optics_gfx_color bg;
    optics_gfx_color bg_hover;
    optics_gfx_color bg_pressed;
    optics_gfx_color fg;
    optics_gfx_color border;
    optics_gfx_color accent;
    float corner_radius;
    float border_width;
    float padding;
    float gap;
    float font_size;
    float icon_size;
    /* Opt-in contour behind foreground content (text, glyphs, images)
     * floating over imagery or translucent backdrops. State-independent
     * decoration atoms: the resolver neither derives nor dims them, and
     * no theme token exists — unset means none. */
    optics_gfx_color outline_color;
    float outline_width;
} optics_ui_style;

/* Empty style: nothing set, everything resolves to the theme. */
#define OPTICS_UI_STYLE_INIT                                                                       \
    {                                                                                              \
    }

static inline optics_ui_style optics_ui_style_init(void) {
    optics_ui_style s = OPTICS_UI_STYLE_INIT;
    return s;
}

/* The output of style resolution (ADR-0058/0061): optics_ui_style with every
 * slot concrete — the per-call > scope > theme cascade, hover/pressed
 * derivation, and the disabled dim have already been applied in the
 * resolver's documented order, so a consumer reads slots directly.
 * `disabled` is the designed disabled-surface colour; optics_ui_style has no
 * instance slot for it, so it is always the theme token. The outline slots
 * resolve to transparent/0 when unset (no theme tokens exist for them).
 * Skins (ADR-0059) receive this in the widget record. */
typedef struct optics_ui_style_resolved {
    optics_gfx_color bg;
    optics_gfx_color bg_hover;
    optics_gfx_color bg_pressed;
    optics_gfx_color fg;
    optics_gfx_color border;
    optics_gfx_color accent;
    optics_gfx_color disabled;
    float corner_radius;
    float border_width;
    float padding;
    float gap;
    float font_size;
    float icon_size;
    optics_gfx_color outline_color;
    float outline_width;
} optics_ui_style_resolved;

/* Scoped style stack (ADR-0061 item 4): every widget declared between
 * optics_ui_push_style and optics_ui_pop_style resolves its unset style atoms
 * against the merged scope — the primitive from which callers build their
 * own design-system scopes ("danger", "sidebar"). This is a strictly
 * nested scope, NOT a floating "applies to the next widget" modifier (the
 * ordering hazard optics_ui_box's documentation rejects): it affects exactly
 * the widgets declared between push and pop, including the terse forms,
 * and optics_ui_begin resets the stack every frame so a forgotten pop cannot
 * leak across frames. Overflow of the scope stack flags optics_ui_overflowed. */
OPTICS_UI_API void optics_ui_push_style(optics_ui *ui, optics_ui_style style);
OPTICS_UI_API void optics_ui_pop_style(optics_ui *ui);

/* ================================================================== */
/*  Text seam (ADR-0033)                                              */
/* ================================================================== */

/* Typeface family for subsequently built widgets. Values mirror
 * optics_text_family so the seam can cast between them. OPTICS_UI_TEXT_FAMILY_DEFAULT
 * keeps the engine's default (sans-serif). Like optics_ui_set_theme, this is a
 * context switch read at widget-build time: set it, build the widgets that
 * need another voice (e.g. a serif display title), then set it back. */
typedef enum optics_ui_text_family : uint32_t {
    OPTICS_UI_TEXT_FAMILY_DEFAULT = 0,
    OPTICS_UI_TEXT_FAMILY_SANS = 1,
    OPTICS_UI_TEXT_FAMILY_SERIF = 2,
    OPTICS_UI_TEXT_FAMILY_MONO = 3,
    OPTICS_UI_TEXT_FAMILY_CUSTOM_BASE = 4,
} optics_ui_text_family;

enum : uint32_t {
    OPTICS_UI_MAX_CUSTOM_FAMILIES = 16,
    OPTICS_UI_MAX_FACES_PER_FAMILY = 32,
};

typedef struct optics_ui_font_face_desc {
    const uint8_t *bytes; /* TTF/OTF/TTC bytes; copied by the engine     */
    size_t size;          /* byte length (> 0)                           */
    uint32_t face_index;  /* face index inside a TTC (0 for single-face) */
    float weight;         /* CSS weight 100..900 (0 => infer from font)  */
    bool italic;          /* true for italic / oblique face              */
} optics_ui_font_face_desc;

typedef struct optics_ui_font_family_desc {
    const optics_ui_font_face_desc *faces; /* 1..N weight/italic faces           */
    size_t face_count;
    /* Next family in the ordered fallback chain: a built-in generic family
     * (SANS/SERIF/MONO; DEFAULT/0 => SANS) or any live custom family handle
     * previously registered on the same context (ADR-0228). */
    optics_ui_text_family fallback;
} optics_ui_font_family_desc;

OPTICS_UI_API void optics_ui_set_text_family(optics_ui *ui, optics_ui_text_family family);
OPTICS_UI_API optics_ui_text_family optics_ui_get_text_family(const optics_ui *ui);

/* Register a custom typeface family from in-memory TTF/OTF/TTC bytes
 * (ADR-0208, ADR-0228). Returns a generational handle usable anywhere an
 * optics_ui_text_family is accepted (optics_ui_set_text_family, styled spans,
 * text widgets, or as another custom family's fallback). */
OPTICS_GFX_NODISCARD OPTICS_UI_API optics_gfx_result optics_ui_register_font_family(
    optics_ui *ui, const optics_ui_font_family_desc *desc, optics_ui_text_family *out_family);

/* Unregister a custom typeface family, releasing its font bytes and slot
 * resources (ADR-0228). Passing nullptr, a built-in family, or a stale handle
 * is a safe no-op. */
OPTICS_UI_API void optics_ui_unregister_font_family(optics_ui *ui, optics_ui_text_family family);

typedef struct optics_ui_text_metrics {
    float width;
    float height;
    float baseline; /* from top */
} optics_ui_text_metrics;

/* Query descriptor, not a widget descriptor: text measurement has no layout
 * box. Widget `optics_ui_*_opts` still begin with `optics_ui_box` at offset 0. */
typedef struct optics_ui_text_measure_opts {
    const char *utf8; /* NUL-terminated text to shape */
    float size_px;    /* 0 uses the engine default */
    float weight;     /* 0 uses the regular slot; >500 selects bold */
} optics_ui_text_measure_opts;

/* The only text entry point layout (ADR-0028 pass 1) may call. Backed
 * by optics_text_measure via the text seam (ADR-0033). */
OPTICS_UI_API optics_ui_text_metrics
optics_ui_text_measure(optics_ui *ui, const optics_ui_text_measure_opts *opts);

/* Release the text engine's scratch buffers and shaping cache with
 * `optics_text_compact`. Call this from the host's idle path to reclaim
 * memory after a large paste. The next layout grows the buffers as needed.
 * Passing nullptr has no effect. */
OPTICS_UI_API void optics_ui_text_compact(optics_ui *ui);

/* ================================================================== */
/*  Widget skins (ADR-0059)                                           */
/*                                                                    */
/*  A widget's last phase — emission of its draw commands — is a      */
/*  replaceable skin function. The widget keeps identity, measuring,  */
/*  interaction, animation, and accessibility; the skin receives a    */
/*  plain-data record (kind + state + bounds + resolved style +       */
/*  content) and is the only code that writes draw commands. Skins    */
/*  are replaceable context-wide (optics_ui_set_skin); nullptr restores the   */
/*  built-in default, so default rendering is unchanged.              */
/* ================================================================== */

typedef enum optics_ui_widget_kind : uint32_t {
    OPTICS_UI_WIDGET_LABEL = 0,
    OPTICS_UI_WIDGET_ICON = 1,
    OPTICS_UI_WIDGET_IMAGE = 2,
    OPTICS_UI_WIDGET_SEPARATOR = 3,
    OPTICS_UI_WIDGET_BUTTON = 4,
    OPTICS_UI_WIDGET_CHECKBOX = 5,
    OPTICS_UI_WIDGET_SELECTABLE = 6,
    OPTICS_UI_WIDGET_SLIDER = 7,
    OPTICS_UI_WIDGET_TEXTEDIT = 8,
    OPTICS_UI_WIDGET_KIND_COUNT,

    /* ---- Host-reserved range (ADR-0073) --------------------------- */
    OPTICS_UI_WIDGET_KIND_USER_BASE = 0x40000000u,
} optics_ui_widget_kind;

/* The boundary is ABI: a future library version must keep the reserved
 * range reserved (hosts bake these values into their own enums). */
static_assert((uint32_t)OPTICS_UI_WIDGET_KIND_USER_BASE == 0x40000000u,
              "user widget-kind base is an ABI boundary (ADR-0073)");
static_assert((uint32_t)OPTICS_UI_WIDGET_KIND_COUNT <= (uint32_t)OPTICS_UI_WIDGET_KIND_USER_BASE,
              "built-in kinds must never enter the host-reserved range");

/* One wrapped line of text for a OPTICS_UI_WIDGET_LABEL record (and the visible
 * body lines of a multiline OPTICS_UI_WIDGET_TEXTEDIT record): the widget owns
 * wrapping / windowing (behaviour), the skin only draws. Strings are
 * borrowed for the frame; coordinates are node-local. */
typedef struct optics_ui_text_line {
    const char *text;
    float x, y; /* slice origin: its line box's top */
    /* Shaped advance of this slice. Recorded on the emitted text command so the
     * rasteriser and damage tracking position the run identically without either
     * re-shaping. */
    float advance;
    /* Resolved line box, from the paragraph authority (ADR-0186). Skins that
     * draw selection or carets use these instead of re-deriving a line height
     * from the font size. */
    float height;
    float baseline; /* from the line top */
    /* Styled slices (labels with spans, ADR-0204). Zero fields mean the
     * record's style. `rise` drops the glyphs below `y` so mixed sizes share
     * the line's baseline; `background` fills the slice's line box. */
    float rise;
    float size;
    float weight;
    optics_gfx_color color;
    optics_gfx_color background;
    optics_ui_text_family family;
    bool italic;
    bool underline;
    bool strikethrough;
} optics_ui_text_line;

typedef enum optics_ui_button_variant : uint32_t {
    OPTICS_UI_BUTTON_DEFAULT = 0,
    OPTICS_UI_BUTTON_PRIMARY = 1,
    OPTICS_UI_BUTTON_SUBTLE = 2,
    OPTICS_UI_BUTTON_LINK = 3,
} optics_ui_button_variant;

typedef enum optics_ui_checkbox_appearance : uint32_t {
    OPTICS_UI_CHECKBOX_BOX = 0,    /* square checkbox */
    OPTICS_UI_CHECKBOX_SWITCH = 1, /* toggle switch */
    OPTICS_UI_CHECKBOX_RADIO = 2,  /* radio circle */
} optics_ui_checkbox_appearance;

/* Aspect-ratio fitting policy for optics_ui_image. */
typedef enum optics_ui_image_fit : uint32_t {
    OPTICS_UI_IMAGE_FILL = 0,    /* stretch to fill the box (default) */
    OPTICS_UI_IMAGE_CONTAIN = 1, /* preserve aspect ratio inside the box, centered */
    OPTICS_UI_IMAGE_COVER = 2,   /* preserve aspect ratio to fill the box, center-cropped */
} optics_ui_image_fit;

/* One visual interval of composition text, in scrolled node coordinates. */
typedef struct optics_ui_preedit_mark {
    optics_gfx_rect rect;
    bool active_clause;
} optics_ui_preedit_mark;

/* Per-kind content payload for optics_ui_widget_record.
 *
 * Borrow contract (ADR-0085): every string/line pointer in this struct
 * is valid only for the skin-emission call that carries it — the widget
 * build path either copies into the frame arena (semantics.name, wrapped
 * lines, preedit display) or points directly at the caller's own label
 * buffer (label/checkbox/selectable/slider), which the caller guarantees
 * is stable through the frame. Skins must not cache these pointers past
 * the emit call; skins that need the text later must copy it. */
typedef struct optics_ui_widget_content {
    const char *label;
    optics_ui_text_metrics text;
    float text_size;
    float text_weight;
    bool compact;
    const optics_ui_text_line *lines;
    int line_count;
    optics_ui_align align;
    optics_ui_icon_id icon;
    float glyph_size;
    optics_gfx_image *image;
    optics_gfx_color tint;
    float ratio;
    bool vertical;
    bool error;
    optics_ui_checkbox_appearance appearance;
    optics_ui_button_variant variant;

    /* TEXTEDIT: text-edit payload. All geometry is node-local and already
     * offset by the field's viewport scroll (ADR-0185), so text, selection,
     * preedit marks and caret may lie outside the box. `edit_inset` is the
     * viewport: the solved box inset by these four edges, which is exactly the
     * region the widget's own caret-following and hit-testing assume. A skin
     * clips to it — `CLIP_PUSH rel = {left, top, box.w - left - right,
     * box.h - top - bottom}` — so the visible viewport and the geometry can
     * never disagree. It is not symmetric: a leading adornment (see `icon`)
     * makes `left` larger than `right`. */
    bool multiline;
    const char *edit_text;
    float edit_text_x;
    float edit_text_y;
    optics_ui_insets edit_inset;
    bool show_placeholder;
    const optics_gfx_rect *sel_rects;
    int sel_rect_count;
    optics_gfx_rect caret;
    bool show_caret;
    /* Borrowed during emission. Base marks precede active clause marks.
     * A composition containing only line breaks can have zero marks. */
    const optics_ui_preedit_mark *preedit_marks;
    uint32_t preedit_mark_count;
    bool has_preedit;

    /* LABEL / SELECTABLE: single-line overflow policy the caller asked for
     * (ADR-0180). A skin forwards it on optics_ui_skin_text_opts.overflow. */
    optics_ui_text_overflow overflow;

    /* TEXTEDIT: node-local origin of the leading adornment, whose glyph id
     * and size are `icon` / `glyph_size` (OPTICS_UI_ICON_NONE = none). The
     * widget owns this point because only it knows the concentric inset the
     * corner arc demands; a skin that re-derived it would drift from the text
     * it is supposed to sit beside. */
    optics_gfx_point icon_origin;

    /* IMAGE: aspect-ratio fit policy (OPTICS_UI_IMAGE_FILL = 0 default). */
    optics_ui_image_fit image_fit;
} optics_ui_widget_content;

/* Everything a skin needs to draw one widget for one frame.
 *
 * `bounds` is the widget's content box in NODE-LOCAL coordinates — the
 * same space the skin's emission calls (and optics_ui_draw_cmd.rel) use. Its
 * origin is always (0,0) because the final position is solved by layout
 * after the skin runs; w/h are this frame's measured size (fixed-size
 * hints applied). `last_bounds` is last frame's arranged rect in UI
 * space — what interaction hit-tested — zeroed on the widget's first
 * frame (the documented one-frame latency, ADR-0029). Skins that scale
 * chrome with the arranged size (the slider track) read last_bounds. */
typedef struct optics_ui_widget_record {
    optics_ui_widget_kind kind;
    uint32_t state;                 /* optics_ui_widget_state bits (ADR-0058) */
    optics_gfx_rect bounds;         /* node-local content box            */
    optics_gfx_rect last_bounds;    /* last frame's arranged rect        */
    optics_ui_style_resolved style; /* resolved instance/theme style     */
    uint32_t style_fields;          /* OPTICS_UI_STYLE_* bits the instance set;
                                       0 = everything came from the theme */
    float hover_t;                  /* eased hover, updated this frame   */
    float active_t;                 /* eased active, updated this frame  */
    optics_ui_widget_content content;
} optics_ui_widget_record;

/* A skin draws one widget for one frame. It must not retain the record,
 * the node, or content strings past the call. `node` is the widget's
 * retained slot — skins push commands onto it and may read its public
 * accessors (e.g. optics_ui_node_bounds), nothing more. */
typedef void (*optics_ui_skin_fn)(optics_ui *ui, optics_ui_node *node,
                                  const optics_ui_widget_record *rec);

/* Skin + caller context. The plain optics_ui_skin_fn signature has no closure
 * slot, which forced any stateful skin (a spring indicator carrying its
 * own physics) to reach the state through a process global — the exact
 * hazard ADR-0059 flagged as future work. This form passes `user` back on
 * every emission; register it with optics_ui_set_skin_userdata. */
typedef void (*optics_ui_skin_userdata_fn)(optics_ui *ui, optics_ui_node *node,
                                           const optics_ui_widget_record *rec, void *user);

/* Replace the skin for a widget kind context-wide; nullptr restores the
 * built-in default. The context is the single override granularity
 * (ADR-0061 retired the per-call *_skinned forms): for a one-off override,
 * set the skin, build the widget, restore nullptr. */
OPTICS_UI_API void optics_ui_set_skin(optics_ui *ui, optics_ui_widget_kind kind,
                                      optics_ui_skin_fn fn);
/* Same, with a closure pointer delivered to the skin on every emission.
 * `user` is stored verbatim and passed back unmodified; the library never
 * dereferences it. nullptr fn restores the default (user is then ignored).
 * Registered userdata skins also receive first-touch zeroes from
 * optics_ui_skin_scratch like any other skin. */
OPTICS_UI_API void optics_ui_set_skin_userdata(optics_ui *ui, optics_ui_widget_kind kind,
                                               optics_ui_skin_userdata_fn fn, void *user);
/* The built-in default skin for a kind — for wrapping: call it from a
 * custom skin to keep the stock chrome, then add your own. */
OPTICS_UI_API optics_ui_skin_fn optics_ui_default_skin(optics_ui_widget_kind kind);

/* Per-node scratch storage for skins (ADR-0061 item 9): OPTICS_UI_SKIN_SCRATCH_FLOATS
 * retained floats, zeroed on the node's first touch, living and dying with the
 * node (ADR-0038's GC reclaims the node and the scratch goes with it).
 * This is the inline fast path for the common case (one 1-D spring:
 * position/velocity/target/stamp). Need more — an X/Y pair of springs, a
 * scale+opacity+rotation bundle? Graduate to optics_ui_node_state: arbitrary
 * size, same zero-on-first-touch, same GC lifetime, an optional destructor,
 * no external hashtable required. This is mechanism, not animation: the library stores
 * state; it never integrates anything. See <optics/ui/motion.h> (ADR-0177) for the
 * math to run on it. */
#define OPTICS_UI_SKIN_SCRATCH_FLOATS 4
OPTICS_UI_API float *optics_ui_skin_scratch(optics_ui *ui, optics_ui_node *node);

/* Skin emission seam — the skin's pen. Rects are node-local, same space
 * as the record's `bounds`; a zero w/h rect spans the full node box. For
 * text, a negative rel.w centres horizontally in the resolved node rect
 * and a negative rel.h centres vertically (centring is resolved at render
 * time, so it stays correct when a parent constrains the node). */
typedef struct optics_ui_skin_rect_opts {
    optics_ui_node *node;
    optics_gfx_rect rel;
    optics_gfx_color color;
    optics_gfx_corner_radii corner_radii;
    float corner_curvature;
} optics_ui_skin_rect_opts;

typedef struct optics_ui_skin_border_opts {
    optics_ui_node *node;
    optics_gfx_rect rel;
    optics_gfx_color color;
    optics_gfx_corner_radii corner_radii;
    float corner_curvature;
    float width;
} optics_ui_skin_border_opts;

typedef struct optics_ui_skin_text_opts {
    optics_ui_node *node;
    optics_gfx_rect rel;
    optics_gfx_color color;
    const char *utf8;
    float size_px;
    float weight;
    /* OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS fits the run after layout to the solved
     * node width minus `fit_inset` (the horizontal box space the run may not
     * occupy: leading + trailing padding, an icon column, ...). ADR-0180. */
    optics_ui_text_overflow overflow;
    float fit_inset;
} optics_ui_skin_text_opts;

typedef struct optics_ui_skin_icon_opts {
    optics_ui_node *node;
    optics_gfx_rect rel;
    optics_gfx_color color;
    float stroke;
    optics_ui_icon_id icon;
} optics_ui_skin_icon_opts;

typedef struct optics_ui_skin_clip_push_opts {
    optics_ui_node *node;
    optics_gfx_rect rel;
} optics_ui_skin_clip_push_opts;

OPTICS_UI_API void optics_ui_skin_rect(optics_ui *ui, const optics_ui_skin_rect_opts *opts);
OPTICS_UI_API void optics_ui_skin_border(optics_ui *ui, const optics_ui_skin_border_opts *opts);
OPTICS_UI_API void optics_ui_skin_text(optics_ui *ui, const optics_ui_skin_text_opts *opts);
OPTICS_UI_API void optics_ui_skin_icon(optics_ui *ui, const optics_ui_skin_icon_opts *opts);
/* Nested logical clip for skins that clip sub-regions (the table's cells).
 * Balanced push/pop; the rect is intersected with the enclosing clip at
 * render time. */
OPTICS_UI_API void optics_ui_skin_clip_push(optics_ui *ui,
                                            const optics_ui_skin_clip_push_opts *opts);
OPTICS_UI_API void optics_ui_skin_clip_pop(optics_ui *ui, optics_ui_node *node);

/* Emit a skin record for a HOST-RESERVED widget kind (ADR-0073).
 *
 * This is the emission half of the user-widget contract: a composite
 * built from optics_ui_pressable_begin + children calls this with its own
 * user-range kind and the skin registered for that kind fires — identity
 * and re-skinning parity with built-ins, with no library-side
 * measure/interact behavior implied. `kind` outside the reserved range is
 * rejected (built-in kinds emit through their own widget entry points,
 * with their own records; going around them here would bypass their
 * semantics). Content fields default as in optics_ui_widget_record; set what
 * the skin needs via `content`. No-op (not an error) when the node is
 * nullptr or no skin is registered for the kind. */
typedef struct optics_ui_skin_emit_user_opts {
    optics_ui_node *node;
    optics_ui_widget_kind kind;
    optics_ui_widget_record rec;
} optics_ui_skin_emit_user_opts;

OPTICS_UI_API void optics_ui_skin_emit_user(optics_ui *ui,
                                            const optics_ui_skin_emit_user_opts *opts);

/* ================================================================== */
/*  Context lifecycle (ADR-0032)                                      */
/* ================================================================== */

/* Which platform's text-editing keys ui honours (ADR-0202). The event
 * vocabulary is identical on every platform; the bindings are not:
 *   PC  — Ctrl is the shortcut modifier (Ctrl+C/V/X/A/Z, Ctrl+Shift+Z and
 *         Ctrl+Y redo), Ctrl+Left/Right and Ctrl+Backspace/Delete act on
 *         words, Ctrl+Home/End reach the document ends.
 *   MAC — Cmd (OPTICS_UI_MOD_SUPER) is the shortcut modifier (Cmd+Shift+Z
 *         redo), Option (OPTICS_UI_MOD_ALT) acts on words (Option+Right stops
 *         at the word's end, not the next word's start), Cmd+Left/Right
 *         reach the line ends, Cmd+Up/Down the document ends, and
 *         Cmd+Backspace/Delete delete to the line ends.
 * NATIVE (zero) resolves at optics_ui_create to MAC on Apple platforms and
 * PC elsewhere; optics_ui_get_key_convention returns the resolved value. */
typedef enum optics_ui_key_convention : uint32_t {
    OPTICS_UI_KEYS_NATIVE = 0,
    OPTICS_UI_KEYS_PC = 1,
    OPTICS_UI_KEYS_MAC = 2,
} optics_ui_key_convention;

typedef struct optics_ui_desc {
    /* Retained for persistent allocations. With nullptr, the context
     * uses libc and cannot render. */
    optics_gfx_device *device;
    const optics_ui_theme *theme;  /* copied during create, nullptr selects the default theme */
    size_t arena_bytes;            /* per-frame arena capacity; 0 = default */
    uint32_t store_capacity;       /* initial node-store slots; 0 = default */
    float scale;                   /* device-pixel scale; 0 = 1.0          */
    float text_scale;              /* accessibility text scale; 0/1 = 1.0  */
    optics_ui_clipboard clipboard; /* optional host clipboard (ADR-0036)   */
    optics_ui_dnd_host dnd;        /* optional host DnD interface (ADR-0086) */
    /* Caret blink period in seconds, 0 selects the library default (ADR-0151). */
    float caret_blink_period_s;
    /* Text-editing key bindings; zero = the platform's own. */
    optics_ui_key_convention key_convention;
} optics_ui_desc;

OPTICS_GFX_NODISCARD OPTICS_UI_API optics_gfx_result optics_ui_create(const optics_ui_desc *desc,
                                                                      optics_ui **out);

OPTICS_UI_API void optics_ui_release(optics_ui *ui);
OPTICS_UI_API void optics_ui_set_theme(optics_ui *ui, optics_ui_theme theme);
OPTICS_UI_API optics_ui_theme optics_ui_get_theme(const optics_ui *ui);
/* The resolved text-editing convention (never NATIVE). Hosts binding their
 * own shortcuts read it so an app shortcut uses the same modifier as text
 * editing does: OPTICS_UI_MOD_SUPER under MAC, OPTICS_UI_MOD_CTRL under PC. */
OPTICS_UI_API optics_ui_key_convention optics_ui_get_key_convention(const optics_ui *ui);

/* Frame-scoped opacity switch (0..1; default 1.0): the single fade knob
 * for enter/exit motion. Every node built while an opacity is in effect
 * carries it as a build-time stamp. Its own visual commands form one
 * isolated opacity group; children independently capture the current setting.
 * Rects, borders, text, icons, images and scrollbars fade together. Like
 * the style scope stack, the switch resets to 1.0 at every optics_ui_begin, so
 * a forgotten restore cannot dim the next frame; within a frame, set it
 * back after building the faded subtree. Mechanism, not animation: the
 * host owns the clock. */
OPTICS_UI_API void optics_ui_set_opacity(optics_ui *ui, float opacity);
OPTICS_UI_API float optics_ui_opacity(const optics_ui *ui);
OPTICS_UI_API float optics_ui_dt(const optics_ui *ui); /* frame delta, seconds */

/* Scoped frame clip.
 *
 * Every node built between `optics_ui_clip_begin` and `optics_ui_clip_end` inherits
 * `opts.rect` as a build-time stamp. The stamp clips the node's own draw
 * commands, its children, its snapshot/hit region, and — unlike a parent
 * container's flow clip — a placed (`OPTICS_UI_PLACE_ABS`) node that escapes
 * its ancestors. This is the clip for a chrome overlay whose children are
 * deliberately placed outside the parent's box (a carousel strip, a
 * floating panel with absolute labels).
 *
 * Nested calls intersect with the enclosing clip. The stack resets at
 * every `optics_ui_begin`; an unbalanced `optics_ui_clip_end` is a no-op and a
 * deeper-than-supported push sets `optics_ui_overflowed` rather than dropping
 * the matching pop. Coordinates and the input frame are output-logical
 * pixels. */
typedef struct optics_ui_clip_opts {
    optics_gfx_rect rect;
} optics_ui_clip_opts;

OPTICS_UI_API void optics_ui_clip_begin(optics_ui *ui, const optics_ui_clip_opts *opts);
OPTICS_UI_API void optics_ui_clip_end(optics_ui *ui);

/* Ghost replay — the leave-animation render surface (ADR-0078).
 *
 * Call this every frame while an exit animation runs for a subtree the
 * build no longer produces: it re-pins the subtree's snapshot (captured
 * at its last live optics_ui_end) and paints it at `alpha` through the same
 * command emitter and alpha bake as a live subtree (ADR-0068 semantics).
 * No call → the snapshot counts down and expires after
 * OPTICS_UI_GHOST_MAX_FRAMES frames. Unknown or never-seen ids are ignored
 * (advisory, never a host crash). Ghosts never hit-test, focus, or enter
 * the accessibility tree; they render after live content in their band.
 * Mechanism, not animation: the host owns the clock and the easing. */
typedef struct optics_ui_set_ghost_opts {
    optics_ui_id subtree_root;
    float alpha;
} optics_ui_set_ghost_opts;

OPTICS_UI_API void optics_ui_set_ghost(optics_ui *ui, const optics_ui_set_ghost_opts *opts);

/* Device-pixel scale (HiDPI). The application reports the compositor /
 * window-system scale here; layout, input, and `optics_ui_input.display_size`
 * stay in *logical* pixels, and snapshot publication captures the scale
 * transform by this factor so 1 logical pixel maps to `scale` device
 * pixels. Default 1.0. */
OPTICS_UI_API void optics_ui_set_scale(optics_ui *ui, float scale);
OPTICS_UI_API float optics_ui_scale(const optics_ui *ui);

/* Accessibility text scale — the OS "make text bigger" preference. A pure
 * multiplier on every font-size token (body, headings, explicit label
 * point sizes) applied at the resolved-style funnel, so glyphs, caret
 * metrics, and every widget height derived from a font token grow
 * together: text scales, boxes follow, nothing clips. Orthogonal to
 * optics_ui_set_scale (device pixels): a 1.25 text scale at 2x DPI renders
 * 1.25x taller glyphs at the same 2x raster density. Pure-px geometry
 * (padding, stroke widths) deliberately stays put. ui executes the
 * factor; the host owns the policy (window reads the system preference on
 * all backends). Non-finite and <= 0 are ignored. Default 1.0. Not
 * frame-scoped — persists like scale/reduced_motion. */
OPTICS_UI_API void optics_ui_set_text_scale(optics_ui *ui, float factor);
OPTICS_UI_API float optics_ui_text_scale(const optics_ui *ui);

/* BCP-47 language tag forwarded to the underlying text context for OpenType
 * `locl` shaping (e.g. "zh-Hans", "ja", "en"). Passing nullptr or "" resets to
 * the process default locale. Calling with the active tag is a no-op. */
OPTICS_UI_API void optics_ui_set_language(optics_ui *ui, const char *bcp47);
OPTICS_UI_API const char *optics_ui_language(const optics_ui *ui);

/* ================================================================== */
/*  Frame lifecycle (ADR-0024, frame-lifecycle.md)                    */
/* ================================================================== */

/* Copies the input snapshot. Pass nullptr for an empty frame of input. */
OPTICS_UI_API void optics_ui_begin(optics_ui *ui, const optics_ui_input *input);
OPTICS_UI_API void optics_ui_end(optics_ui *ui);
typedef struct optics_ui_scene_snapshot optics_ui_scene_snapshot;

/* Create an immutable snapshot of the resolved layout tree and compiled visuals.
 * The snapshot owns its resources and survives destruction of the UI context.
 * Use a matching canvas. Device-backed text records GPU atlas images, while
 * text recorded without a device carries host coverage for CPU rendering. */
OPTICS_GFX_NODISCARD OPTICS_UI_API optics_gfx_result
optics_ui_snapshot_create(optics_ui *ui, optics_ui_scene_snapshot **out_snapshot);
OPTICS_GFX_NODISCARD OPTICS_UI_API optics_ui_scene_snapshot *
optics_ui_snapshot_retain(optics_ui_scene_snapshot *snapshot);
OPTICS_UI_API void optics_ui_snapshot_release(optics_ui_scene_snapshot *snapshot);
OPTICS_UI_API uint64_t optics_ui_snapshot_generation(const optics_ui_scene_snapshot *snapshot);
OPTICS_GFX_NODISCARD OPTICS_UI_API optics_gfx_result
optics_ui_snapshot_submit(const optics_ui_scene_snapshot *snapshot, optics_gfx_canvas *canvas);

/* Generation progression & presentation handshake (ADR-0094).
 * A new generation is published at each optics_ui_end. The presentation engine
 * activates the corresponding snapshot upon successful frame presentation. */
OPTICS_UI_API uint64_t optics_ui_generation(const optics_ui *ui);
/* Activate exactly the successfully presented snapshot, or explicitly select
 * one in a headless host. Foreign and older generations are rejected. */
OPTICS_GFX_NODISCARD OPTICS_UI_API optics_gfx_result
optics_ui_snapshot_activate(optics_ui *ui, optics_ui_scene_snapshot *snapshot);
OPTICS_UI_API void optics_ui_snapshot_accessibility_walk(const optics_ui_scene_snapshot *snapshot,
                                                         optics_ui_a11y_visit_fn visit, void *user);
OPTICS_UI_API uint64_t optics_ui_last_presented_generation(const optics_ui *ui);

/* Borrowed immutable list, valid while the snapshot is retained. */
OPTICS_UI_API const optics_gfx_display_list *
optics_ui_snapshot_display_list(const optics_ui_scene_snapshot *snapshot);

/* True while motion or a pending hover tooltip needs another UI frame.
 * Continue building with elapsed dt_seconds even when no input arrives.
 * Check optics_ui_frame_needs_repaint independently before painting.
 * Valid between optics_ui_end and the next optics_ui_begin. */
OPTICS_UI_API bool optics_ui_anim_pending(const optics_ui *ui);

/* True if the frame just built would paint anything different from what is
 * already on screen: base-tree or placed-subtree damage (geometry, draw
 * lists, lifecycle), a transient node or tooltip changing appearance or position,
 * an eased value still in transit, or the caret's blink phase *flipping*
 * against the phase that is actually presented.
 *
 * A focused caret is not damage by its own existence (ADR-0151): the blink
 * is a two-state clock, so only a transition between its states changes
 * pixels. That distinction is what makes quiescence reachable for a host with
 * a focused text field — the previous term made this function permanently
 * true while any widget held focus.
 *
 * A damage-driven host may skip the whole acquire/paint/present cycle when
 * this returns false. Read-only; valid between optics_ui_end and the next
 * optics_ui_begin. Resize/scale changes are host-visible, not ui state — the
 * host must still paint the first frame after those itself. */
OPTICS_UI_API bool optics_ui_frame_needs_repaint(const optics_ui *ui);

/* Describe the damaged area of the frame just built as a bounded list of
 * rectangles in UI logical units, and return the number written to
 * `opts->rects`.
 *
 * Every rectangle the frame can have changed is covered, and no rectangle is
 * contained in another: damage is a set, so a host may scissor each one
 * independently, hand the whole list to a per-plane damage hint, or — when its
 * presentation API only accepts one rectangle — union them with
 * `optics_gfx_rect_union` at that boundary. This is the *only* damage query. There is
 * deliberately no single-rect variant: a producer that answers with a box before
 * the consumer has seen the set destroys the localization irrecoverably, and the
 * union of two edge bands is the whole output (ADR-0143).
 *
 * Localization rules, in the order the walk applies them:
 *   - a placed ABS subtree (a band root) contributes its whole subtree's
 *     damage: it owns every pixel it draws;
 *   - a FLOW interior node contributes only its own paint delta, not its
 *     descendants' — an edited cell reports its cell, not the column that
 *     contains it, whose rect is the display;
 *   - a text run contributes the measured glyph extent, not its command
 *     rectangle, because negative `rel` extents centre the run inside the box;
 *   - the caret and device-space fade ghosts contribute independently.
 *
 * A repaint with no named region reports the viewport. The walk uses a fixed
 * buffer and allocates nothing. If more than `OPTICS_UI_DAMAGE_RECTS_CAPACITY`
 * regions accumulate, it reports the full viewport. Without a display size,
 * it reports one bounding box covering every accumulated region instead. */
enum : uint32_t {
    OPTICS_UI_DAMAGE_RECTS_CAPACITY = 64,
};

typedef struct optics_ui_damage_opts {
    /* Caller-owned buffer. nullptr or `capacity == 0` asks only for the
     * required count, which is how a host sizes its buffer without a
     * second contract. */
    optics_gfx_rect *rects;
    uint32_t capacity;
} optics_ui_damage_opts;

/* Returns the number of rectangles written, or the required count if opts or
 * opts->rects is nullptr or opts->capacity is zero. If the resolved list does
 * not fit a nonempty caller buffer, writes its bounding box and returns 1
 * (ADR-0143). Returns 0 when the frame needs no repaint. Valid between
 * optics_ui_end and the next optics_ui_begin. */
OPTICS_UI_API uint32_t optics_ui_damage_rects(const optics_ui *ui,
                                              const optics_ui_damage_opts *opts);

/* Accessibility reduced-motion switch. When enabled, every eased value in
 * ui resolves to its target within one frame — no fades, slides, or other
 * transitions. Tooltip dwell still runs. The host owns the policy
 * (user preference); ui executes it. Default false. */
OPTICS_UI_API void optics_ui_set_reduced_motion(optics_ui *ui, bool reduced);
OPTICS_UI_API bool optics_ui_reduced_motion(const optics_ui *ui);

/* Retained-node transition queries (ADR-0027 / ADR-0177).
 *
 * optics_ui_node_motion_get returns the eased hover_t / active_t of the
 * retained node named `key` in the current id scope (zero before the node
 * exists). Observing a node's motion opts it into hover_t easing even when
 * the active theme leaves bg_hover transparent.
 *
 * optics_ui_approach eases a retained scalar value keyed by `key` toward
 * `target` using frame-rate-independent exponential damping (rate in 1/s),
 * honouring optics_ui_reduced_motion and marking optics_ui_anim_pending until
 * settled. First observation snaps directly to `target`; unused keys are
 * reclaimed automatically by the retained-node store GC. */
OPTICS_UI_NODISCARD OPTICS_UI_API optics_ui_node_motion optics_ui_node_motion_get(optics_ui *ui,
                                                                                  const char *key);
OPTICS_UI_NODISCARD OPTICS_UI_API float optics_ui_approach(optics_ui *ui, const char *key,
                                                           float target, float rate);

/* ================================================================== */
/*  Identity (ADR-0026)                                               */
/* ================================================================== */

OPTICS_UI_API void optics_ui_push_id(optics_ui *ui, const char *seed);
OPTICS_UI_API void optics_ui_push_id_int(optics_ui *ui, int64_t seed);
OPTICS_UI_API void optics_ui_pop_id(optics_ui *ui);
OPTICS_UI_API optics_ui_id optics_ui_current_id(const optics_ui *ui, const char *label);

/* ================================================================== */
/*  Identity & per-widget options                                     */
/* ================================================================== */

/* optics_ui_box — per-widget layout, identity, and state, common to every
 * widget descriptor. Each field applies to *this* call only; there are
 * no floating "applies to the next/last widget" modifiers, so there is
 * no ordering hazard. Zeroed fields take the widget default. */
typedef struct optics_ui_box {
    const char *id;        /* explicit identity; nullptr = derive from label/content */
    float flex;            /* main-axis grow factor; 0 = don't grow       */
    float width;           /* fixed width, logical px;  0 = intrinsic      */
    float height;          /* fixed height, logical px; 0 = intrinsic      */
    float min_width;       /* minimum width constraint; 0 = unconstrained  */
    float min_height;      /* minimum height constraint; 0 = unconstrained */
    float max_width;       /* maximum width constraint; 0 = unconstrained  */
    float max_height;      /* maximum height constraint; 0 = unconstrained */
    int32_t col_span;      /* grid: columns spanned (0 or 1 = 1 column)    */
    int32_t row_span;      /* grid: rows spanned (0 or 1 = 1 row)          */
    int32_t grid_col;      /* grid: 1-based col position (0 = auto-place)  */
    int32_t grid_row;      /* grid: 1-based row position (0 = auto-place)  */
    optics_ui_align align; /* horizontal/main item alignment override      */
    optics_ui_align cross; /* vertical/cross item alignment override       */
    bool disabled;         /* non-interactive + dimmed                     */
    bool error;            /* validation-error styling                     */
    /* Accessible description immediately. After 500 ms of hover the visual
     * hint stays at the reveal point until exit. Touch has no hover hint. */
    const char *tooltip;
    optics_ui_style style; /* per-call style overrides (ADR-0061)          */
} optics_ui_box;

/* ================================================================== */
/*  Containers / layout (ADR-0028, ADR-0104)                          */
/* ================================================================== */

typedef struct optics_ui_layout_opts {
    optics_ui_box box;        /* sole source of geometry, constraints, identity, style; the
                                 style atoms BG / BORDER / BORDER_WIDTH / CORNER_RADIUS paint
                                 this container when the direct fields below are unset */
    float gap;                /* between children, main axis                  */
    optics_ui_insets padding; /* inside the container, per-edge logical px */
    optics_ui_align align;    /* main-axis distribution                       */
    optics_ui_align cross;    /* cross-axis alignment; OPTICS_UI_STRETCH fills */
    optics_gfx_color bg;      /* background fill; alpha 0 = transparent       */
    optics_gfx_corner_radii corner_radii; /* per-corner radii (tl, tr, br, bl); zero = sharp */
    float corner_curvature;               /* 0 = circular arc, 1 = G2 squircle            */
    optics_gfx_color border;              /* border stroke                                */
    float border_width;                   /* border width                                 */
    uint32_t border_edges;                /* optics_ui_edge bitmask; 0 = OPTICS_UI_EDGE_ALL */
    optics_ui_shadow shadow;              /* optional soft drop shadow under bg           */
    bool wrap;                            /* multi-line wrapping (ADR-0105)               */
    float row_gap;                        /* vertical gap between wrapped lines (0 = gap) */
} optics_ui_layout_opts;

OPTICS_UI_API void optics_ui_row_begin(optics_ui *ui, const optics_ui_layout_opts *opts);
OPTICS_UI_API void optics_ui_row_end(optics_ui *ui);
OPTICS_UI_API void optics_ui_column_begin(optics_ui *ui, const optics_ui_layout_opts *opts);
OPTICS_UI_API void optics_ui_column_end(optics_ui *ui);
OPTICS_UI_API void optics_ui_wrap_begin(optics_ui *ui, const optics_ui_layout_opts *opts);
OPTICS_UI_API void optics_ui_wrap_end(optics_ui *ui);
OPTICS_UI_API void optics_ui_stack_begin(optics_ui *ui, const optics_ui_layout_opts *opts);
OPTICS_UI_API void optics_ui_stack_end(optics_ui *ui);

/* Subtree memoization: skip executing a clean subtree's build code when
 * `version` and ambient context (theme, scale, opacity) are unchanged and no
 * pointer/focus/active/animation state targets the subtree.
 *
 * Usage:
 *   if (optics_ui_memo_begin(ui, &(optics_ui_memo_opts){.id = id, .version = ver})) {
 *       // build children ...
 *       optics_ui_memo_end(ui);
 *   }
 *
 * Returns true on cache miss (caller builds children and calls
 * optics_ui_memo_end). Returns false on cache hit (retained subtree is
 * replayed into this frame with zero heap allocations; caller must NOT call
 * optics_ui_memo_end). */
typedef struct optics_ui_memo_opts {
    const char *id;     /* explicit stable id string (nullptr = derive from label / sibling slot) */
    const char *label;  /* optional id label when id == nullptr */
    uint64_t version;   /* caller content/state version; change invalidates cache */
    bool force_rebuild; /* true = bypass cache and re-capture this frame */
} optics_ui_memo_opts;

OPTICS_UI_NODISCARD OPTICS_UI_API bool optics_ui_memo_begin(optics_ui *ui,
                                                            const optics_ui_memo_opts *opts);
OPTICS_UI_API void optics_ui_memo_end(optics_ui *ui);
OPTICS_UI_API void optics_ui_close(optics_ui *ui); /* closes the innermost open container */

typedef struct optics_ui_grid_opts {
    optics_ui_box box;
    int columns;
    float col_gap;
    float row_gap;
    optics_ui_insets padding;             /* inside the grid, per-edge logical px */
    float row_height;                     /* fixed uniform row height; 0 = content height */
    optics_ui_align align;                /* cell horizontal alignment (default OPTICS_UI_START) */
    optics_ui_align cross;                /* cell vertical alignment (default OPTICS_UI_STRETCH) */
    optics_gfx_color bg;                  /* background fill; alpha 0 = transparent       */
    optics_gfx_corner_radii corner_radii; /* per-corner radii (tl, tr, br, bl); zero = sharp */
    float corner_curvature;               /* 0 = circular arc, 1 = G2 squircle            */
    optics_gfx_color border;              /* border stroke                                */
    float border_width;                   /* border width                                 */
    uint32_t border_edges;                /* optics_ui_edge bitmask; 0 = OPTICS_UI_EDGE_ALL */
    optics_ui_shadow shadow;              /* optional soft drop shadow under bg           */
} optics_ui_grid_opts;

OPTICS_UI_API void optics_ui_grid_begin(optics_ui *ui, const optics_ui_grid_opts *opts);
OPTICS_UI_API void optics_ui_grid_end(optics_ui *ui);

/* Which edge a scroll area holds on to while its content changes size. */
typedef enum optics_ui_scroll_anchor : uint32_t {
    /* The offset stays put; growth appears below the fold. */
    OPTICS_UI_SCROLL_ANCHOR_START = 0,
    /* While the view rests at the end it stays there as content grows or
     * shrinks (chat transcripts, logs, terminals). Scrolling away detaches;
     * scrolling back to the end re-attaches. A new area starts at the end. */
    OPTICS_UI_SCROLL_ANCHOR_END = 1,
} optics_ui_scroll_anchor;

typedef struct optics_ui_scroll_opts {
    optics_ui_box box;
    optics_ui_insets padding; /* inside the scroll viewport, per-edge logical px */
    bool autohide;
    optics_ui_scroll_anchor anchor;
} optics_ui_scroll_opts;

typedef struct optics_ui_scroll_offset_opts {
    const char *id;
    float *out_x;
    float *out_y;
} optics_ui_scroll_offset_opts;

typedef struct optics_ui_scroll_to_opts {
    const char *id;
    float x;
    float y;
} optics_ui_scroll_to_opts;

OPTICS_UI_API bool optics_ui_scroll_begin(optics_ui *ui, const optics_ui_scroll_opts *opts);
OPTICS_UI_API void optics_ui_scroll_end(optics_ui *ui);
OPTICS_UI_NODISCARD OPTICS_UI_API bool
optics_ui_scroll_offset(const optics_ui *ui, const optics_ui_scroll_offset_opts *opts);
OPTICS_UI_API void optics_ui_scroll_to(optics_ui *ui, const optics_ui_scroll_to_opts *opts);

/* Identity, geometry and style live in `layout.box` (ADR-0203). */
typedef struct optics_ui_pressable_opts {
    optics_ui_layout_opts layout; /* first: layout.box is the descriptor's box at offset 0 */
    const char *label;
    int mouse_button;
    /* Focusable by pointer and optics_ui_set_focus, but not a Tab stop: the
     * roving-focus building block for composite widgets (a tree or list keeps
     * one Tab stop and moves focus between items with arrow keys). The item is
     * left out of the frame's tab order entirely rather than appended and
     * removed, so the order is exactly the stops a user can reach. */
    bool skip_tab;
    /* Main axis of the pressable container. Zero (OPTICS_UI_ROW) keeps the
     * historical row; OPTICS_UI_COLUMN stacks the children vertically, so an
     * interactive card does not have to nest a column inside a row. */
    optics_ui_axis axis;
} optics_ui_pressable_opts;

OPTICS_UI_API optics_ui_response optics_ui_pressable_begin(optics_ui *ui,
                                                           const optics_ui_pressable_opts *opts);
OPTICS_UI_API void optics_ui_pressable_end(optics_ui *ui);

/* Layout modifiers */
OPTICS_UI_API void optics_ui_flex(optics_ui *ui, float grow);
OPTICS_UI_API void optics_ui_spacer(optics_ui *ui, float size);
OPTICS_UI_API void optics_ui_space_between(optics_ui *ui);
OPTICS_UI_API void optics_ui_fit(optics_ui *ui);
OPTICS_UI_API void optics_ui_size(optics_ui *ui, float width, float height);
OPTICS_UI_API void optics_ui_col_span(optics_ui *ui, uint32_t span);
OPTICS_UI_API void optics_ui_row_span(optics_ui *ui, uint32_t span);
OPTICS_UI_API void optics_ui_grid_at(optics_ui *ui, int32_t col, int32_t row);

/* ================================================================== */
/*  Absolute placement & overlays (ADR-0060)                          */
/* ================================================================== */

typedef enum optics_ui_band : uint32_t {
    OPTICS_UI_BAND_BASE = 0,
    OPTICS_UI_BAND_BACKDROP = 1,
    OPTICS_UI_BAND_CHROME = 2,
    OPTICS_UI_BAND_POPUP = 3,
    OPTICS_UI_BAND_MODAL = 4,
    OPTICS_UI_BAND_TOOLTIP = 5,
    OPTICS_UI_BAND_NOTIFY = 6,
    OPTICS_UI_BAND_COUNT = 7,
} optics_ui_band;

typedef enum optics_ui_place_mode : uint32_t {
    OPTICS_UI_PLACE_EXACT = 0,
    OPTICS_UI_PLACE_ANCHORED = 1,
    OPTICS_UI_PLACE_CENTERED = 2,
    OPTICS_UI_PLACE_TOOLTIP =
        3, /* below anchor with gap, flip above on overflow, viewport-clamped */
    OPTICS_UI_PLACE_BACKDROP = 4, /* fills the resolved placement area (bounds or display) */
} optics_ui_place_mode;

/* The placed container's identity, geometry and style live in `layout.box`,
 * like every other container: a descriptor that embeds optics_ui_layout_opts
 * carries no second box (ADR-0203). Place ids are ordinary widget ids —
 * scoped by the id stack — so optics_ui_place_open / close / toggle /
 * is_open must be called in the same id scope as the matching
 * optics_ui_place_begin. An empty id cannot be opened by name. */
typedef struct optics_ui_place_opts {
    optics_ui_layout_opts layout; /* first: layout.box is the descriptor's box at offset 0 */
    optics_ui_band band;
    optics_ui_place_mode mode;
    optics_ui_align
        anchor_align; /* ANCHORED/TOOLTIP horizontal alignment against rect (default START) */
    optics_gfx_rect rect;
    optics_gfx_rect bounds;
    bool transient;
    /* BACKDROP and TOOLTIP bands (and PLACE_TOOLTIP nodes) are hit-transparent
     * by default; set interactive=true to opt them into occlusion and input. */
    bool interactive;
    /* When true, skip clamping the solved rect onto the placement area so
     * off-canvas sheets, curtains, and drawers can translate smoothly across
     * any display edge while remaining clipped by `bounds` / `clip_begin`. */
    bool unclamped;
} optics_ui_place_opts;

OPTICS_UI_API bool optics_ui_place_begin(optics_ui *ui, const optics_ui_place_opts *opts);
OPTICS_UI_API void optics_ui_place_end(optics_ui *ui);
OPTICS_UI_API void optics_ui_place_open(optics_ui *ui, const char *id);
OPTICS_UI_API void optics_ui_place_close(optics_ui *ui, const char *id);
OPTICS_UI_API void optics_ui_place_toggle(optics_ui *ui, const char *id);
OPTICS_UI_NODISCARD OPTICS_UI_API bool optics_ui_place_is_open(const optics_ui *ui, const char *id);
OPTICS_UI_API void optics_ui_place_close_all(optics_ui *ui);
OPTICS_UI_NODISCARD OPTICS_UI_API bool optics_ui_place_hovered(const optics_ui *ui, const char *id);
OPTICS_UI_NODISCARD OPTICS_UI_API bool optics_ui_has_open_overlay(const optics_ui *ui);

/* ================================================================== */
/*  Minimal Orthogonal Widgets (Single Descriptor API)                */
/* ================================================================== */

/* 1. Label — text rendering */
/* One styled stretch of a label's text (ADR-0204). Spans partition `text` in
 * order: span i covers [span[i-1].byte_end, span[i].byte_end) and the last
 * ends at strlen(text), on UTF-8 boundaries. Zero fields inherit the label. */
typedef struct optics_ui_text_span {
    size_t byte_end;
    float size;                   /* <= 0 = the label's size (text-scaled like it) */
    float weight;                 /* <= 0 = the label's weight */
    optics_gfx_color color;       /* 0 = the label's foreground */
    optics_gfx_color background;  /* 0 = none; fills the run's line box (code, highlight) */
    optics_ui_text_family family; /* DEFAULT = the frame's family */
    bool italic;
    bool underline; /* draw a baseline-aligned underline (IME preedit, links, emphasis) */
    bool strikethrough;
    /* Opt this span into per-span hover/click hit-testing and pointer cursor. */
    bool interactive;
} optics_ui_text_span;

typedef struct optics_ui_label_opts {
    optics_ui_box box;
    const char *text;
    float size;                       /* <= 0 = theme font size */
    float weight;                     /* <= 0 = theme regular weight */
    bool wrap;                        /* wrap text on max_width or container bounds */
    optics_ui_align align;            /* OPTICS_UI_START, OPTICS_UI_CENTER, OPTICS_UI_END */
    optics_ui_text_overflow overflow; /* single-line overflow policy (CLIP / ELLIPSIS) */
    /* Justify wrapped lines: distribute the leftover width over the line's
     * UAX#14 break opportunities. Implies wrapping when a width is known, and
     * overrides the horizontal `align` for every line but the last (ADR-0186). */
    bool justify;
    /* Optional styled spans over `text` (borrowed for the call). A label with
     * spans lays out through the paragraph engine whether or not it wraps;
     * spans that do not partition `text` are ignored (plain text). */
    const optics_ui_text_span *spans;
    uint32_t span_count;
    /* Extra inter-line leading in logical px (text-scaled with font size);
     * <= 0 keeps the engine default (`max(size * 0.25, 2)`). */
    float line_gap;
    /* Optional span-interaction outputs (written on every call when non-null;
     * UINT32_MAX when no interactive span is hovered or clicked). */
    uint32_t *out_hovered_span;
    uint32_t *out_clicked_span;
} optics_ui_label_opts;

OPTICS_UI_API optics_ui_response optics_ui_label(optics_ui *ui, const optics_ui_label_opts *opts);

/* 2. Icon — vector glyph */
typedef struct optics_ui_icon_opts {
    optics_ui_box box;
    optics_ui_icon_id id;   /* glyph id */
    float size;             /* <= 0 = theme font size */
    optics_gfx_color color; /* 0 = theme foreground */
} optics_ui_icon_opts;

OPTICS_UI_API optics_ui_response optics_ui_icon(optics_ui *ui, const optics_ui_icon_opts *opts);

/* 3. Image — raster texture. `image` is retained by ui for as long as the
 * frame's commands live; the caller may release it once the call returns.
 * Leaving `width` and `height` zero uses the image's intrinsic dimensions;
 * specifying only one axis derives the other from the image's aspect ratio. */
typedef struct optics_ui_image_opts {
    optics_ui_box box;
    optics_gfx_image *image;
    float width;
    float height;
    optics_gfx_color tint;
    optics_ui_image_fit fit; /* 0 = FILL, CONTAIN, or COVER */
} optics_ui_image_opts;

OPTICS_UI_API optics_ui_response optics_ui_image(optics_ui *ui, const optics_ui_image_opts *opts);

/* 4. Separator — horizontal or vertical dividing line */
typedef struct optics_ui_separator_opts {
    optics_ui_box box;
    optics_ui_axis axis; /* OPTICS_UI_ROW (horizontal line) or OPTICS_UI_COLUMN (vertical line) */
    float thickness;     /* <= 0 = 1.0f */
} optics_ui_separator_opts;

OPTICS_UI_API optics_ui_response optics_ui_separator(optics_ui *ui,
                                                     const optics_ui_separator_opts *opts);

/* 5. Button — clickable trigger */
typedef struct optics_ui_button_opts {
    optics_ui_box box;
    const char *label;
    optics_ui_icon_id icon;
    optics_gfx_image *image;
    optics_ui_button_variant variant;
    bool active;
    int mouse_button;
    /* Focusable by pointer and optics_ui_set_focus but not a Tab stop, for a
     * roving focus item inside a composite widget (see
     * optics_ui_pressable_opts.skip_tab). */
    bool skip_tab;
    optics_ui_text_overflow overflow; /* single-line overflow policy (CLIP / ELLIPSIS) */
} optics_ui_button_opts;

OPTICS_UI_API optics_ui_response optics_ui_button(optics_ui *ui, const optics_ui_button_opts *opts);

/* 6. Checkbox — boolean toggle */
typedef struct optics_ui_checkbox_opts {
    optics_ui_box box;
    const char *label;
    bool *value;
    optics_ui_checkbox_appearance appearance;
} optics_ui_checkbox_opts;

OPTICS_UI_API optics_ui_response optics_ui_checkbox(optics_ui *ui,
                                                    const optics_ui_checkbox_opts *opts);

/* Default hover cursor for controls and optional override for individual rows.
 * AUTO uses the context policy on a row and the hand at context level.
 * ARROW uses the desktop arrow. POINTER explicitly requests the hand. */
typedef enum optics_ui_cursor_policy : uint32_t {
    OPTICS_UI_CURSOR_POLICY_AUTO = 0,
    OPTICS_UI_CURSOR_POLICY_ARROW = 1,
    OPTICS_UI_CURSOR_POLICY_POINTER = 2,
} optics_ui_cursor_policy;

/* Set the default hover cursor for subsequently built controls on this context.
 * Persists across frames. AUTO restores the hand. Links retain the hand, and
 * explicit row cursors, text fields, resize handles and drag hints take priority. */
OPTICS_UI_API void optics_ui_set_control_cursor_policy(optics_ui *ui,
                                                       optics_ui_cursor_policy policy);

/* 7. Selectable — selectable row item
 * The default skin draws an outline only when the style explicitly sets
 * OPTICS_UI_STYLE_BORDER_WIDTH to a positive width. */

typedef struct optics_ui_selectable_opts {
    optics_ui_box box;
    const char *label;
    bool selected;
    optics_ui_icon_id icon;
    float icon_size;                  /* 0 = fall back to style / theme icon_size */
    optics_ui_cursor_policy cursor;   /* 0 = AUTO (context policy) */
    optics_ui_text_overflow overflow; /* single-line overflow policy (CLIP / ELLIPSIS) */
} optics_ui_selectable_opts;

OPTICS_UI_API optics_ui_response optics_ui_selectable(optics_ui *ui,
                                                      const optics_ui_selectable_opts *opts);

/* 8. Slider — scalar value range dragging */
typedef struct optics_ui_slider_opts {
    optics_ui_box box;
    const char *label;
    float *value;
    float min;
    float max;
    float step;
    optics_ui_axis axis;
    const char *format;
} optics_ui_slider_opts;

OPTICS_UI_API optics_ui_response optics_ui_slider(optics_ui *ui, const optics_ui_slider_opts *opts);

/* 8. Textedit — single-line or multi-line text editor.

 * A field is ONE widget: its well, its corner radius, its hover wash, its
 * focus ring, its text viewport and its leading adornment all belong to it.
 * An application that wants a search field does not compose a container
 * around a borderless field — it asks for a field with a leading glyph and
 * sets the radius atom. Composing chrome by imitation is what produced the
 * aligned-by-accident double-surface bugs this rule retires. */
typedef struct optics_ui_textedit_opts {
    optics_ui_box box;
    char *buf;
    size_t cap;
    const char *placeholder;
    bool multiline;
    uint32_t rows;
    /* Single-line masked input. Keeps the caller's UTF-8 buffer editable
     * without exporting its value to accessibility, IME, clipboard or undo. */
    bool password;
    bool select_all_on_focus;
    bool readonly;
    bool accept_tab;      /* intercept Tab: sets r.tabbed, consumes Tab key */
    bool submit_on_enter; /* single-line: Return sets r.submitted, consumes Return key */
    bool rest_at_end;     /* single-line, unfocused: an overflowing value shows its tail */
    /* Display the password for this frame. Editing and export protections
     * stay active. Ignored unless password is true. Defaults to hidden. */
    bool reveal_password;
    /* Leading adornment: a glyph inside the field's own chrome, before the
     * text (a search field's magnifier, a name field's plus). The field
     * reserves the glyph box plus `gap` out of its text viewport, so the
     * caret, selection, scroll and IME geometry all start after it — the
     * caller never positions the glyph, pads around it, or splits the field
     * in two. OPTICS_UI_ICON_NONE (0) = no adornment. `leading_icon_size`
     * <= 0 falls back to the resolved icon-size token. */
    optics_ui_icon_id leading_icon;
    float leading_icon_size;
    /* Extra space inside the right edge for a single-line field accessory.
     * Logical pixels, added to the existing padding. Defaults to zero. */
    float trailing_inset;
} optics_ui_textedit_opts;

typedef struct optics_ui_textedit_set_caret_opts {
    const char *label;
    uint32_t caret;
} optics_ui_textedit_set_caret_opts;

typedef struct optics_ui_textedit_get_caret_opts {
    const char *label;
    uint32_t *out_caret;
} optics_ui_textedit_get_caret_opts;

typedef struct optics_ui_textedit_set_selection_opts {
    const char *label;
    uint32_t sel_start;
    uint32_t sel_end;
} optics_ui_textedit_set_selection_opts;

typedef struct optics_ui_textedit_get_selection_opts {
    const char *label;
    uint32_t *out_sel_start;
    uint32_t *out_sel_end;
} optics_ui_textedit_get_selection_opts;

OPTICS_UI_API void optics_ui_consume_key(optics_ui *ui, int32_t key);
OPTICS_UI_API optics_ui_response optics_ui_textedit(optics_ui *ui,
                                                    const optics_ui_textedit_opts *opts);
OPTICS_UI_API void optics_ui_textedit_set_caret(optics_ui *ui,
                                                const optics_ui_textedit_set_caret_opts *opts);
OPTICS_UI_API bool optics_ui_textedit_get_caret(const optics_ui *ui,
                                                const optics_ui_textedit_get_caret_opts *opts);
OPTICS_UI_API void
optics_ui_textedit_set_selection(optics_ui *ui, const optics_ui_textedit_set_selection_opts *opts);
OPTICS_UI_API bool
optics_ui_textedit_get_selection(const optics_ui *ui,
                                 const optics_ui_textedit_get_selection_opts *opts);
/* Pin an explicit frame-level cursor override (e.g. during a custom drag or
 * canvas interaction). Overrides declarative widget hover cursors for the
 * current frame and resets automatically at the next optics_ui_begin. */
OPTICS_UI_API void optics_ui_set_cursor_hint(optics_ui *ui, optics_ui_cursor_hint hint);

/* 9. Viewport — first-class embedded immutable gfx display list (ADR-0181).
 * Bridges custom-recorded vector/text canvases directly into the retained
 * scene graph so layout, clipping, focus, cursor hints, and regional damage
 * tracking operate uniformly across chrome and host-rendered surfaces.
 *
 * The list is drawn translated to the viewport origin and clipped to the
 * viewport rect, which is also its damage extent. ui takes its own reference
 * on `list`; the caller may release its reference as soon as the call
 * returns. `revision` identifies the content: equal non-zero revisions on
 * consecutive frames promise identical pixels (the node is not repainted even
 * if `list` changed); 0 identifies content by `list` identity instead. */
typedef struct optics_ui_viewport_opts {
    optics_ui_box box;
    const optics_gfx_display_list *list; /* retained by ui; nullable */
    uint64_t revision;                   /* content revision; 0 = list identity */
    optics_gfx_color bg;                 /* optional background fill behind the list */
    optics_gfx_corner_radii corner_radii;
    float corner_curvature;
    optics_gfx_color border;
    float border_width;
    uint32_t border_edges;        /* optics_ui_edge bitmask; 0 = OPTICS_UI_EDGE_ALL */
    optics_ui_cursor_hint cursor; /* hover cursor hint; 0 = default */
    bool focusable;               /* participates in ui focus / Tab ring when true */
} optics_ui_viewport_opts;

OPTICS_UI_API optics_ui_response optics_ui_viewport(optics_ui *ui,
                                                    const optics_ui_viewport_opts *opts);

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
static_assert(offsetof(optics_ui_layout_opts, box) == 0,
              "optics_ui_layout_opts.box must be at offset 0");
static_assert(offsetof(optics_ui_grid_opts, box) == 0,
              "optics_ui_grid_opts.box must be at offset 0");
static_assert(offsetof(optics_ui_scroll_opts, box) == 0,
              "optics_ui_scroll_opts.box must be at offset 0");
static_assert(offsetof(optics_ui_pressable_opts, layout.box) == 0,
              "optics_ui_pressable_opts.layout.box must be at offset 0");
static_assert(offsetof(optics_ui_place_opts, layout.box) == 0,
              "optics_ui_place_opts.layout.box must be at offset 0");
static_assert(offsetof(optics_ui_label_opts, box) == 0,
              "optics_ui_label_opts.box must be at offset 0");
static_assert(offsetof(optics_ui_icon_opts, box) == 0,
              "optics_ui_icon_opts.box must be at offset 0");
static_assert(offsetof(optics_ui_image_opts, box) == 0,
              "optics_ui_image_opts.box must be at offset 0");
static_assert(offsetof(optics_ui_separator_opts, box) == 0,
              "optics_ui_separator_opts.box must be at offset 0");
static_assert(offsetof(optics_ui_button_opts, box) == 0,
              "optics_ui_button_opts.box must be at offset 0");
static_assert(offsetof(optics_ui_checkbox_opts, box) == 0,
              "optics_ui_checkbox_opts.box must be at offset 0");
static_assert(offsetof(optics_ui_selectable_opts, box) == 0,
              "optics_ui_selectable_opts.box must be at offset 0");
static_assert(offsetof(optics_ui_slider_opts, box) == 0,
              "optics_ui_slider_opts.box must be at offset 0");
static_assert(offsetof(optics_ui_textedit_opts, box) == 0,
              "optics_ui_textedit_opts.box must be at offset 0");
static_assert(offsetof(optics_ui_viewport_opts, box) == 0,
              "optics_ui_viewport_opts.box must be at offset 0");
#endif

/* ================================================================== */
/*  Interaction queries (ADR-0029)                                    */
/* ================================================================== */

OPTICS_UI_API optics_ui_response optics_ui_get_response(const optics_ui *ui); /* last widget */
/* Resolved semantic cursor for the frame (authoritative after optics_ui_end). */
OPTICS_UI_API optics_ui_cursor_hint optics_ui_get_cursor_hint(const optics_ui *ui);
OPTICS_UI_API bool optics_ui_focused(const optics_ui *ui, optics_ui_id id);
OPTICS_UI_API void optics_ui_set_focus(optics_ui *ui, optics_ui_id id);
OPTICS_UI_API optics_ui_id optics_ui_active(const optics_ui *ui);

/* ================================================================== */
/*  Clipboard and IME (ADR-0036)                                      */
/* ================================================================== */

/* Caret rect of the focused text widget in UI-space, zero when none.
 * The platform layer forwards this to the IME (e.g. zwp_text_input) so
 * the candidate window can position itself. This is *geometry* only: it
 * says where the caret is, never whether it is painted this frame. */
OPTICS_UI_API optics_gfx_rect optics_ui_caret_rect(const optics_ui *ui);

/* Current caret blink phase: true while the caret is in its visible half of
 * the blink cycle (ADR-0151).
 *
 * ui owns the blink clock because only ui can make it a *damage* signal.
 * The clock advances once per frame by `optics_ui_input.dt_seconds`, so a host
 * that paces frames from the display's pulse gets a display-sampled blink for
 * free, and a host that skips frames resumes on the phase it would have
 * reached. A skin checks this before drawing the caret; the host never has to
 * model a blink at all.
 *
 * Always true while the app has an IME composition in progress: frames are
 * event-driven then, and a blink would freeze mid-composition. */
OPTICS_UI_API bool optics_ui_caret_visible(const optics_ui *ui);

/* Override the caret blink period in seconds. `period <= 0` disables the
 * blink: the caret then stays solid, and ui reports no caret damage at all.
 * Accessibility preference (reduced motion) is a host policy, so the host
 * decides; ui executes. */
OPTICS_UI_API void optics_ui_set_caret_blink(optics_ui *ui, float period_seconds);

/* True when the caret's blink phase differs from the phase the last activated
 * snapshot put on screen (ADR-0151).
 *
 * This is the host's whole caret-damage contract: forward it to the frame
 * pacer as "one frame is owed", and never model a blink yourself. Comparing
 * against the *presented* phase rather than the last built one is what makes
 * a skipped frame keep its flip pending instead of dropping it, and it is why
 * a host cannot derive this from `optics_ui_caret_visible` alone (that is only the
 * current phase, with no memory of what reached the display).
 *
 * False when no caret is focused: a phase flip nobody can see is not damage. */
OPTICS_UI_API bool optics_ui_caret_flip_pending(const optics_ui *ui);

/* True when a caret blink clock is running: a text widget holds focus and the
 * blink is enabled (ADR-0151).
 *
 * A host needs this distinct from `optics_ui_caret_flip_pending`, and the two are
 * not interchangeable. The clock only advances inside a build (it integrates
 * `optics_ui_input.dt_seconds`), so a host that stopped producing frames could
 * never observe the next flip — the caret would freeze mid-blink. This level
 * therefore tells the pacer to keep its *low idle tick* alive; it does not ask
 * for a paint, and it must not buy the active-rate cadence. The paint is owed
 * separately, by the frame on which the flip lands. */
OPTICS_UI_API bool optics_ui_caret_clock_live(const optics_ui *ui);

/* Surrounding-text and content-hint context of the focused text widget,
 * for the host's IME integration (text-input-v3 set_surrounding_text /
 * set_content_type). Refreshed every frame by the focused text widget
 * alongside the caret rect; `utf8 == nullptr` when no text widget is focused
 * or the focused editor is a password field.
 * The buffer is BORROWED from the widget — valid until the next
 * optics_ui_begin. `cursor` is the caret byte offset in `utf8`. */
typedef struct optics_ui_text_context {
    const char *utf8;
    uint32_t len;
    uint32_t cursor;
    bool multiline;            /* textarea vs single-line textfield */
    uint64_t field_id;         /* zero for a host-managed editor without an id */
    uint32_t selection_anchor; /* byte offset, equals cursor when collapsed */
    bool password;             /* no surrounding text, length or offsets are exposed */
} optics_ui_text_context;

OPTICS_UI_API optics_ui_text_context optics_ui_text_context_get(const optics_ui *ui);

typedef struct optics_ui_copy_opts {
    const char *utf8;
    size_t len;
} optics_ui_copy_opts;

typedef struct optics_ui_paste_opts {
    const char *utf8;
    size_t len;
} optics_ui_paste_opts;

typedef struct optics_ui_take_paste_opts {
    char *dst;
    uint32_t cap;
} optics_ui_take_paste_opts;

/* Place text on the system clipboard (calls the host optics_ui_clipboard.set_text
 * if any). No-op when no clipboard interface was supplied. */
OPTICS_UI_API void optics_ui_copy(optics_ui *ui, const optics_ui_copy_opts *opts);

/* Ask the host for clipboard text (calls optics_ui_clipboard.request_text).
 * The next delivery belongs to the widget focused at request time. There
 * is one outstanding request slot. A new request replaces the pending one. */
OPTICS_UI_API void optics_ui_request_paste(optics_ui *ui);

/* Queue text for this frame or the next. Discard a requested payload if
 * focus has moved when it is consumed. Without a pending request, a host
 * may deliver directly to the current editor. Empty delivery cancels. */
OPTICS_UI_API void optics_ui_paste(optics_ui *ui, const optics_ui_paste_opts *opts);

/* Drain a pending paste payload for an app-owned editing surface (one that
 * renders text outside ui widgets and therefore has no focused widget to
 * consume the queue). Copies up to `cap-1` payload bytes into `dst`,
 * NUL-terminates, and returns the payload byte length excluding the NUL.
 * Returns 0 when nothing is pending; a drained payload is consumed.
 * Text widgets keep their own internal drain — app code should only call
 * this while its own surface is the paste target. */
OPTICS_UI_API uint32_t optics_ui_take_paste(optics_ui *ui, const optics_ui_take_paste_opts *opts);

/* Report the caret rect of an app-owned editing surface, same consumer as
 * the widget-reported rect: the platform layer forwards it to the IME so
 * the candidate window follows the caret. UI-space logical pixels. */
OPTICS_UI_API void optics_ui_set_caret_rect(optics_ui *ui, optics_gfx_rect r);

/* Report the surrounding-text context of an app-owned editing surface
 * (ADR-0178) so the platform layer activates IME (e.g. Wayland text-input-v3)
 * and forwards surrounding text + content hints even when no built-in text
 * widget holds ui focus. The UTF-8 slice is copied into the frame arena
 * (zero heap allocation in steady state) and stays valid through optics_ui_end. */
typedef struct optics_ui_text_context_opts {
    const char *utf8;
    uint32_t len;
    uint32_t cursor;
    bool multiline;
} optics_ui_text_context_opts;

OPTICS_UI_API void optics_ui_set_text_context(optics_ui *ui,
                                              const optics_ui_text_context_opts *opts);

/* ================================================================== */
/*  Drag-and-Drop (DnD, ADR-0086)                                     */
/* ================================================================== */

typedef struct optics_ui_dnd_source_desc {
    optics_ui_id id;
    const char *text; /* Static text payload (e.g. URI or text) */
    size_t text_len;
    uint32_t actions;             /* Allowed actions bitmask (1=copy, 2=move) */
    optics_gfx_rect preview_rect; /* UI-space visual bounding box */
} optics_ui_dnd_source_desc;

typedef struct optics_ui_dnd_drop_info {
    bool is_hovered;           /* Cursor is over this drop zone */
    bool is_dropped;           /* Payload dropped on this target this frame */
    optics_gfx_point drop_pos; /* Drop position relative to target bounding box */
    uint32_t action;           /* Negotiated action */
} optics_ui_dnd_drop_info;

typedef struct optics_ui_dnd_drop_target_opts {
    optics_ui_id id;
    uint32_t accepted_actions;
    optics_ui_dnd_drop_info *out_info;
} optics_ui_dnd_drop_target_opts;

typedef struct optics_ui_deliver_drop_opts {
    const char *payload;
    size_t len;
    optics_gfx_point pos;
} optics_ui_deliver_drop_opts;

typedef struct optics_ui_take_drop_opts {
    char *dst;
    uint32_t cap;
} optics_ui_take_drop_opts;

/* Declare a node as a drag source. Returns true if drag was actively initiated/active. */
OPTICS_UI_API bool optics_ui_dnd_source(optics_ui *ui, const optics_ui_dnd_source_desc *desc);

/* Declare a node as a drop target zone. Returns true if hovered or dropped. */
OPTICS_UI_API bool optics_ui_dnd_drop_target(optics_ui *ui,
                                             const optics_ui_dnd_drop_target_opts *opts);

/* Platform delivery of drop payload into ui. */
OPTICS_UI_API void optics_ui_deliver_drop(optics_ui *ui, const optics_ui_deliver_drop_opts *opts);

/* Retrieve and consume pending drop payload during drop frame. Returns bytes copied. */
OPTICS_UI_API uint32_t optics_ui_take_drop(optics_ui *ui, const optics_ui_take_drop_opts *opts);

/* ================================================================== */
/*  Escape hatch — retained nodes (ADR-0031)                          */
/*                                                                    */
/*  Handles are borrows valid only within the current frame. Re-resolve*/
/*  by optics_ui_id each frame; never cache a node pointer past optics_ui_begin.  */
/* ================================================================== */

OPTICS_UI_API optics_ui_node *optics_ui_root(optics_ui *ui);
OPTICS_UI_API optics_ui_node *optics_ui_find(optics_ui *ui, optics_ui_id id);
OPTICS_UI_API optics_ui_id optics_ui_node_id(const optics_ui_node *n);
OPTICS_UI_API optics_gfx_rect optics_ui_node_bounds(const optics_ui_node *n); /* final_rect */
OPTICS_UI_API optics_ui_node_phase optics_ui_node_phase_of(const optics_ui_node *n);
OPTICS_UI_API optics_ui_node *optics_ui_node_parent(const optics_ui_node *n);
OPTICS_UI_API optics_ui_node *optics_ui_node_first_child(const optics_ui_node *n);
OPTICS_UI_API optics_ui_node *optics_ui_node_next_sibling(const optics_ui_node *n);
/* Destructor for per-node state (ADR-0198). Runs exactly once per allocation,
 * immediately before ui frees the bytes: when the node is reaped after its
 * leave grace (ADR-0038), or when optics_ui_release tears the context down.
 * Re-entering within the grace runs nothing; the state is still alive.
 *
 * It releases what the state OWNS (heap buffers, gfx objects, host handles)
 * and nothing else. It must not call any optics_ui_* function: it runs inside
 * optics_ui_end's reap or inside optics_ui_release, where the context is
 * mid-mutation or mid-teardown. It runs on the thread calling those, the
 * build thread. optics_ui_release destroys nodes before any other subsystem,
 * so the text context, icons and gfx device are all still alive. Dropping a
 * gfx object is safe: a display list that recorded it holds its own
 * reference, and an image the GPU may still sample is retired, not destroyed,
 * when its last reference goes. */
typedef void (*optics_ui_node_release_fn)(void *state);

/* Borrow (allocating + zeroing on first touch) persistent per-node state. The
 * same pointer returns every frame the id survives. A node id has one fixed
 * state type, and `bytes` plus `release` together ARE that type: the first
 * call binds both; a later call naming a different size or a different
 * release returns nullptr rather than moving the allocation or silently
 * swapping its destructor. Plain-data state passes a nullptr release; state
 * that owns anything must pass one, or ui frees the bytes and leaks what they
 * pointed at. */
OPTICS_UI_API void *optics_ui_node_state(optics_ui_node *n, size_t bytes,
                                         optics_ui_node_release_fn release);

/* ================================================================== */
/*  Announcements (ADR-0191)                                          */
/*                                                                    */
/*  A live-region channel for changes a screen reader must hear: a    */
/*  route change, "Saved", a validation error. ui owns a small bounded */
/*  ring; the host drains it once per frame and forwards it through   */
/*  whatever platform transport it has verified. No allocation, no    */
/*  network, no guessed protocol in the library.                      */
/* ================================================================== */

typedef enum optics_ui_announcement_priority : uint32_t {
    OPTICS_UI_ANNOUNCEMENT_POLITE = 0,    /* next idle opportunity */
    OPTICS_UI_ANNOUNCEMENT_ASSERTIVE = 1, /* interrupt the current speech */
} optics_ui_announcement_priority;

#define OPTICS_UI_ANNOUNCEMENT_TEXT_MAX 256

typedef struct optics_ui_announce_opts {
    const char *text; /* required; truncated to OPTICS_UI_ANNOUNCEMENT_TEXT_MAX - 1 */
    optics_ui_announcement_priority priority;
} optics_ui_announce_opts;

/* Queue one announcement. When the ring is full the OLDEST is dropped: the
 * newest message is the one the user has not heard yet. */
OPTICS_UI_API void optics_ui_announce(optics_ui *ui, const optics_ui_announce_opts *opts);

typedef struct optics_ui_take_announcement_opts {
    char *out;                                     /* required */
    size_t capacity;                               /* includes the NUL */
    optics_ui_announcement_priority *out_priority; /* optional */
} optics_ui_take_announcement_opts;

/* Drain exactly one announcement, oldest first. Returns false when empty.
 * The text is copied and truncated to `capacity - 1` bytes. */
OPTICS_UI_API bool optics_ui_take_announcement(optics_ui *ui,
                                               const optics_ui_take_announcement_opts *opts);

/* ================================================================== */
/*  Interaction feedback (ADR-0213)                                   */
/*                                                                    */
/*  A bounded semantic channel for non-visual interaction feedback    */
/*  (audio cues, haptics, telemetry). ui emits events automatically   */
/*  for built-in interaction transitions and allows callers to queue  */
/*  custom cues; the host drains the ring once per frame and maps     */
/*  events to whatever audio/haptic backend it owns. Allocation-free. */
/* ================================================================== */

typedef enum optics_ui_feedback_kind : uint32_t {
    OPTICS_UI_FEEDBACK_NONE = 0,
    OPTICS_UI_FEEDBACK_HOVER_ENTER = 1,     /* pointer entered an interactive control    */
    OPTICS_UI_FEEDBACK_PRESS = 2,           /* primary pointer press captured a control  */
    OPTICS_UI_FEEDBACK_CLICK = 3,           /* primary activation (pointer / key / AT)   */
    OPTICS_UI_FEEDBACK_SECONDARY_CLICK = 4, /* secondary (right) click inside control    */
    OPTICS_UI_FEEDBACK_TOGGLE_ON = 5,       /* boolean control transitioned false -> true */
    OPTICS_UI_FEEDBACK_TOGGLE_OFF = 6,      /* boolean control transitioned true -> false */
    OPTICS_UI_FEEDBACK_VALUE_CHANGE = 7,    /* continuous/stepped value changed (slider) */
    OPTICS_UI_FEEDBACK_FOCUS_MOVE = 8,      /* keyboard Tab focus landed on a control    */
    OPTICS_UI_FEEDBACK_SUBMIT = 9,          /* single-line text input submitted (Return) */
    OPTICS_UI_FEEDBACK_REJECTED = 10,       /* attempted primary press on disabled item  */
    OPTICS_UI_FEEDBACK_CUSTOM = 11,         /* caller-emitted custom feedback cue        */
} optics_ui_feedback_kind;

typedef struct optics_ui_feedback_event {
    optics_ui_feedback_kind kind; /* semantic transition that occurred         */
    optics_ui_id id;              /* widget id (0 = global / caller-emitted)   */
    optics_ui_role role;          /* resolved semantic role (NONE if unset)    */
    uint32_t tag;                 /* caller-defined cue id for CUSTOM (else 0) */
    float value;                  /* normalized [0, 1] value or custom scalar  */
} optics_ui_feedback_event;

typedef struct optics_ui_feedback_opts {
    optics_ui_feedback_kind kind; /* required; NONE is ignored                 */
    optics_ui_id id;              /* optional (0 = global)                     */
    optics_ui_role role;          /* optional (NONE = resolve from node if id) */
    uint32_t tag;                 /* optional custom cue id                    */
    float value;                  /* optional scalar payload                   */
} optics_ui_feedback_opts;

/* Queue one interaction feedback event. When the ring is full the oldest
 * entry is dropped so the newest interaction survives. Allocation-free. */
OPTICS_UI_API void optics_ui_emit_feedback(optics_ui *ui, const optics_ui_feedback_opts *opts);

/* Drain exactly one feedback event, oldest first. Returns false when empty. */
OPTICS_UI_API bool optics_ui_take_feedback(optics_ui *ui, optics_ui_feedback_event *out);

/* ================================================================== */
/*  Introspection (ADR-0189, ADR-0195)                                */
/*                                                                    */
/*  Read-only queries for diagnostics, automation, accessibility and  */
/*  runtime DevTools. Always compiled into every build; none of them  */
/*  mutate the frame. Node handles are the same one-frame borrows.    */
/* ================================================================== */

/* Fixed-capacity resources a frame can exhaust (ADR-0203). When one runs
 * out the frame degrades — the work that did not fit is dropped — and its
 * bit is raised in optics_ui_stats.overflow. optics_ui_begin clears them.
 * A correct UI raises none; each bit names the remedy. */
typedef enum optics_ui_overflow : uint32_t {
    OPTICS_UI_OVERFLOW_NONE = 0,
    /* Per-frame arena (optics_ui_desc.arena_bytes): draw commands, strings
     * or text lines were dropped. Virtualize large listings or raise it. */
    OPTICS_UI_OVERFLOW_ARENA = 1u << 0,
    /* The persistent allocator failed: a node or exit-animation snapshot
     * was not retained. */
    OPTICS_UI_OVERFLOW_MEMORY = 1u << 1,
    /* Id scopes nested deeper than OPTICS_UI_ID_DEPTH_MAX. */
    OPTICS_UI_OVERFLOW_ID_STACK = 1u << 2,
    /* Containers nested deeper than OPTICS_UI_CONTAINER_DEPTH_MAX. */
    OPTICS_UI_OVERFLOW_CONTAINER_STACK = 1u << 3,
    /* optics_ui_push_style nested deeper than OPTICS_UI_STYLE_DEPTH_MAX. */
    OPTICS_UI_OVERFLOW_STYLE_STACK = 1u << 4,
    /* optics_ui_clip_begin nested deeper than OPTICS_UI_CLIP_DEPTH_MAX. */
    OPTICS_UI_OVERFLOW_CLIP_STACK = 1u << 5,
} optics_ui_overflow;

/* Nesting limits behind the stack bits above. */
#define OPTICS_UI_ID_DEPTH_MAX 64u
#define OPTICS_UI_CONTAINER_DEPTH_MAX 64u
#define OPTICS_UI_STYLE_DEPTH_MAX 16u
#define OPTICS_UI_CLIP_DEPTH_MAX 8u

typedef struct optics_ui_stats {
    uint32_t live_nodes;    /* occupied store entries */
    uint32_t node_capacity; /* store table capacity (power of two) */
    uint32_t damage_rects;  /* regions the last completed build reported */
    size_t arena_used;      /* per-frame arena high-water this frame */
    size_t arena_capacity;
    uint32_t style_depth;   /* optics_ui_push_style depth */
    uint32_t open_overlays; /* transient overlays currently open */
    /* optics_ui_overflow bits raised by the frame just built (0 = none). */
    uint32_t overflow;
    /* Sibling id collisions in the frame just built. Each one dropped the
     * later widget: a retained id names exactly one node. `duplicate_id`
     * and `duplicate_parent_id` identify the first collision; the surviving
     * node is optics_ui_find(ui, duplicate_id). Two siblings collide only
     * when they share an explicit box.id or an interactive widget's label
     * (ADR-0203): give one a distinct id or scope it with optics_ui_push_id. */
    uint32_t duplicate_count;
    optics_ui_id duplicate_id;
    optics_ui_id duplicate_parent_id;
    uint64_t generation;            /* built-frame generation */
    uint64_t presented_generation;  /* generation of the activated snapshot */
    uint32_t pending_announcements; /* live-region ring depth (ADR-0191) */
    optics_ui_id focused_id;        /* currently focused node id (0 = none) */
    optics_ui_id active_id;         /* currently active/captured node id (0 = none) */
    uint32_t text_glyphs;           /* live glyph count in ui->text atlas */
    uint32_t text_atlas_pages;      /* active glyph atlas pages */
    uint64_t text_atlas_uploads;    /* cumulative GPU atlas region uploads */
    uint32_t pending_feedback;      /* interaction feedback ring depth (ADR-0213) */
} optics_ui_stats;

/* Write the complete current stats. Return false if either argument is null. */
OPTICS_UI_NODISCARD OPTICS_UI_API bool optics_ui_get_stats(const optics_ui *ui,
                                                           optics_ui_stats *out);

/* Topmost node under a point, in presented paint order: band, then band
 * order, then tree order, with the same clipping the engine hit-tests. `p` is
 * in logical UI pixels (the optics_ui_input.cursor space). Queries the last
 * activated snapshot, so it is meaningful any time after the first present and
 * returns nullptr before it. */
OPTICS_UI_API optics_ui_node *optics_ui_node_at(optics_ui *ui, optics_gfx_point p);

/* Number of direct children this frame. */
OPTICS_UI_API uint32_t optics_ui_node_child_count(const optics_ui_node *n);
/* The band the node is composited into (ADR-0060). FLOW nodes report BASE. */
OPTICS_UI_API optics_ui_band optics_ui_node_band(const optics_ui_node *n);
/* Union of what the node itself painted this frame, in UI logical pixels.
 * Empty when the node emitted nothing. Does not include descendants. */
OPTICS_UI_API optics_gfx_rect optics_ui_node_paint_rect(const optics_ui_node *n);
/* Copy the node's semantic record. Returns false when it declares none
 * (OPTICS_UI_ROLE_NONE). The strings are borrowed until the next begin. */
OPTICS_UI_API bool optics_ui_node_semantics(const optics_ui_node *n, optics_ui_semantics *out);

/* The style a widget actually resolved this frame (ADR-0189, ADR-0195).
 * Resolved style is not retained per node by default: it is captured only while
 * a host asks for it (DevTools sets the probe for its selected node), so
 * widgets pay nothing when nobody is inspecting. `id` is the captured node; a
 * query for any other node returns false. */
typedef struct optics_ui_node_style_info {
    optics_ui_id id;
    optics_ui_style_resolved style;
    uint32_t style_fields; /* OPTICS_UI_STYLE_* bits the instance set */
    float text_size;       /* resolved text size, 0 when the widget has no text */
    float text_weight;
} optics_ui_node_style_info;

/* Copy the resolved style captured for `n` by the single-node style probe.
 * Returns false when `n` was not the probed node or no probe ran yet. */
OPTICS_UI_API bool optics_ui_node_style(const optics_ui_node *n, optics_ui_node_style_info *out);

#ifdef __cplusplus
}
#endif

#endif /* OPTICS_UI_H */
