---
id: ADR-0231
title: "Shared insertion geometry for shaped and styled text"
status: accepted
date: 2026-12-29
scope: [text, ui, optics-text]
amends: []
superseded_by: null
negative_knowledge: true
---

# 0231. Shared insertion geometry for shaped and styled text

- Status: Accepted
- Date: 2026-12-29
- Decider: Project maintainer
- Decision record: On 2026-12-29 the project maintainer accepted shared
  insertion geometry so that painting, hit testing and selection use the
  same shaped layout. The text library owns the geometry, widgets own
  caret presentation and the Rust binding handles grapheme boundaries.

## Context and problem statement

The default shaper advances the pen by a quarter em between CJK and other scripts.
The former hit test summed glyph advances and lost every such gap. For
twelve repetitions of `a题` at 16 px and 2×, converting byte 36 to a
position and back returned byte 48. An opening bracket's negative ink
offset could also place the first stop outside the line. These issues
affect editing, selection and the positioning of justified runs.

## Decision

Keep glyph origins and visual cell boundaries in the same cached layout.
A cell spans the glyphs of one shaping cluster. It carries a half-open
source range and directed edges. Its leading edge supplies the preferred
insertion point, with the final logical cell also supplying the end stop.
Use these cells for native hits, visual movement and selection. A point
equidistant from two distinct stops resolves to the right.

Share automatic space equally at a common insertion boundary. Explicit
spaces retain their own cells. Each context has one spacing policy for
proportional text. It controls tracking between Latin or CJK letter clusters
and the gap between scripts. Apply it after shaping so font kerning and
ligatures survive. Classify actual letters for tracking, since digits and
punctuation can inherit a run's script. For proportional text classify
both bases locally. Otherwise a style break after `题` in `题。a` loses
the gap at `a`, and changing the first fragment of `题123库` changes
which digit adjoins an automatic gap. The default is zero tracking and a
quarter em between scripts. Built-in mono retains the original script-run
advances independently of the policy. Validate the whole policy and advance the generation of both
layout caches once per change. When composing fragments, supply the line
prefix, the paragraph size and the families of the adjacent fragments.
The same query determines fitting, placement and insertion geometry.

The [paragraph engine](0186-paragraph-layout-single-line-breaking-authority.md)
still fits lines and places [styled runs](0204-styled-text-spans.md).
Keep the full gap for painting adjacent left-to-right slices. Share the
gap when resolving their common insertion point, including after
justification. Visually reordered runs need their own directional edges.

The Rust binding segments the source into extended graphemes. It coalesces
fallback clusters within one grapheme and divides ligatures among their
graphemes. A widget controls stroke thickness, clipping and device-pixel
alignment. It keeps the insertion axis for platform input.

At paint time, resolve the actual horizontal origin once per glyph with
the same routine for drawing and ink queries. Use the nearest device
pixel for single-phase CJK glyphs and the nearest available raster phase
for subpixel text. An integer translation preserves both choices, including
at negative half-pixels.

The atlas entry stores the first and one-past-last covered column of the
foreground mask. The ink query combines all glyphs of each adjacent visual
cluster, including marks. It stops at whitespace. On a miss, probe the
same rasteriser without inserting an entry or uploading a texture.
Do not expose atlas memory or change glyph eviction order. The widget can
paint the stroke behind the text when an overhang leaves no clear column.

## Alternatives and evidence

Summing advances misses implicit spacing. Scanning a fixed number of nearby
characters cannot bound the accumulated error. Adding spaces to the source
changes editing and clipboard semantics. A separate shape pass per prefix
loses cluster context. Copying cells into reusable scratch preserves the
actual layout and permits one native lookup per Rust query.

[Native geometry tests](../../libs/text/tests/test_text_caret.c) cover
inverse hits, visual steps, compressed brackets and directional cells.
They compare cold and warm ink queries against actual CPU canvas coverage
and check that queries leave glyph statistics and atlas uploads unchanged.
[Span tests](../../libs/text/tests/test_text_spans.c) check fitting,
justification and cache changes. [Rust tests](../../crates/optics-text/src/caret.rs)
cover ligatures, emoji and disjoint selections.

## Consequences

Applications using insertion positions as glyph origins need to account
for shared gaps. Editors can remove proximity heuristics. The Rust binding
retains scratch up to the longest queried line until compaction. Equal
subdivision approximates a ligature's internal positions. A single preferred
edge at a direction change does not encode two independent caret affinities.

[ADR index](index.md)
