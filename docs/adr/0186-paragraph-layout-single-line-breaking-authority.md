---
id: ADR-0186
title: "Paragraph layout: one line-breaking authority inside text"
status: accepted
date: 2026-11-30
scope: [text, ui]
amends: [ADR-0016, ADR-0105, ADR-0180]
superseded_by: null
negative_knowledge: true
---

# ADR-0186: Paragraph layout — one line-breaking authority

- Status: Accepted
- Date: 2026-11-30
- Amended: 2026-12-08 by [ADR-0204](0204-styled-text-spans.md) — styled spans; spanned lines carry runs in visual order (run-level BiDi reordering).
- Deciders: Optics Architecture Working Group
- Consulted: text engine (HarfBuzz/FriBidi/FreeType), ui layout, ui textedit
- Informed: Core Engineering
- Amends: [ADR-0016](0016-pure-rhi-and-draw-primitives.md) (text seam scope),
  [ADR-0105](0105-lens-flow-wrap-and-stack-layout-and-surface-tokens.md) (line wrapping),
  [ADR-0180](0180-ui-compositional-expressiveness-insets-edges-ellipsis-shadow.md) (ellipsis)

---

## Context and Problem Statement

`libs/text` shapes, measures and rasterises **one line**. Everything that makes
text a paragraph lives in `libs/ui`, hand-rolled, three times:

- `libs/ui/src/widgets/label.c:6-8` defines a line break as an ASCII space,
  tab or CR. `wrapped_line_end` (`:45-110`) then fits with
  `optics_text_byte_for_x`, walks back codepoint by codepoint, and searches
  backwards for a single-byte space. No newline class, no Unicode spaces
  (U+00A0, U+3000), no CJK break opportunities, no hyphenation, no
  break-before/after punctuation rules.
- `libs/ui/src/widgets/textedit.c:405-467` re-derives line finding, per-line
  prefix widths and hit-testing with one `optics_text_measure` per prefix —
  O(codepoints) shaping-cache lookups per click.
- Line height is invented twice: label uses `measure("Ag").height` plus
  `max(0.25*size, 2)` gap (`label.c:186-188`), textedit uses `1.4×`
  (`textedit.c:7,517-519`). Neither is a font metric, and neither is a
  paragraph property.

Two structural limits follow:

1. **A break class is not a space.** Thai, CJK, hyphenated Latin and RTL
   scripts need UAX#14 rules; an ASCII-space rule silently produces
   overflowing or unbreakable lines, and the overflow path clips or ellipsizes
   (`libs/ui/src/render/replay.c:534-543`).
2. **Bidi reordering happens once, over the whole input.** `reorder_runs_visual`
   (`libs/text/src/itemize.c:39-73`) implements UBA rule L2 at **run**
   granularity for the entire string — valid for one line, wrong for a
   paragraph, because each line must be reordered independently. Caret mapping
   (`optics_text_x_for_byte`, `text.h:200`) has no line parameter, so a
   multi-line RTL document cannot be edited correctly today.

There is no `UAX#14`, `line_break` or `linebreak` implementation anywhere in
the tree (verified by grep). This is the largest remaining engine gap after the
paragraph-consuming widgets already shipped.

---

## Decision Drivers

1. **One authority.** Break opportunities, line boxes, alignment and
   truncation belong where shaping and metrics live, not in each widget.
2. **Correctness is Unicode, not ASCII.** UAX#14 (line breaking) and UAX#9 per
   line (bidi) with a pinned Unicode version; no silent ASCII fallback.
3. **Editing requires line-aware mapping.** Caret/selection must be a function
   of (byte, side, line) — the current one-dimensional mapping cannot express a
   soft line boundary.
4. **Zero-allocation steady state survives.** A paragraph call inside
   `optics_ui_begin…end` may not allocate; it must hit a cache keyed by
   content+style+width, exactly like `optics_text_measure` does today
   (`layout.c:394-401`).
5. **Break clean.** The ui-side wrappers are deleted, not left as a fallback.
   Two wrapping algorithms are two truths.

---

## Architectural Decisions (proposed)

### 1. Public paragraph API (`<optics/text.h>`)

```c
typedef enum optics_text_align : uint32_t {
    OPTICS_TEXT_ALIGN_START = 0,
    OPTICS_TEXT_ALIGN_END = 1,
    OPTICS_TEXT_ALIGN_CENTER = 2,
    OPTICS_TEXT_ALIGN_JUSTIFY = 3,
} optics_text_align;

typedef enum optics_text_overflow : uint32_t {
    OPTICS_TEXT_OVERFLOW_CLIP = 0,
    OPTICS_TEXT_OVERFLOW_ELLIPSIS = 1,
} optics_text_overflow;

typedef struct optics_text_paragraph_opts {
    const char *utf8;
    size_t len;
    const optics_text_style *style; /* nullable: engine defaults */
    float max_width;                /* required, > 0; logical px */
    float line_height;              /* 0 = font metrics; > 0 = absolute */
    optics_text_align align;
    uint32_t max_lines;             /* 0 = unlimited */
    optics_text_overflow overflow;
} optics_text_paragraph_opts;

typedef struct optics_text_line {
    size_t byte_start, byte_end; /* logical byte range, newline excluded */
    float x, y, width, height;   /* line box, paragraph-local logical px */
    float baseline;              /* from the line top */
    const optics_text_xrange *runs; /* visual-order spans, arena-owned */
    uint32_t run_count;
} optics_text_line;

typedef struct optics_text_paragraph {
    optics_text_line *lines; /* caller-arena-owned */
    uint32_t line_count;
    float width, height;     /* resolved paragraph extent */
} optics_text_paragraph;

typedef struct optics_text_paragraph_layout_opts {
    const optics_text_paragraph_opts *paragraph;
    optics_text_xrange *runs;      /* caller buffer */
    uint32_t run_capacity;
    optics_text_line *lines;       /* caller buffer */
    uint32_t line_capacity;
} optics_text_paragraph_layout_opts;

OPTICS_GFX_NODISCARD OPTICS_TEXT_API optics_gfx_result
optics_text_paragraph_layout(optics_text_ctx *t,
                             const optics_text_paragraph_layout_opts *opts,
                             optics_text_paragraph *out);

/* Line-aware caret/selection. `line` clamps to the last line. Both measure
 * with `paragraph->style` and honour a justified line's runs; there is no
 * per-call style, so caret geometry cannot disagree with the layout. */
typedef struct optics_text_paragraph_x_for_byte_opts {
    const char *utf8;
    size_t len;
    const optics_text_paragraph *paragraph;
    uint32_t line;
    size_t byte;
} optics_text_paragraph_x_for_byte_opts;

OPTICS_TEXT_API float optics_text_paragraph_x_for_byte(
    optics_text_ctx *t, const optics_text_paragraph_x_for_byte_opts *opts);

typedef struct optics_text_paragraph_byte_at_opts {
    const char *utf8;
    size_t len;
    const optics_text_paragraph *paragraph;
    uint32_t line;
    float local_x;
} optics_text_paragraph_byte_at_opts;

OPTICS_TEXT_API size_t optics_text_paragraph_byte_at(
    optics_text_ctx *t, const optics_text_paragraph_byte_at_opts *opts);
```

Caller buffers keep the call allocation-free and let the caller size once.
`lines`/`runs` are filled by the engine; both are valid until the context is
mutated (scratch or cache), documented the same way as `optics_text_measure`'s
cache-owned glyphs (`layout.c:541-551`).

### 2. Break opportunities (UAX#14 subset, pinned)

`libs/text/src/uax14.c` implements the pair table for these classes and no
others, with `OPTICS_TEXT_UNICODE_VERSION` recorded in a tracked file:

| Class | Covered |
|---|---|
| Mandatory (`BK`, `CR`, `LF`, `NL`) | hard break, never joined |
| `SP`, `ZW` | break after |
| `BA`, `HY`, `HH` | break after (hyphen stays on the preceding line) |
| `OP`, `QU`, `CL`, `EX`, `IS` | no break before closing/opening pairs |
| `ID`, `EB`, `EM` | break between CJK/emoji units |
| `NU`, `AL`, `HL` | no break inside a word/number |
| `CM`/`ZWJ` | attach to the preceding base |
| fallback | grapheme-cluster hard break when a single unit exceeds `max_width` |

Hyphenation dictionaries, tab stops and first-line indent are explicit
non-goals. Justification distributes the leftover width at the existing
opportunities (no glyph insertion, no kerning expansion); its per-gap run
offsets are part of the public model.

### 3. Per-line bidi, per-line boxes

- Run/level itemisation stays (`itemize.c`), but the UBA L2 reorder is applied
  **per line** over that line's level slice.
- `baseline = max(ascent)` over the line's runs; `height = baseline + max(descent)`;
  `line_height > 0` adds half-leading symmetrically.
- Justification distributes the leftover width at `SP`/`ID` opportunities only;
  the last line is left-aligned (`START`). It is applied only to a line whose
  boundary caret positions advance left-to-right; an RTL or mixed line stays
  start-aligned (`run_count == 0`) because its logical order is not its visual
  order. Run-level bidi reordering is the gate for justifying such a line —
  until then the text is correct and unjustified, never reordered.
- `max_lines` truncates and, with `OVERFLOW_ELLIPSIS`, replaces the last line's
  tail at a **break opportunity** (not mid-cluster), reusing the existing
  U+2026 fitting rule (`seam.c:103-167`) moved into text.

### 4. ui becomes a consumer (clean break)

Deleted, not deprecated:

- `label.c:6-110` (`ascii_wrap_space`, `middle_dot_at`, UTF-8 boundary walk,
  `measure_slice`, `wrapped_line_end`);
- `label.c:181-221` line loop and invented line height/gap;
- `textedit.c:405-467` (`find_line`, `line_length`, `prefix_width`,
  `hit_test_line`) and its 1.4× line height;
- `seam.c:103-167` (`optics_ui__ellipsize_to_arena`) and the post-layout fit
  loop where the paragraph call can decide at layout time
  (`optics_ui__text_fit_resolve` remains only for commands whose width is known
  after flex shrink, ADR-0180).

`optics_ui_text_line` gains `height` and `baseline`; the label and textedit
skins keep their one-command-per-line emission. Textedit becomes soft-wrapping
because its content is a paragraph, not a `'\n'` list.

### 5. Cache and zero-allocation

The paragraph result must be retrievable on the next frame without allocation.
Key: content hash, style fields, `max_width`, `line_height`, `align`,
`max_lines`, `overflow`, ctx scale. The cache follows the existing layout-cache
policy (`TXT_LAYOUT_CACHE_INIT/MAX`, high-water scratch, `optics_text_compact`
releases it). `tests/ui/test_zero_alloc.c`'s measured scene gains a wrapped,
ellipsized label and a wrapped textedit.

### 6. Implementation status

**Stage 1 landed** (2026-11-30): `uax14.c`/`uax14.h` (class + pair rules,
pinned `OPTICS_TEXT_UNICODE_VERSION`), `paragraph.c`
(`optics_text_paragraph_layout`, line-aware caret queries, cache keyed by
content+style+width+flags, high-water scratch released by
`optics_text_compact`/shutdown), and the **label** consumer: `label.c`'s
ASCII-space wrapper, UTF-8 boundary walk and middle-dot special case are
deleted; labels now lay out through `optics_text_paragraph_layout`. Verified by
`tests/text/unit/test_uax14.c` (77 checks) and
`tests/text/unit/test_text_paragraph.c` (71 checks, font-independent), plus the
unchanged `tests/ui` suite and `test_zero_alloc`.

**Stage 2a landed** (2026-11-30): `optics_ui__ellipsize_to_arena` no longer
contains a second per-codepoint fitting loop — it asks
`optics_text_paragraph_layout` for one ellipsized line and copies the returned
byte range (`seam.c`). `optics_ui_text_line` gains `height`/`baseline`, filled
from the paragraph line box, so skins no longer re-derive a line height from
the font size. Verified by the unchanged `test_compositional_cmds`,
`test_text_containment`, `test_label_centering` and `test_zero_alloc`.

**Stage 2b landed** (2026-11-30): textedit's `find_line`, `line_length`,
`prefix_width` and `hit_test_line` are deleted. One paragraph layout per frame
is the line authority for click/drag hit-testing, Up/Down/Home/End, triple-click
line selection, caret geometry, content extents and rendering; soft wrapping is
enabled by laying out against the field's viewport width. A trailing newline
shows the empty last line an editor must have. Verified by
`tests/ui/test_textedit.c` (294 checks, including new soft-wrap
click/Down/Home/End and trailing-newline cases), `test_text_containment` and
`test_zero_alloc`.

**Stage 3 landed** (2026-11-30): `OPTICS_TEXT_ALIGN_JUSTIFY` distributes the
leftover width at the line's UAX#14 opportunities and exposes per-gap
`optics_text_line_run` offsets (`paragraph.runs`, `line.first_run/run_count`);
the ui label renders one text command per run (`optics_ui_label_opts.justify`),
so a justified paragraph draws from the same model as a plain one. The last
line of a paragraph, any truncated line, and any RTL/mixed line stay
start-aligned (RTL run ordering is a later gate). Verification:
`tests/text/unit/test_text_paragraph.c` (85 checks, including the run query
and last-line rule) and `tests/ui/test_label_justify.c` (12 checks, one command
per run inside the measure). The pair table is now exercised by a conformance
test that walks all 400 ordered class pairs against an independent expression
of the ADR's ordered rules (`test_uax14.c`, 877 checks), so a rule reorder or a
dropped class fails as a named pair.

---

## Consequences

### Positive

- One line-breaking authority with a Unicode version a reader can check.
- Correct RTL paragraphs and editable multi-line RTL for the first time.
- CJK/Thai/long-word text stops overflowing or clipping.
- The three ui copies of line layout collapse into one call.

### Negative & Trade-offs

- UAX#14 is a large table with a maintenance tail (Unicode updates). Pinning
  the version and testing every claimed class pair is the containment.
- The paragraph cache is another high-water allocation class in `text`; it is
  bounded by the same policy and released by `optics_text_compact`.
- Justification without hyphenation produces visibly wide spaces in narrow
  columns; this is documented rather than hidden.

---

## Rejected Alternatives & Negative Knowledge

### 1. Keep wrapping in ui and add Unicode rules there

- **Why considered**: no public text API change; ui already owns layout.
- **Why rejected**: break opportunities need shaping/metrics per cluster and
  per-line bidi levels — both text internals. Duplicating them in ui is how the
  three current copies happened. It would also make the Rust bindings unable to
  lay out a paragraph without a ui context.

### 2. Link a third-party line breaker (ICU, libunibreak)

- **Why considered**: correct and maintained.
- **Why rejected (negative knowledge)**: it adds a heavyweight dependency to a
  library whose point is owning its text pipeline, and libunibreak's table is
  precisely what §2 specifies. If the maintenance tail ever outweighs the
  table, this ADR is the place to revisit it — not a widget.

### 3. Return heap-allocated line arrays

- **Why considered**: simplest API.
- **Why rejected**: it would allocate inside the measured zero-allocation
  window on the first frame of every new string/width pair and hand ownership
  lifetimes to callers for data that is a pure function of the cache key.

### 4. Implement per-line bidi by splitting the string at break points and
shaping each line as an independent paragraph

- **Why considered**: reuses the existing single-line path unchanged.
- **Why rejected**: it changes bidi resolution (paragraph-level embedding
  context is lost at every soft break) and re-runs itemisation per line. The
  level slice must be reordered, not re-derived.

---

## Links

- Related ADRs: [ADR-0016](0016-pure-rhi-and-draw-primitives.md),
  [ADR-0105](0105-lens-flow-wrap-and-stack-layout-and-surface-tokens.md),
  [ADR-0179](0179-multi-page-atlas-coherence-and-five-tier-font-weights.md),
  [ADR-0180](0180-ui-compositional-expressiveness-insets-edges-ellipsis-shadow.md),
  [ADR-0185](0185-text-containment-and-text-edit-viewport.md)
- External: UAX#14 (Unicode Line Breaking Algorithm), UAX#9 (Bidi), UAX#29
  (grapheme clusters)
- Implementation (planned): `libs/text/src/uax14.c`,
  `libs/text/src/paragraph.c`, `libs/ui/src/widgets/label.c`,
  `libs/ui/src/widgets/textedit.c`, `tests/text/unit/` `tests/ui/`
