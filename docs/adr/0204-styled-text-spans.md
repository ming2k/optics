---
id: ADR-0204
title: "Styled text spans: one paragraph, many styles, runs in visual order"
status: accepted
date: 2026-12-08
scope: [text, ui, crates/optics-ui, crates/optics-text, tests]
amends: [ADR-0186]
superseded_by: null
negative_knowledge: true
---

# ADR-0204: Styled text spans: one paragraph, many styles, runs in visual order

- Status: Accepted
- Date: 2026-12-08
- Deciders: Optics Architecture Working Group
- Consulted: `libs/text` (paragraph layout, cache, caret mapping, BiDi),
  `libs/ui` (label widget, label skin, replay), `crates/optics-ui`
- Informed: Core Engineering
- Amends: [ADR-0186](0186-paragraph-layout-single-line-breaking-authority.md)
  (lines may carry runs for spans, not only for justification; run-level BiDi
  reordering now exists for spanned lines)
- Related: [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md),
  [ADR-0180](0180-ui-compositional-expressiveness-insets-edges-ellipsis-shadow.md),
  [ADR-0185](0185-text-containment-and-text-edit-viewport.md),
  [ADR-0203](0203-identity-rule-typed-frame-diagnostics-and-binding-parity.md)

---

## Context and Problem Statement

A label had exactly one style. Any text that mixes styles inside a paragraph —
Markdown's `**bold**` and `` `code` ``, a link inside a sentence, a highlighted
search hit, a keyword in an error — could only be approximated by stripping the
markers or by laying out one label per word, which cannot wrap as a paragraph.
The paragraph engine (ADR-0186) is the one line-breaking authority, so the fix
belongs there, not in each application.

---

## Decision Drivers

1. One paragraph, one line breaker: styled text wraps, aligns, justifies and
   ellipsizes like plain text.
2. Bidirectional correctness: a run that straddles a direction change must be
   drawn in visual order.
3. Plain text is unchanged, bit for bit, and stays on the zero-allocation path.
4. Paint is not layout: a colour change must not re-lay out text.
5. No markup parser in the core (ADR-0174): spans are data.

---

## Architectural Decisions

### 1. `optics_text_span` partitions the text

`optics_text_paragraph_opts` gains `spans` / `span_count` and `line_gap`. Span
`i` covers `[spans[i-1].byte_end, spans[i].byte_end)`; the last ends at `len`;
boundaries lie on UTF-8 boundaries (validated: `INVALID_ARGUMENT` otherwise).
A zero field inherits the paragraph style; `italic` ORs with it. Plain text is
one implicit span, so a single code path measures both, and a paragraph without
spans produces exactly the lines it did before (every existing paragraph and
justification test passes untouched).

### 2. Measurement, line breaking and line boxes

- A range's advance is the sum of its parts, each measured in its own span's
  style. Shaping does not cross a style boundary (a ligature or kern across
  bold/regular is not formed), as in every mainstream engine.
- A line box takes the tallest ascent and descent among the spans that draw on
  it, plus `line_gap` split above and below; `line_height > 0` stays absolute.
- An ellipsis continues the style of the text it cuts.

### 3. Runs in visual order, each carrying its span

A line of a spanned paragraph is a sequence of `optics_text_line_run`s: pieces
uniform in span **and** bidi level, ordered visually with UBA rule L2 over the
hard line's FriBidi levels. Each run carries `x` (paragraph-local, including
alignment), `y` (its top below the line top, so mixed sizes share the line's
baseline) and `span` (an index, not a style). Justified spanned lines also cut
at UAX#14 gaps and distribute the leftover width across them; like plain text,
only a left-to-right line is justified.

Runs carry an *index* so that colour — paint — is not part of the layout: the
paragraph cache keys on each span's byte range, size, weight, italic and
family, and a colour change is a cache hit (`tests/text/unit/test_text_spans.c`).

Caret mapping measures each run in its own span's style and finds a byte by
containment (runs are visual, not logical).

### 4. `optics_ui_label` takes spans

`optics_ui_label_opts.spans` (`optics_ui_text_span`: size, weight, colour,
`background`, family, italic) lays the label out through the paragraph engine,
wrapped or not. Each run becomes one slice of the label record, so custom label
skins receive per-slice style (`optics_ui_text_line.{rise, size, weight, color,
background, family, italic}`); the default skin draws a rounded `background`
behind the slice's line box (inline code, highlights). A one-span label is
pixel-identical to the plain label. Spans that do not partition the text are
ignored and the label renders as plain text. Ellipsis on a spanned label is
decided at build time (one line, `OPTICS_TEXT_OVERFLOW_ELLIPSIS`) rather than
fitted after layout.

Rust: `Frame::rich_text(&[TextSpan])` returns the ordinary `LabelBuilder`, so
wrapping, alignment and justification compose unchanged.

---

## Consequences

### Positive

- Markdown-style inline formatting, links-in-text and highlights render as one
  wrapping paragraph, BiDi-correct, with no application-side layout.
- Run-level visual reordering now exists in the engine; extending justification
  to right-to-left lines is a local change to the gate in §3.

### Negative

- A spanned paragraph measures each piece separately: cold layout costs grow
  with the span count. Steady state is cached and allocation-free
  (`tests/ui/test_zero_alloc.c` includes a spanned, wrapped label).
- No kerning or ligatures across a style boundary.

---

## Alternatives Considered

- **A markup string (`"<b>…</b>"`).** Rejected: a parser in the core
  (ADR-0174) and an escaping problem for every caller.
- **Runs carry a resolved style.** Rejected: colour would enter the layout
  cache key, so hover tints and animations would re-lay out text.
- **One label per styled fragment in a wrap row.** Rejected: fragments wrap as
  boxes, not as text — a long bold phrase cannot break mid-phrase, and BiDi
  order across fragments is lost.
- **Shaping across style boundaries.** Rejected for now: it needs font-feature
  segmentation inside HarfBuzz runs; the measurable benefit (cross-boundary
  kerning) does not justify it.

---

## Verification

- Engine: `tests/text/unit/test_text_spans.c` (run partition and inheritance,
  shared baseline across sizes, wrapping across spans, RTL visual order,
  justified spanned lines, per-run caret mapping, cache keyed on layout not
  paint, validation, `line_gap`).
- Label: `tests/ui/test_rich_label.c`, `tests/ui/test_zero_alloc.c`.
- Rust: `rich_text_lays_out_spans` in
  `crates/optics-ui/tests/identity_and_diagnostics.rs`.
