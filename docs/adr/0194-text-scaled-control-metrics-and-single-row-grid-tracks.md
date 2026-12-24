---
id: ADR-0194
title: "Text-Scaled Control Metrics and Single-Row Stretched Grid Tracks"
status: accepted
date: 2026-12-01
scope: [ui, examples]
amends: [ADR-0104, ADR-0077]
superseded_by: null
negative_knowledge: true
---

# 0194. Text-Scaled Control Metrics and Single-Row Stretched Grid Tracks

- Status: Accepted
- Date: 2026-12-01
- Deciders: Optics Architecture Working Group
- Consulted: UI engine (`ui`), Showcase examples
- Informed: Core Engineering
- Amends: [ADR-0104](0104-lens-unified-orthogonal-2d-grid-and-1d-flex-layout.md), [ADR-0077](0077-anim-motion-vocabulary-library.md)

---

## Context and Problem Statement

The widget gallery's segmented control (90% / 100% / 115%) rendered as a sunken
track with a dead band on its trailing edge, and the band changed width as the
text scale changed. Two independent defects produced that:

1. **The track stretched, its cells did not.** A parent column with
   `cross = STRETCH` widened the track surface to the sidebar's full width, but
   the child segments were laid out by flex with `flex-basis: auto` (intrinsic
   label width + leftover distribution), so the three segments never filled the
   track and never held equal widths. Nested padding arithmetic
   (`.height = h - 4.0f`, `inner_radius = radius - 2.0f`) duplicated what the
   container already knew, and would desynchronise the moment `border_width`
   became non-zero.
2. **Pattern heights were fixed pixels.** `widgets/button.c` derives its height
   from the *scaled* font (`h = font_size + 2 * padding`), but every
   `libs/ui/src/patterns/` composite overrode that with a literal
   (26 / 28 / 30 / 32 / 34 / 36 / 46). Under `optics_ui_set_text_scale` the
   glyphs grew while the shell containing them did not: the track looked empty
   at 90% and clipped at 115%, and a system accessibility scale of 2.0 would
   draw 28 px glyphs inside a 30 px box.

Both are the same class of violation: a component asserting a number the
engine already owns — either the container's inner box, or the text metric.

---

## Decision Drivers

1. **One authority per measurement.** A container owns its inner box; the font
   metric owns how tall a text-bearing control must be. No pattern may restate
   either as a literal.
2. **Zero visual drift at the authored baseline** (14 px theme font, 1.0× text
   scale): adopting a derived metric must not silently restyle the shipped UI.
3. **Flush fitting is a layout property, not per-control arithmetic.**
   Concentric radii and inset children must follow from the container's box, so
   borders, padding and scale cannot skew them.
4. **Smallest mechanism that works.** No new public API, no per-pattern sizing
   table, no proportional-geometry framework.

---

## Architectural Decisions

### 1. `optics_ui__control_height` — the single control-height metric (`libs/ui/src/internal.h`)

```c
static inline float optics_ui__control_height(const optics_ui *ui, float base_px) {
    const float theme_font = (ui && ui->theme.font_size > 0.0f) ? ui->theme.font_size : 14.0f;
    const float font_px = optics_ui__font_px(ui, theme_font);       /* × text_scale */
    const float scaled = roundf(base_px * (font_px / 14.0f));
    const float floor_px = ceilf(font_px + 8.0f);
    return scaled > floor_px ? scaled : floor_px;
}
```

- `base_px` is the *authored* height at the reference metric (14 px font,
  1.0× scale), so `optics_ui__control_height(ui, 30.0f) == 30.0f` at the
  baseline and the shipped visuals are unchanged.
- The same helper serves a larger **theme** font
  (`theme.font_size = 20` grows every control) and a larger **accessibility**
  scale (`optics_ui_set_text_scale`), because both funnel through
  `optics_ui__font_px`.
- The floor (`font_px + 8`) is the anti-clipping guarantee: a caller-configured
  font can never produce a control shorter than its own glyph box plus vertical
  breathing room. Proportions are preserved where they fit; the floor wins only
  where they would clip.
- A `NULL` context degrades to the 14 px baseline instead of dividing by zero.

Every pattern default routes through it. Only *caller-supplied* heights
(`opts->height`, `opts->row_height`, …) stay literal, because that is the caller
naming a number on purpose:

| Pattern | Authored baseline | Site |
|---------|-------------------|------|
| `segmented` (compact / regular) | 30 / 34 | `patterns/segmented.c` |
| `tab_strip` | 36 | `patterns/tab_strip.c` |
| `combobox` trigger / popup item | 32 / 28 | `patterns/combobox.c` |
| `datagrid` header / row | 32 / 28 | `patterns/datagrid.c` |
| `menu` item | 28 | `patterns/menu.c` |
| `tree_view` row | 26 | `patterns/tree_view.c` |
| `palette` query / command row | 34 / 30 | `patterns/palette.c` |
| `toast` card | 46 | `patterns/toast.c` |

### 2. Single-row stretched grids fill their inner height (`libs/ui/src/layout/grid.c`)

A grid with exactly one row, `cross == OPTICS_UI_STRETCH`, empty
`row_height`, and a non-zero arranged inner height now sizes that row to the
inner height, exactly as a stretched flex child fills the cross axis. Content
height still wins when the grid is content-sized (the arranged rect came from
the measured height), so this is a no-op for self-sizing grids and the intended
fill for a container-sized track.

This is what lets a track control stop writing `child_height = track_height -
2 * padding`: the container states its padding once, and the cell mirrors it.

### 3. `segmented` is an equal-track grid (`libs/ui/src/patterns/segmented.c`)

- The track is a one-row `optics_ui_grid_begin` with
  `columns = item_count`, `col_gap = padding = 2`,
  `align = cross = OPTICS_UI_STRETCH`, and a stable `.box.id = "track_body"`.
- Each segment is a plain `optics_ui_button` with **no** width, height or flex
  of its own; the cell is its box. Equal widths are structural (grid track
  sizing divides the inner width evenly), so `90%`, `100%` and `115%` are the
  same size and the trailing edge is the track's padding edge — in a stretched
  sidebar and in a hug-width row alike.
- Concentric corner radii are derived, not adjusted per item:
  `inner_radius = track_radius - track_pad`. The child states its own padding
  (`OPTICS_UI_STYLE_PADDING`), so the label inset scales with the segment
  without the pattern re-deriving the cell.
- `tab_strip` follows the same rule for its strip: `cross = STRETCH`, tabs carry
  no fixed height, and only the square "new tab" affordance keeps an explicit
  width.

### 4. Pattern geometry is asserted from the live tree, not from copies of tokens

`tests/ui/test_text_scale.c` builds a segmented control at 0.90× / 1.00× /
1.15× / 2.00× text scale, both stretched (parent column with `cross = STRETCH`)
and hugging (row), and asserts from the node tree that:

- the three segments have equal widths (±0.5 px sub-pixel),
- the first and last segments are flush with the track's padding box on both
  axes, with exactly the track gap between neighbours,
- a stretched track fills its parent width, and a hugging track is exactly
  `3 × segment + 2 × gap + 2 × padding` wide (no dead band in either mode),
- the track height grows monotonically with the text scale.

`tests/ui/test_toast.c` likewise reads the toast card rect from the live tree
instead of re-deriving the dock geometry from a duplicated `46 px` constant.
`tests/ui/test_text_scale.c` additionally asserts that the combobox trigger
height equals `optics_ui__control_height(ui, 32.0f)` at 1.0× and 1.6×, so a
re-introduced literal fails immediately.

---

## Consequences

### Positive
- Track-style controls are flush-fitted and equal-width by construction: no
  trailing dead band, and the layout no longer depends on label lengths.
- Every text-bearing pattern grows with `optics_ui_set_text_scale` and with a
  caller-supplied theme font, so accessibility scaling can no longer clip a
  label.
- Padding, gap and border arithmetic live in exactly one place (the container),
  so a non-zero `theme.border_width` cannot skew concentric radii or insets.
- No public API change; the shipped visuals at the 14 px / 1.0× baseline are
  byte-identical.

### Negative & Trade-offs
- Control heights are rounded to whole pixels (`roundf`), which is invisible at
  1× and intended above it: fractional heights produce half-pixel seams between
  neighbours in the same track.
- The floor can make very large accessibility scales taller than a pure ratio
  would (`2.0×` of a 30 px control is 60 px, above the 36 px floor) — the floor
  only binds for short baselines, which is precisely where clipping occurred.

---

## Rejected Alternatives & Negative Knowledge

### 1. Per-pattern proportional layout (scale every padding, gap and radius by `text_scale`)

- **Why considered**: One uniform rule would need no per-token decision.
- **Why rejected**: It would restyle every shipped surface at 1.15× — gaps,
  borders and corner radii would grow with the font and the design language's
  spacing ramp (ADR-0105) would stop being a ramp. Only text-derived metrics
  scale; pure-px geometry stays put, which is the contract already documented on
  `optics_ui__font_px`.

### 2. `flex: 1 1 0` on the segments instead of a grid track

- **Why considered**: A one-line fix in the existing row.
- **Why rejected**: It fixes the width split and leaves the height, radii and
  insets hand-computed (`h - 4.0f`, `radius - 2.0f`). Those are the numbers that
  break under a border or a different base height, and the same defect would
  reappear in `tab_strip` and every future track control.

### 3. Expose `optics_ui_control_height` as public API

- **Why considered**: Applications building custom composites want the same
  number.
- **Why rejected**: It would freeze one derivation rule into the ABI while the
  design system still evolves. Applications already compose `optics_ui__font_px`
  implicitly by using the provided widgets; a public sizing policy needs a
  design-system story (ADR-0165 descriptor discipline), not a leaked helper.

### 4. Give `optics_ui_grid_opts` a `fill_height` flag

- **Why considered**: Explicit opt-in for the single-row fill.
- **Why rejected**: It duplicates the meaning of `cross`, and a grid whose
  `cross` is `STRETCH` already promises to fill its container. A flag would let
  the two disagree.

---

## Links

- Related ADRs: [ADR-0104](0104-lens-unified-orthogonal-2d-grid-and-1d-flex-layout.md), [ADR-0105](0105-lens-flow-wrap-and-stack-layout-and-surface-tokens.md), [ADR-0077](0077-anim-motion-vocabulary-library.md), [ADR-0175](0175-per-corner-analytic-squircle-sdf-and-unified-corner-radii.md)
- ADR Index: [ADR Index](index.md)
