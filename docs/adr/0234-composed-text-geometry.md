---
id: ADR-0234
title: "Resolve IME geometry from the displayed lines"
status: accepted
date: 2026-12-29
scope: [ui, text, optics-ui]
amends: [ADR-0067]
superseded_by: null
negative_knowledge: true
---

# 0234. Resolve IME geometry from the displayed lines

- Status: Accepted
- Date: 2026-12-29
- Decider: Project maintainer
- Decision record: On 2026-12-29 the maintainer approved verifying and
  releasing the composed text fix and updating the Desktop consumer.

## Context and problem statement

In a 15 px proportional field, composing `sdf` after `你好` placed the
platform caret 3.75 logical pixels left of the position after committing
the same bytes. The widget measured the prefix and preedit independently,
while the skin drew the joined string. Wrapping could even move the
insertion point to another line. One underline rectangle per logical range
cannot represent that layout.

## Decision

Keep the host's surrounding text, selection and undo history in committed
UTF-8 coordinates. The widget constructs a frame-local preview by replacing
the selection or inserting at the cursor. Map preedit offsets into this
preview at scalar boundaries. Cancellation discards the preview. Only the
normal edit path commits bytes. Ignore pointer repositioning in the
composing field until the IME commits or cancels. This avoids applying
preview coordinates to the committed buffer. Underline a complete shaping
cell when preedit starts inside a cluster, such as a combining accent
following a committed letter.

Use the [paragraph layout](0186-paragraph-layout-single-line-breaking-authority.md)
of the preview to choose the caret line. Query the [text engine](0231-text-insertion-geometry.md)
with complete lines for the insertion axis and visual intervals. Apply the
[field viewport](0185-text-containment-and-text-edit-viewport.md) once to
the text, marks and caret. The platform receives the logical axis. The
widget snaps only the painted stroke.

Amend [ADR-0067, decision 6](0067-wayland-text-input-depth.md) by replacing
the scalar skin rectangles with a borrowed sequence of node-local marks.
Each mark identifies a base underline or an active clause interval. Emit
base marks first. The skin clips and paints them in order. Composition
can remain active even when a line break yields no visible interval.

## Alternatives and evidence

Adding a quarter em in the application would depend on font and spacing
policy. A boundary spacing query alone cannot account for shaping across
the join, selection replacement or line breaks. Mutating the edit buffer
during composition would expose provisional bytes to undo and the IME.
A single bounding box would underline unrelated text between visual runs.

[Widget tests](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/libs/ui/tests/widgets/test_textedit.c) compare the
platform caret before and after an identical commit and inspect the marks
across hard breaks, soft wraps and scrolling. They also exercise reversed
selection, cancellation and offsets within a scalar. The
[allocation test](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/libs/ui/tests/test_zero_alloc.c) exercises repeated
composition under the frame heap counter.

## Consequences

Custom skins must migrate to the mark sequence. Rebuild native and Rust
consumers together before deployment. The frame arena holds the preview
and at most two marks per preedit byte. If allocation of the preview or
its mark buffer fails, retain the committed layout and report arena overflow.
The normal layout and paint buffers remain subject to the frame arena limit. The existing
text engine owns cluster boundaries and directional affinity. These tests
exercise injected input and platform geometry, leaving native candidate
window placement to platform integration testing.

[ADR index](index.md)
