---
id: ADR-0196
title: "A field is one widget, and a theme is a literal palette"
status: accepted
date: 2026-12-04
scope: [ui, tests, docs]
amends: [ADR-0105, ADR-0058, ADR-0061, ADR-0185]
superseded_by: null
negative_knowledge: true
---

# ADR-0196: A field is one widget, and a theme is a literal palette

- Status: Accepted
- Date: 2026-12-04
- Deciders: Optics Architecture Working Group
- Consulted: `libs/ui` (theme normalisation, style resolver, textedit widget and
  skin, checkbox skin), `crates/optics-ui` (builder surface)
- Informed: Core Engineering
- Amends: [ADR-0105](0105-lens-flow-wrap-and-stack-layout-and-surface-tokens.md) (surface tokens),
  [ADR-0058](0058-lens-widget-state-and-instance-styles.md) / [ADR-0061](0061-lens-style-cascade-mechanism-neutral-flavor.md) (style cascade),
  [ADR-0185](0185-text-containment-and-text-edit-viewport.md) (`edit_inset` becomes four-sided)
- Related: [ADR-0185](0185-text-containment-and-text-edit-viewport.md), [ADR-0192](0192-one-widget-paradigm-declarative-boundary.md)

---

## Context and Problem Statement

An application shipped a search field that looked broken: a near-black
rectangle inside a pill, its corners not concentric, its focus ring on the
wrong rectangle. Nothing in that application was "wrong" in isolation — it had
done the only thing the library allowed:

```c
/* the app's composition */
row(bg = surface_sunken, radius = PILL, padding = 12) {
    icon(magnifier);
    textedit(box.style = { bg ← transparent },   /* "don't paint a fill" */
             radius ← transparent-ish,           /* "don't be a rounded box" */);
}
```

Three framework defects turned that composition into a bug that no amount of
care in the application layer could fix:

1. **"Transparent" was not expressible in a theme.** `optics_ui_set_theme` ran
   `theme_normalize`, which treated any zero colour as "unset" and substituted
   another token:

   ```c
   if (!t->color_surface_sunken)
       t->color_surface_sunken = t->color_hover ? t->color_hover : t->color_bg;
   ```

   The application asked for an unfilled field and silently got one filled with
   the *page* colour. The value it passed was not wrong; it was unrepresentable.
   The same heuristic also rewrote `color_surface`, `color_surface_elevated`,
   the slider colours and the status tones.

2. **A widget could not decline its own fill.** The textedit skin chose its
   surface with `border_width > 0 ? rs->bg : theme.color_surface_sunken`, so the
   `bg` atom was only consulted when a border happened to exist. The style
   cascade documented `bg` as "resting surface", full stop (ADR-0061) — the skin
   disagreed.

3. **Composing chrome by imitation had no geometry.** The concentric inset that
   keeps text off a rounded corner was guessed as `radius * 0.8`, so a pill
   radius (999) pushed the text — and the caret, and the click target — most of
   a screen to the right, where the clip erased them. And a field could not
   carry a leading glyph at all, which is the only reason the application had
   split one control into a container plus a field in the first place.

The root cause is a missing capability, not a bug in the caller: **the library
had no way to say "this control owns no surface" and no way to say "this field
has a magnifier".** Applications routed around both gaps by assembling widgets
that each painted part of one control, and the seams showed.

---

## Decision Drivers

1. **A control is one widget.** If an application must compose two widgets to
   get one control, every future capability has to be composed twice and the
   seams become the design. ADR-0192's declarative-boundary rule already says
   composition belongs to the bindings; the C widget must be complete enough
   that composition is not needed for chrome.
2. **One rule per concept.** "Is there a fill?" is answered by the presence of a
   style atom, not by a border width, a token's magnitude or a heuristic.
3. **Nothing guesses at a caller's colour.** A palette is data. A zero is a
   value, not a hole.
4. **Forward compatibility belongs to the ABI.** The theme struct is size-tagged;
   that is the mechanism for "tokens this caller cannot know about".
5. **Geometry is derived, not estimated.** An inset that exists to clear a
   corner arc must be computed from the arc.

---

## Decision

### 1. A theme is a literal palette

`optics_ui_set_theme` copies the caller's bytes verbatim. Every colour is taken
literally, including alpha 0 — `color_surface_sunken = transparent` means a
transparent well. The size guard keeps forward compatibility: a token the
caller's struct is too old to reach keeps the library default (ADR-0032), so no
colour heuristic is needed to tell "0" from "transparent".

`theme_normalize` now only fills **geometry** tokens, where 0 has no meaning as
a size (font sizes, weights, scrollbar and slider metrics).

Consequences for callers: start from `optics_ui_theme_default()` / `_dark()` /
`_classic()` and change what you mean. Merging an incomplete theme was never a
feature; it is no longer emulated. A caller that zeroes a token now *gets* zero
— visibly, immediately — which is the point: an obvious consequence instead of a
silent substitution.

### 2. A widget's fill is its `bg` atom or its well, never a guess

Every well-shaped control (`textedit`, `checkbox`, `radio`) resolves its resting
surface as:

| `OPTICS_UI_STYLE_BG` on the widget | resting surface |
| --- | --- |
| set | `resolved.bg`, verbatim, **including alpha 0 = no surface** |
| unset | `theme.color_surface_sunken` (the well) |

Hover is a **wash composited over** the resting surface, not a replacement for
it: `bg_hover` is an overlay token, so painting it as the fill deleted the well
and floated the field on the page colour. The resolver also stops deriving
hover/pressed from a transparent base — a widget that paints no surface has
nothing to lift.

### 3. A text field carries its own adornment

`optics_ui_textedit_opts.leading_icon` / `.leading_icon_size` place a glyph
inside the field's own chrome. The widget — not the caller — reserves the glyph
box plus `gap` out of the text viewport, so caret geometry, selection rects,
scroll (`scroll_follow`), hit-testing and IME reporting all start after it. The
skin draws the glyph in the quiet ink (`resolved.disabled`, the token the
placeholder already uses) and the widget publishes `content.icon_origin` so no
skin re-derives the inset.

`content.edit_inset` therefore becomes **four-sided** (ADR-0185 previously
carried a symmetric point): with an adornment the left inset is wider than the
right, and a symmetric clip would cut `glyph + gap` off the right edge — the
exact strip `scroll_follow` believes is visible, so the caret would slide into a
region the clip removes. A viewport and its clip must be the same rectangle.

### 4. The concentric inset is computed from the arc

With radius `r` (clamped to half the box height, because a larger radius *is*
the half-height — that is what a pill is) and a text band `pad_v` from the box
edge, the arc has come in by

```
inset = r - sqrt(r² - (r - pad_v)²)      when r > pad_v,   else 0
```

This replaces `r * 0.8`, which sent a pill's text 799 px to the right.

---

## Rejected alternatives

- **A `fields` mask on `optics_ui_theme`.** It would distinguish "unset" from
  "transparent", but the struct's size tag already distinguishes "cannot know"
  from "was given", so the mask adds a second, redundant compatibility
  mechanism and ~40 more bits for callers to get wrong. Rejected on Occam.
- **A `search` / `bare` / `filled` widget variant enum.** Three widgets in a
  trench coat: each would still need the adornment, the inset and the surface
  rules. The parts are orthogonal; the atoms compose them.
- **Keeping `border_width` as the fill switch and documenting it.** It reverses
  cause and effect (a border is a stroke decision, not a surface decision) and
  leaves `bg` meaningless in the one place callers reach for it.
- **Composing the adornment in the application** with a stack over the field.
  The text would run under the glyph, because only the widget can move its own
  text origin.
- **A `color_field` theme token distinct from `color_surface_sunken`.** One more
  token to keep in sync for no new expressive power: the well already means
  "control interior" (ADR-0105).

## Consequences

### Positive

- An application composes a search field as **one** call:
  `field(id, buf).height(40).radius(PILL).leading(icon)` — and its focus ring,
  hover, radius and text inset are correct by construction.
- `transparent` means transparent, in themes and in style atoms. The failure
  mode "I asked for no fill and got a filled box in a colour I never chose" is
  gone.
- Focus ring, caret, selection and glyph are concentric by geometry, not by
  luck.

### Negative / costs

- **Source and ABI break.** `optics_ui_textedit_opts` and
  `optics_ui_widget_content` grow (fields appended); a binary built against the
  previous header must be recompiled. Pre-1.0 policy allows this, and the SONAME
  carries the full version so a mismatch fails to load rather than reading a
  different layout.
- A caller that relied on the tone-inheritance heuristic (`color_success = 0`
  meaning "use the accent") now gets transparent. `tests/ui/test_state_style.c`
  pins the new contract. Presets always set these tokens, so only hand-built
  partial themes are affected, and the fix is to copy a preset.
- A theme built by zeroing the struct (rather than from a preset) now renders
  transparent everything — visibly, immediately, instead of being silently
  repainted. That is the intended trade: an obvious consequence over a subtle
  one.

### Neutral

- `resolved.disabled` is documented as the "quiet ink" (placeholder text and
  field adornments), not only as the disabled colour. Wavora-style palettes map
  it to their tertiary text role, which is what it was always used for.
- A **bordered** theme (`optics_ui_theme_classic`) now paints a well *and* a
  stroke on a field instead of choosing between them. That is the conventional
  input look — a filled interior with an outline — and it is what the classic
  presets' own token values already describe; the old `border_width` switch is
  what used to suppress the fill, and suppressing a surface is now the caller's
  explicit `bg` atom.

## Validation

`tests/ui/test_textedit.c` pins the four rules directly:

- `test_explicit_transparent_bg_paints_no_surface` — an alpha-0 `bg` atom
  produces no fill command at all (the node's first command is the clip).
- `test_default_surface_is_the_well_and_hover_washes_over_it` — without the
  atom the field rests on `color_surface_sunken`, and hover emits a wash rect
  *over* it (`[well][wash][clip]`), never instead of it.
- `test_leading_adornment_reserves_the_text_viewport` — the glyph is drawn from
  the widget's origin, square, on the cross axis, before the clip, and both the
  clip inset and the text origin agree with it. The clip is the recorded
  *four-sided* viewport, so the asymmetry it asserts is exactly the adornment
  plus one `gap`: a symmetric clip would eat that strip off the right edge, which
  is the strip caret-following believes is visible.
- `test_pill_radius_keeps_text_inside_the_arc` — a 40 px box with radius 999
  puts the text at the arc's own inset (< 20 px), not at 0.8 × 999.
- `test_well_controls_take_their_bg_atom_literally` (test_skin) — a checkbox's
  resting box is its `bg` atom verbatim (transparent included) or the theme's
  well, with no third rule.

`tests/ui/test_state_style.c` pins theme literalism: a zeroed tone and a
transparent surface survive `set_theme` unchanged, while presets still carry
non-zero tones. `tests/ui/test_skin.c` and the rest of the suite cover the
unchanged paths.
