/*
 * optics/text.h — text shaping, layout, and glyph-run rendering (ADR-0016, ADR-0106).
 *
 * The optional text library measures styled UTF-8 and renders positioned
 * glyphs through liboptics_gfx. The host supplies text, style and layout
 * constraints and handles editing commands and input methods.
 */

#ifndef OPTICS_TEXT_H
#define OPTICS_TEXT_H

#include <optics/gfx/canvas.h> /* optics_gfx_canvas, optics_gfx_color */
#include <optics/gfx/core.h>   /* optics_gfx_device, optics_gfx_result */
#include <optics/gfx/math.h>   /* optics_gfx_arena */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ================================================================== */
/*  Visibility                                                        */
/* ================================================================== */

#if defined(_WIN32) && !defined(OPTICS_TEXT_STATIC)
#ifdef OPTICS_TEXT_BUILDING
#define OPTICS_TEXT_API __declspec(dllexport)
#else
#define OPTICS_TEXT_API __declspec(dllimport)
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define OPTICS_TEXT_API __attribute__((visibility("default")))
#else
#define OPTICS_TEXT_API
#endif

#define OPTICS_TEXT_VERSION_MAJOR 0
#define OPTICS_TEXT_VERSION_MINOR 0
#define OPTICS_TEXT_VERSION_PATCH 141

/* Packed integer version, monotonic — identical layout to OPTICS_GFX_VERSION_NUMBER. */
#define OPTICS_TEXT_VERSION_NUMBER                                                                 \
    (((uint32_t)OPTICS_TEXT_VERSION_MAJOR << 16) | ((uint32_t)OPTICS_TEXT_VERSION_MINOR << 8) |    \
     (uint32_t)OPTICS_TEXT_VERSION_PATCH)

OPTICS_TEXT_API void optics_text_version(int *major, int *minor, int *patch);
OPTICS_TEXT_API uint32_t optics_text_version_number(void);
/* Return true only for an exact match with the loaded library version. */
OPTICS_TEXT_API bool optics_text_version_check(int major, int minor, int patch);
OPTICS_TEXT_API const char *optics_text_version_string(void);

/* ================================================================== */
/*  Types                                                             */
/* ================================================================== */

/* Opaque shaping / layout / atlas context. One per device. Thread-affine. */
typedef struct optics_text_ctx optics_text_ctx;

/* Typeface family. Built-in slots are 0..3; custom families registered at
 * runtime via optics_text_register_font_family start at
 * OPTICS_TEXT_FAMILY_CUSTOM_BASE (ADR-0208). */
#define OPTICS_TEXT_MAX_CUSTOM_FAMILIES 16u
#define OPTICS_TEXT_MAX_FACES_PER_FAMILY 32u

typedef enum : uint32_t {
    OPTICS_TEXT_FAMILY_DEFAULT = 0,     /* use the context default (sans-serif) */
    OPTICS_TEXT_FAMILY_SANS = 1,        /* sans-serif                           */
    OPTICS_TEXT_FAMILY_SERIF = 2,       /* serif                                */
    OPTICS_TEXT_FAMILY_MONO = 3,        /* monospace                            */
    OPTICS_TEXT_FAMILY_CUSTOM_BASE = 4, /* first runtime-registered family id   */
} optics_text_family;

/* One font face inside a custom family registration (TTF/OTF/TTC bytes). */
typedef struct optics_text_font_face_desc {
    const uint8_t *bytes; /* font file bytes; copied by the engine          */
    size_t size;          /* byte length (> 0)                              */
    uint32_t face_index;  /* face index inside a TTC (0 for single-face)    */
    float weight;         /* CSS weight 100..900 (0 => infer from font)     */
    bool italic;          /* true for italic / oblique face                 */
} optics_text_font_face_desc;

/* Descriptor for registering a custom typeface family (ADR-0208, ADR-0228). */
typedef struct optics_text_font_family_desc {
    const optics_text_font_face_desc *faces; /* 1..N weight/italic faces            */
    size_t face_count;
    /* Next family in the ordered fallback chain: a built-in generic family
     * (SANS/SERIF/MONO; DEFAULT/0 => SANS) or any live custom family handle
     * previously registered on the same context. */
    optics_text_family fallback;
} optics_text_font_family_desc;

/* How a run looks. */
typedef struct optics_text_style {
    float size_px;
    float weight;
    optics_gfx_color color;
    optics_text_family family;
    bool italic;
} optics_text_style;

/* Shaped extent of a run, logical pixels. `baseline` is from the top. */
typedef struct optics_text_metrics {
    float width;
    float height;
    float baseline;
} optics_text_metrics;

/* A horizontal span [x0, x1) in logical pixels. */
typedef struct optics_text_xrange {
    float x0;
    float x1;
} optics_text_xrange;

/* Construction parameters. */
typedef struct optics_text_desc {
    optics_gfx_device *device; /* nullptr for CPU rendering or measurement */
    float scale;               /* initial device-pixel scale; 0 => 1.0        */
} optics_text_desc;

/* ================================================================== */
/*  Lifecycle                                                         */
/* ================================================================== */

OPTICS_GFX_NODISCARD OPTICS_TEXT_API optics_gfx_result
optics_text_create(const optics_text_desc *desc, optics_text_ctx **out);
OPTICS_GFX_NODISCARD OPTICS_TEXT_API optics_text_ctx *optics_text_retain(optics_text_ctx *t);
OPTICS_TEXT_API void optics_text_release(optics_text_ctx *t);

/* A failed upload remains pending and does not advance the atlas epoch.
 * Retry with optics_text_flush_atlas before replaying affected runs. */
OPTICS_GFX_NODISCARD OPTICS_TEXT_API bool optics_text_has_pending_uploads(const optics_text_ctx *t);

typedef struct optics_text_flush_atlas_opts {
    optics_gfx_frame *frame; /* nullable: host-atlas paths */
} optics_text_flush_atlas_opts;

OPTICS_GFX_NODISCARD OPTICS_TEXT_API optics_gfx_result
optics_text_flush_atlas(optics_text_ctx *t, const optics_text_flush_atlas_opts *opts);
OPTICS_GFX_NODISCARD OPTICS_TEXT_API uint64_t
optics_text_get_atlas_epoch(const optics_text_ctx *t, const optics_gfx_frame *f);

/* Scoped atlas upload batching (ADR-0193). Bracketing a frame's sequence of
 * optics_text_record calls defers per-run GPU atlas uploads into a single
 * per-page region upload when the outermost batch ends. Page rollovers and
 * atlas clears still flush the outgoing page immediately (ADR-0179).
 * The outermost end closes the batch even if its upload fails. */
OPTICS_TEXT_API void optics_text_begin_batch(optics_text_ctx *t);
OPTICS_GFX_NODISCARD OPTICS_TEXT_API optics_gfx_result optics_text_end_batch(optics_text_ctx *t);

/* Scale contract. */
OPTICS_TEXT_API void optics_text_set_scale(optics_text_ctx *t, float scale);
OPTICS_TEXT_API float optics_text_scale(const optics_text_ctx *t);

OPTICS_TEXT_API optics_text_family optics_text_default_family(const optics_text_ctx *t);
OPTICS_TEXT_API void optics_text_set_default_family(optics_text_ctx *t, optics_text_family family);

/* Register a custom typeface family from in-memory TTF/OTF/TTC bytes
 * (ADR-0208, ADR-0228). The engine validates and copies the font bytes so
 * callers may release their buffer immediately upon return. Returned handles
 * are generational so recycled slots never alias stale handles. Glyphs
 * missing from the registered faces walk `desc->fallback` (which may chain
 * through live custom families before reaching a built-in generic family and
 * platform patch discovery for rare scripts such as CJK or emoji). Passing a
 * stale or unknown custom handle in `desc->fallback` fails with
 * OPTICS_GFX_ERROR_INVALID_ARGUMENT. */
OPTICS_GFX_NODISCARD OPTICS_TEXT_API optics_gfx_result optics_text_register_font_family(
    optics_text_ctx *t, const optics_text_font_family_desc *desc, optics_text_family *out_family);

/* Unregister a custom typeface family and release its font bytes, slot faces,
 * and dependent cached glyphs/layouts (ADR-0228). Live custom families whose
 * fallback pointed to `family` are re-linked to `family`'s own fallback.
 * Passing nullptr, a built-in family, or a stale handle is a safe no-op. */
OPTICS_TEXT_API void optics_text_unregister_font_family(optics_text_ctx *t,
                                                        optics_text_family family);

/* BCP-47 language tag used for HarfBuzz OpenType `locl` shaping (e.g. "zh-Hans",
 * "ja", "en"). Passing nullptr or "" resets to HarfBuzz's process-default locale.
 * Calling with the already-active tag is a zero-cost no-op. */
OPTICS_TEXT_API void optics_text_set_language(optics_text_ctx *t, const char *bcp47);
/* Returns the active explicit BCP-47 tag, or nullptr when using the default locale. */
OPTICS_TEXT_API const char *optics_text_language(const optics_text_ctx *t);

OPTICS_TEXT_API void optics_text_compact(optics_text_ctx *t);

/* ================================================================== */
/*  Diagnostics                                                       */
/* ================================================================== */

typedef struct optics_text_stats {
    uint32_t glyph_cap;
    uint32_t glyph_count;
    uint32_t glyph_max_cap;
    uint64_t glyph_hits;
    uint64_t glyph_misses;
    uint64_t glyph_evictions;
    uint64_t glyph_invalidations;
    uint64_t glyph_grows;
    uint64_t atlas_clears;
    uint32_t atlas_pages;
    uint64_t atlas_uploads; /* GPU region uploads issued via optics_gfx_image_update_region */

    /* Paragraph and string layout caches. A steady-state UI frame must show
     * `*_misses` unchanged across it: a miss means the frame re-shaped and
     * re-allocated a string it laid out on the previous frame, which breaks
     * the zero-allocation frame contract (ADR-0109)
     * and is the most expensive text path there is. Capture the counters
     * before and after a repeated frame and compare. */
    uint32_t paragraph_cap;  /* table capacity (power of two), 0 = never used */
    uint32_t paragraph_live; /* cached layouts                              */
    uint64_t paragraph_hits;
    uint64_t paragraph_misses;
    uint64_t paragraph_evictions;
    uint32_t layout_cap;  /* string layout cache capacity */
    uint32_t layout_live; /* entries holding a shaped run */
} optics_text_stats;

OPTICS_TEXT_API void optics_text_get_stats(const optics_text_ctx *t, optics_text_stats *out);

/* ================================================================== */
/*  Measure                                                           */
/* ================================================================== */

typedef struct optics_text_measure_opts {
    const char *utf8;
    size_t len;
    const optics_text_style *style; /* nullable: engine defaults */
} optics_text_measure_opts;

OPTICS_TEXT_API optics_text_metrics optics_text_measure(optics_text_ctx *t,
                                                        const optics_text_measure_opts *opts);

/* ================================================================== */
/*  Draw                                                              */
/* ================================================================== */

typedef struct optics_text_draw_opts {
    optics_gfx_canvas *canvas;
    optics_gfx_arena *arena; /* nullable: canvas-owned allocations */
    float x, y;
    const char *utf8;
    size_t len;
    const optics_text_style *style; /* nullable: engine defaults */
    optics_gfx_color outline_color;
    float outline_width; /* 0 = fill only */
} optics_text_draw_opts;

OPTICS_TEXT_API void optics_text_draw(optics_text_ctx *t, const optics_text_draw_opts *opts);

typedef struct optics_text_record_opts {
    optics_gfx_encoder *encoder;
    float x, y;
    const char *utf8;
    size_t len;
    optics_text_style style;
    optics_gfx_color outline_color;
    float outline_width; /* 0 = fill only */
} optics_text_record_opts;

OPTICS_GFX_NODISCARD OPTICS_TEXT_API optics_gfx_result
optics_text_record(optics_text_ctx *t, const optics_text_record_opts *opts);

/* ================================================================== */
/*  Caret and selection mapping (BiDi-correct)                        */
/* ================================================================== */

/* Extra em between adjacent letter clusters or across scripts. Applied
 * after shaping, before wrapping. The built-in mono family always uses
 * the default policy (zero tracking, a quarter em across scripts). */
typedef struct optics_text_spacing_policy {
    float cjk_tracking_em;
    float latin_tracking_em;
    float interscript_gap_em;
} optics_text_spacing_policy;

/* Set proportional text spacing. Values are in [0, 1]. An invalid field
 * rejects the entire update. Pass nullptr to restore engine defaults.
 * Re-layout retained geometry after a change. */
OPTICS_TEXT_API void optics_text_set_spacing_policy(optics_text_ctx *t,
                                                    const optics_text_spacing_policy *policy);

typedef struct optics_text_spacing_opts {
    const char *utf8;
    size_t len, byte;
    float size_px; /* paragraph em, zero selects the engine default */
    optics_text_family left_family, right_family; /* actual adjoining fragments */
} optics_text_spacing_opts;

/* Logical pixels of automatic spacing at a UTF-8 boundary. Include the line
 * prefix for script inheritance. Returns zero at line edges, invalid offsets
 * and typed spaces. All pointers are borrowed for this call. Use between
 * separately styled fragments, never in addition to shaping a single run. */
OPTICS_TEXT_API float optics_text_spacing(optics_text_ctx *t, const optics_text_spacing_opts *opts);

/* Insertion stops use shaped cluster cells. Adjacent cells share the midpoint
 * of automatic spacing. Glyph ink offsets do not move the stops. A typed
 * space keeps its own cell. Hit testing and visual motion use these same
 * stops, including the logical end of right-to-left text. */
typedef struct optics_text_caret_cell {
    size_t byte, end;        /* logical UTF-8 range [byte, end) */
    float leading, trailing; /* logical px, decreasing for RTL */
} optics_text_caret_cell;

typedef struct optics_text_caret_cells_opts {
    const char *utf8;
    size_t len;
    const optics_text_style *style; /* nullable: engine defaults */
    optics_text_caret_cell *out;    /* caller-owned, nullable for a count query */
    size_t max;                     /* capacity in cells */
} optics_text_caret_cells_opts;

/* Borrow the input and write at most max cells in visual order. Returns the
 * total count, including cells beyond capacity, or zero for an empty layout.
 * Clients with their own Unicode segmentation can subdivide ligatures or
 * coalesce fallback clusters without repeated layout lookups. */
OPTICS_TEXT_API size_t optics_text_caret_cells(optics_text_ctx *t,
                                               const optics_text_caret_cells_opts *opts);

typedef struct optics_text_caret_ink_opts {
    const char *utf8;
    size_t len, byte;
    const optics_text_style *style;
    float x; /* logical draw origin of this run */
} optics_text_caret_ink_opts;

typedef struct optics_text_ink_edges {
    float left, right;
    bool has_left, has_right;
} optics_text_ink_edges;

/* Inner edges of the two visual clusters at a caret stop, in the same
 * logical coordinates as x. Left is the exclusive end of the left mask,
 * right the start of the right mask. They can overlap. Missing neighbours,
 * blanks and cluster interiors have no ink. Uses foreground coverage before
 * canvas transforms, without outline or decoration. For painting only. */
OPTICS_TEXT_API optics_text_ink_edges optics_text_caret_ink(optics_text_ctx *t,
                                                            const optics_text_caret_ink_opts *opts);

typedef struct optics_text_x_for_byte_opts {
    const char *utf8;
    size_t len;
    size_t byte;
    const optics_text_style *style; /* nullable: engine defaults */
} optics_text_x_for_byte_opts;

OPTICS_TEXT_API float optics_text_x_for_byte(optics_text_ctx *t,
                                             const optics_text_x_for_byte_opts *opts);

typedef struct optics_text_byte_for_x_opts {
    const char *utf8;
    size_t len;
    float local_x;
    const optics_text_style *style; /* nullable: engine defaults */
} optics_text_byte_for_x_opts;

OPTICS_TEXT_API size_t optics_text_byte_for_x(optics_text_ctx *t,
                                              const optics_text_byte_for_x_opts *opts);

typedef struct optics_text_selection_rects_opts {
    const char *utf8;
    size_t len;
    size_t lo, hi;
    const optics_text_style *style; /* nullable: engine defaults */
    optics_text_xrange *out;
    int max;
} optics_text_selection_rects_opts;

/* Return visual intervals for the half-open byte range [lo, hi).
 * A selection boundary inside a shaping cluster includes the whole cell. */
OPTICS_TEXT_API int optics_text_selection_rects(optics_text_ctx *t,
                                                const optics_text_selection_rects_opts *opts);

typedef struct optics_text_visual_move_opts {
    const char *utf8;
    size_t len;
    size_t byte;
    bool forward;
    const optics_text_style *style; /* nullable: engine defaults */
} optics_text_visual_move_opts;

OPTICS_TEXT_API size_t optics_text_visual_move(optics_text_ctx *t,
                                               const optics_text_visual_move_opts *opts);

/* ================================================================== */
/*  Paragraph layout (ADR-0186)                                       */
/* ================================================================== */

typedef enum optics_text_align : uint32_t {
    OPTICS_TEXT_ALIGN_START = 0,
    OPTICS_TEXT_ALIGN_END = 1,
    OPTICS_TEXT_ALIGN_CENTER = 2,
    /* Justification distributes the leftover width at UAX#14 break
     * opportunities (spaces and ideograph boundaries); the last line of a
     * paragraph stays start-aligned. Per-gap positions are exposed as
     * optics_text_line_run, so a renderer can draw each run at its own x. */
    OPTICS_TEXT_ALIGN_JUSTIFY = 3,
} optics_text_align;

typedef enum optics_text_overflow : uint32_t {
    OPTICS_TEXT_OVERFLOW_CLIP = 0,
    OPTICS_TEXT_OVERFLOW_ELLIPSIS = 1,
} optics_text_overflow;

/* One styled stretch of a paragraph (ADR-0204). Spans partition the text in
 * order: span i covers [span[i-1].byte_end, span[i].byte_end), the first
 * starts at 0 and the last must end at `len`, on UTF-8 boundaries. A zero
 * field inherits the paragraph style; `italic` is OR-ed with it. */
typedef struct optics_text_span {
    size_t byte_end;
    optics_text_style style;
} optics_text_span;

typedef struct optics_text_paragraph_opts {
    const char *utf8;
    size_t len;
    const optics_text_style *style; /* nullable: engine defaults; the base of every span */
    float max_width;                /* <= 0 = unconstrained (mandatory breaks only) */
    /* Line box height. 0 = each line's own font metrics (the tallest span on
     * it) plus `line_gap`; > 0 = absolute logical px for every line. */
    float line_height;
    float line_gap; /* extra leading per line, split above and below; ignored with line_height */
    optics_text_align align;
    uint32_t max_lines; /* 0 = unlimited */
    optics_text_overflow overflow;
    /* Optional styled spans (borrowed for the call). None = one run in `style`. */
    const optics_text_span *spans;
    uint32_t span_count;
} optics_text_paragraph_opts;

/* One stretch of a line drawn on its own. A line carries runs when it is
 * justified (consecutive runs separated by the widened gaps) or when the
 * paragraph has spans (one run per span and bidi level, in visual order).
 * Otherwise run_count == 0 and the line is one stretch at its `x`. */
typedef struct optics_text_line_run {
    size_t byte_start; /* inclusive logical byte offset in utf8 */
    size_t byte_end;   /* exclusive logical byte offset in utf8 */
    float x;           /* paragraph-local visual x of this run */
    float y;           /* run top below the line top: aligns mixed sizes on one baseline */
    uint32_t span;     /* index into the paragraph's spans; 0 without spans */
} optics_text_line_run;

/* One resolved visual line box in paragraph-local logical pixels. */
typedef struct optics_text_line {
    size_t byte_start; /* inclusive logical byte offset in utf8 */
    size_t byte_end;   /* exclusive logical byte offset (trailing break/spaces trimmed) */
    float x;           /* alignment offset from paragraph left edge, logical px */
    float y;           /* line top from paragraph origin, logical px */
    float width;       /* shaped visual width of the line, logical px */
    float height;      /* line box height, logical px */
    float baseline;    /* baseline offset from line top, logical px */
    bool ellipsized;   /* true when truncated for U+2026 on this line */
    /* Justified lines only: the first run's index in paragraph.runs and how
     * many runs this line owns. 0 = draw the whole line as one run at `x`. */
    uint32_t first_run;
    uint32_t run_count;
} optics_text_line;

typedef struct optics_text_paragraph {
    optics_text_line *lines; /* caller-supplied buffer (from layout_opts.lines) */
    uint32_t line_count;     /* lines written into `lines` (<= line_capacity) */
    uint32_t total_lines;    /* total lines required (> line_capacity if truncated by buffer) */
    float width;             /* widest line in logical px */
    float height;            /* total paragraph height in logical px */
    bool truncated;          /* true when max_lines cut off remaining text */
    /* The resolved style this layout was built with. The caret queries use it
     * when their own `style` is null, so they can never measure a line in a
     * different size/weight than the one it was laid out in. */
    optics_text_style style;
    /* Calls that declared `runs`: the caller's buffer, the runs written into
     * it, and the total number the layout needs (equal unless the buffer was
     * too small). */
    optics_text_line_run *runs;
    uint32_t run_count;
    uint32_t total_runs;
    /* The spans the layout was built with (borrowed from the opts): caret
     * queries measure each run in its span's style. */
    const optics_text_span *spans;
    uint32_t span_count;
} optics_text_paragraph;

typedef struct optics_text_paragraph_layout_opts {
    optics_text_paragraph_opts paragraph;
    optics_text_line *lines; /* caller buffer; nullptr with line_capacity == 0 counts only */
    uint32_t line_capacity;
    /* Justification runs. Ask with runs == nullptr / run_capacity == 0 to
     * learn paragraph.total_runs, then call again with a buffer that large;
     * line.first_run indexes this array, so a short buffer truncates the
     * model, not just the copy. */
    optics_text_line_run *runs;
    uint32_t run_capacity;
} optics_text_paragraph_layout_opts;

/* Lay out a paragraph using UAX#14 line breaking and per-line BiDi shaping.
 * Results are cached per context so steady-state frames allocate nothing. */
OPTICS_GFX_NODISCARD OPTICS_TEXT_API optics_gfx_result optics_text_paragraph_layout(
    optics_text_ctx *t, const optics_text_paragraph_layout_opts *opts, optics_text_paragraph *out);

/* Line-aware caret mapping (paragraph-local logical x). `line` clamps to the
 * last line in `paragraph`. Both queries measure with the style the paragraph
 * was laid out in, and on a justified line they honour its runs, so caret
 * geometry always matches what was drawn. */
typedef struct optics_text_paragraph_x_for_byte_opts {
    const char *utf8;
    size_t len;
    const optics_text_paragraph *paragraph;
    uint32_t line;
    size_t byte;
} optics_text_paragraph_x_for_byte_opts;

OPTICS_TEXT_API float
optics_text_paragraph_x_for_byte(optics_text_ctx *t,
                                 const optics_text_paragraph_x_for_byte_opts *opts);

typedef struct optics_text_paragraph_byte_at_opts {
    const char *utf8;
    size_t len;
    const optics_text_paragraph *paragraph;
    uint32_t line;
    float local_x;
} optics_text_paragraph_byte_at_opts;

OPTICS_TEXT_API size_t
optics_text_paragraph_byte_at(optics_text_ctx *t, const optics_text_paragraph_byte_at_opts *opts);

#ifdef __cplusplus
}
#endif

#endif /* OPTICS_TEXT_H */
