---
id: ADR-0185
title: "Text containment: runs never paint outside their box, and text edits scroll inside a clipped viewport"
status: accepted
date: 2026-11-30
scope: [ui, tests]
amends: [ADR-0180]
superseded_by: null
negative_knowledge: true
---

# ADR-0185: Text containment: runs never paint outside their box, and text edits scroll inside a clipped viewport

- Status: Accepted
- Date: 2026-11-30
- Deciders: Optics Architecture Working Group
- Consulted: `libs/ui` (replay, damage extents, text-edit widget and skin, tab-strip pattern)
- Informed: Core Engineering
- Amends: [ADR-0180](0180-ui-compositional-expressiveness-insets-edges-ellipsis-shadow.md)
- Related: [ADR-0143](0143-regional-damage-rect-lists-and-paint-bounds-localization.md)

---

## Context and Problem Statement

Three widget families painted text outside the box layout solved for them.
An integrator (a file manager) shipped all three:

1. **Text edits.** `optics_ui_textedit` placed its text at the leading padding
   and its caret at the caret's prefix width, without a bound. When the content
   was wider than the field, the text ran over the neighbouring widgets (an
   inline-rename field in a grid card, a location bar running under the search
   field), the selection highlight followed it, and the caret walked out of the
   field. Nothing clipped the content, and nothing scrolled it. The state had a
   `scroll_y` that no code ever assigned, so multi-line fields did not scroll
   either. Separately, the multi-line line table was allocated for eight lines
   and never grew, so a ninth line wrote past the arena allocation.
2. **Selectables and labels under `OPTICS_UI_TEXT_OVERFLOW_CLIP`.** ADR-0180
   introduced the policy pair `CLIP`/`ELLIPSIS`, but `CLIP` clipped nothing.
   Replay drew the full advance from the run's origin, and the only clips it
   installed were scroll viewports and explicit frame clips. Meanwhile
   `optics_ui__text_bounds`, the damage walk's extent for the same run, clamped
   the run to its box. So an over-long run painted pixels that damage never
   reported, and those pixels went stale on the next regional repaint.
3. **The tab strip.** `optics_ui_tab_strip` capped each tab with `max_width`
   but left the title on the default policy (2), and did not reserve the close
   button's slot. A long title ran through the close button and off the tab.

The common defect: the library had no rule that text stays inside its box.
Each widget was left to get it right, and none did.

---

## Decision Drivers

1. Containment is a library guarantee. A caller sizing a widget correctly must
   not also have to clip it.
2. Replay and damage describe the same pixels (ADR-0143). A painted pixel
   outside the reported extent is a correctness bug, not a cosmetic one.
3. Zero cost for text that fits: no clip state change on the common path.
4. No new public policy knobs where a correct default exists.

---

## Architectural Decisions

### 1. A measured run is cut at its reported extent

In replay, an `OPTICS_UI_DRAW_TEXT` command whose recorded `text_advance`
exceeds the horizontal extent `optics_ui__text_bounds` reports for it is drawn
under a clip to that extent, intersected with the inherited command clip. A
run that fits takes no clip. `OPTICS_UI_TEXT_OVERFLOW_CLIP` therefore means
what it says: an over-long run is cut at the box edge. `ELLIPSIS` still fits the
run after layout (ADR-0180), and the cut applies to it as well if the fitted
run cannot shrink far enough.

The rule is horizontal. Vertical extents are inherited unchanged: single-line
runs are positioned within their box's height by their widgets, and glyph ink
above or below the line box is not a layout overflow.

A run with no recorded advance (`text_advance == 0`, as some custom skins
emit) is not measured, so the rule cannot apply to it. A skin that wants
containment for such runs clips them itself, as the text-edit skin does (§2).

### 2. A text edit scrolls its content inside a clipped viewport

The **viewport** is the solved box inset by the text padding: horizontally
`pad_x` (the concentric inset for rounded fields), and vertically the padding
for multi-line fields or nothing for single-line fields.

- **Scroll state.** `optics_ui_textedit_state` holds `scroll_x` and
  `scroll_y`. While focused, each axis moves by the smallest amount that brings
  the caret inside the viewport, clamped so the viewport never runs past either
  end of the content (`scroll_follow`). The horizontal content extent is the
  display text's width, or the widest line for multi-line. The vertical extent
  is the line stack. While unfocused, both axes rest at 0, so an idle field
  shows the start of its text.
- **One offset for everything.** Text, lines, selection, preedit marks, caret,
  and the platform caret rect reported to the IME are computed in content space
  and shifted into node space by the same `(pad_x - scroll_x, -scroll_y)`.
  Pointer hit-testing adds the same scroll back, against the scroll painted on
  the previous frame.
- **Skin contract.** `optics_ui_widget_content.edit_inset` carries the
  viewport's symmetric inset. The default skin emits
  `CLIP_PUSH {edit_inset.x, edit_inset.y, 0, 0}` around everything that
  scrolls and draws the border after `CLIP_POP`, so the border is never
  clipped. A custom skin that skips the clip gets scrolled content without
  containment; that is its own choice.
- **Line table.** The multi-line table is sized from the text's line count, so
  no line count overflows it.

### 3. Scroll converges on solved geometry in at most one follow-up frame

The viewport width is only known after layout, but the scroll must be decided
at build time, because it positions the commands the skin emits. The widget
resolves it against a **basis**: the fixed width if one is given, otherwise
last frame's solved size. The focused field records that basis in a single
context slot (focus is unique). `optics_ui__text_scroll_resolve` runs after
layout, next to the ellipsis fit. If the solved box differs from the basis by
more than half a pixel, it sets `anim_pending`, so even a host that renders
only on input runs the one frame that converges.

Containment does not depend on this convergence. The clip is resolved against
the solved box in the same frame, so a stale scroll can, for one frame, only
leave the caret short of the viewport edge. It never paints outside the box.

### 4. Tab titles ellipsize before a reserved close slot

`optics_ui_tab_strip` builds each tab's selectable with
`OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS`. A closable tab always reserves the close
slot (button size plus its trailing pad), whether or not the button is
showing. The slot widens the tab's intrinsic size, so `min_tab_width` and
`max_tab_width` still clamp, and it is added to the title's fit inset. The
title never runs under the button and does not re-truncate when hover reveals
it.

---

## Consequences

### Positive

- Overflowing text is contained in every built-in widget, with no caller
  action. The three reported overflows are fixed by a dependency bump alone.
- Replay no longer paints text pixels the damage walk does not report, which
  removes a class of stale-pixel artefacts under regional repaint.
- Text edits behave like platform text fields: the caret is always visible,
  and the field scrolls on typing, on caret movement and during IME composition.
- Multi-line fields scroll vertically, and the eight-line out-of-bounds write
  is gone.

### Negative & Trade-offs

- **Command stream change.** A text edit's default-skin stream gains a
  `CLIP_PUSH`/`CLIP_POP` pair, and its border now follows the content. Tests or
  tools that index a text edit's commands by position must re-index.
- **One-frame scroll latency on resize.** A focused flexed field that changes
  width shows last frame's scroll for one frame. The follow-up frame is always
  scheduled.
- **ABI.** `optics_ui_widget_content` gains `edit_inset`. Pre-1.0 versioning
  already treats every release as ABI-breaking, so the SONAME changes anyway.

---

## Rejected Alternatives & Negative Knowledge

### 1. Keep `CLIP` as "visible" and rename it

- **Why considered**: The smallest diff: document the shipped behaviour as
  `OPTICS_UI_TEXT_OVERFLOW_VISIBLE`.
- **Why rejected**: Overflowing text is never what a caller of a bounded
  widget wants, and it contradicts the damage extent the library already
  reports. Naming the defect does not fix it.

### 2. Post-layout scroll resolution that rewrites the emitted commands

- **Why considered**: It would be exact in the same frame, as the ellipsis fit
  is.
- **Why rejected**: The resolver would have to identify which of the skin's
  commands scroll. That means either a new per-command flag every skin must
  set, or inferring it from the clip bracket, which couples the core to the
  default skin's emission order. It would also need a translated-clip command
  kind, plus a damage walk that tracks it. All of that only removes a
  one-frame scroll lag that containment does not depend on (§3).

### 3. Clip every text run, always

- **Why considered**: It is simpler to state.
- **Why rejected**: It adds a clip-state change to every glyph run on every
  frame, the common case being text that fits. Testing the recorded advance
  against the reported extent costs one comparison.

### 4. Make the tab strip's close-slot reserve a selectable option

- **Why considered**: An explicit `trailing_inset` on
  `optics_ui_selectable_opts` would serve any caller-drawn trailing affordance.
- **Why rejected**: No caller outside the tab strip needs it. The strip lives
  in the same library and adjusts its own node's measure and fit inset. Public
  surface is added when a second caller appears.

---

## Verification

- `tests/ui/test_text_containment.c` renders each case twice on the CPU canvas,
  once with an over-long string and once with it empty. It asserts that every
  changed pixel lies inside the widget's solved box and that some do: a
  selectable under `CLIP`, a text edit at rest, and a text edit focused and
  scrolled to its end. It also asserts the tab-title ellipsis and the close
  slot. Disabling the replay cut or the text-edit skin clip fails the
  corresponding case.
- `tests/ui/test_textedit.c`: the caret follows to the end and clamps at the
  content end; the viewport returns to the origin on caret-home and on blur;
  hit-testing is scroll-aware; a 20-line field lays out every line and keeps
  the caret line visible; a flexed field that changes width requests exactly
  one convergence frame.

---

## Links

- Related Standards: [Architecture](../dev/standards/architecture.md), [Invariants](../governance.md#evidence-and-invariants)
- ADR Index: [ADR Index](index.md)
