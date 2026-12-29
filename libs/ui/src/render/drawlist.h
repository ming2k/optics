#ifndef OPTICS_UI_RENDER_DRAWLIST_H
#define OPTICS_UI_RENDER_DRAWLIST_H

#include <optics/ui.h>

/* ------------------------------------------------------------------ */
/*  Draw command (ADR-0030) — coordinates relative to the node box    */
/* ------------------------------------------------------------------ */

typedef enum optics_ui_draw_kind : uint32_t {
    OPTICS_UI_DRAW_RECT = 0,
    OPTICS_UI_DRAW_BORDER = 1,
    OPTICS_UI_DRAW_TEXT = 2,
    OPTICS_UI_DRAW_IMAGE = 3,
    OPTICS_UI_DRAW_CLIP_PUSH = 4,
    OPTICS_UI_DRAW_CLIP_POP = 5,
    OPTICS_UI_DRAW_ICON = 6,
    OPTICS_UI_DRAW_SHADOW = 7,
    OPTICS_UI_DRAW_DISPLAY_LIST = 8,
} optics_ui_draw_kind;

typedef struct optics_ui_draw_cmd {
    optics_ui_draw_kind kind;
    /* Relative to the node's final_rect. With an explicit positive width,
     * a negative x anchors the rectangle to the trailing edge, and a negative
     * width/height centres the content instead of sizing it. */
    optics_gfx_rect rel;
    /* For `OPTICS_UI_DRAW_TEXT` only: the shaped advance of the run, recorded by the
     * widget that measured it. Replay positions the glyphs from it and the damage
     * walk reports those same pixels from it, so neither re-shapes — shaping is a
     * frame-scoped operation and running it inside a damage query corrupts the
     * glyph cache for the next frame. Zero means "not measured", and both
     * consumers fall back to `rel`. */
    float text_advance;
    /* Optional measured line height for `OPTICS_UI_DRAW_TEXT`: when positive
     * and `rel.h < 0.0f`, `optics_ui__text_bounds` centres the run vertically
     * inside the resolved `rel_rect.h` (shared by replay and damage). */
    float text_height;
    optics_gfx_color color;
    optics_gfx_color outline_color; /* opt-in foreground contour */
    optics_gfx_corner_radii corner_radii;
    float corner_curvature;
    float width;             /* border width */
    uint32_t border_edges;   /* optics_ui_edge bitmask for OPTICS_UI_DRAW_BORDER; 0 = all */
    optics_ui_shadow shadow; /* OPTICS_UI_DRAW_SHADOW parameters */
    float outline_width;
    const char *text; /* OPTICS_UI_DRAW_TEXT: arena-copied utf8 */
    float text_size;
    float text_weight;   /* 0 = use theme default */
    int32_t text_family; /* optics_ui_text_family captured at build; 0 = default */
    bool text_italic;
    /* CLIP_PUSH only: rel stores left, top, right, bottom insets. Resolve
     * the viewport against the solved box, including asymmetric padding. */
    bool clip_insets;
    /* OPTICS_UI_DRAW_TEXT single-line overflow policy (ADR-0180). ELLIPSIS runs
     * are fitted after layout against `final_rect.w - text_fit_inset`, so the
     * truncation always matches the solved geometry of the frame that paints. */
    optics_ui_text_overflow text_overflow;
    float text_fit_inset; /* horizontal box space the run may not occupy */
    /* OPTICS_UI_DRAW_TEXT: `rel.x` is the inset from the TRAILING edge and
     * `rel.w` the run's extent, so the run follows the solved box's right
     * edge (end-aligned text). Explicit, because a zero inset cannot be told
     * apart from the leading edge by sign alone (-0.0f < 0 is false). */
    bool text_anchor_end;
    /* For non-text commands with explicit positive width: `rel.x` is the
     * inset from the trailing edge (`box.x + box.w - rel.x - w`), allowing a
     * zero trailing inset that negative-x sign encoding cannot express. */
    bool anchor_end;
    /* For non-text commands with explicit positive extent (icons, images,
     * indicators): centre along X and/or Y inside the resolved `final_rect`,
     * using `rel.x` / `rel.y` as an optional offset from centre. */
    bool center_x;
    bool center_y;
    /* For non-text commands: intersect the resolved rect with the owning node's
     * solved box so decorations (underlines, strikethroughs, span chips) never
     * spill outside a constrained widget. */
    bool clamp_to_box;
    optics_ui_icon_id icon_id; /* OPTICS_UI_DRAW_ICON: built-in or context-registered id */
    /* OPTICS_UI_DRAW_IMAGE / OPTICS_UI_DRAW_DISPLAY_LIST: host objects. Each is
     * retained in the frame reference ledger when its command is pushed, so the
     * caller's own reference may be dropped as soon as the build call returns. */
    optics_gfx_image *image;
    optics_ui_image_fit image_fit;
    const optics_gfx_display_list *display_list;
    uint64_t display_list_revision; /* caller content revision; 0 = pointer identity */
} optics_ui_draw_cmd;

/* An ELLIPSIS text command awaiting its post-layout fit (ADR-0180). */
typedef struct optics_ui_text_fit {
    optics_ui_node *node;
    uint32_t cmd; /* index into node->cmds */
} optics_ui_text_fit;

void optics_ui__drawlist_push(optics_ui *ui, optics_ui_node *n, optics_ui_draw_cmd cmd);

#endif
