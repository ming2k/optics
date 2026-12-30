---
id: ADR-0229
title: "Unified single-tree tooltips, placement physics, and presented-state damage"
status: accepted
date: 2026-12-29
scope: [ui, optics-ui]
amends: [ADR-0060, ADR-0068, ADR-0149]
superseded_by: null
negative_knowledge: true
---

# 0229. Unified single-tree tooltips, placement physics, and presented-state damage

- Status: Accepted
- Date: 2026-12-29
- Decider: Project maintainer
- Decision record: On 2026-12-29 the maintainer directed fixing clipped edge
  tooltips fundamentally from first principles, retiring the out-of-tree
  tooltip side-channel and completing single-tree tooltip placement across
  `ui` and `optics-ui`.

## Context and problem statement

[ADR-0060](0060-lens-single-tree-placement-and-z-bands.md) replaced parallel
overlay roots with one placement tree and declared `OPTICS_UI_BAND_TOOLTIP`,
`OPTICS_UI_PLACE_TOOLTIP`, and `OPTICS_UI_PLACE_BACKDROP`. Three structural
gaps remained:

1. **Out-of-tree `box.tooltip` side-channel**: `optics_ui_box.tooltip` never
   migrated into the placement tree. Instead, `tree.c` hardcoded
   `{anchor.x, anchor.y + anchor.h + 4, tm.width + 8, tm.height + 8}` with no
   viewport boundary checks, no auto-flip above bottom edges, no horizontal
   clamping, no line wrapping for long strings, no rounded corners, and no
   drop shadow. `replay.c` painted it after `OPTICS_UI_BAND_NOTIFY` and fade
   ghosts (violating band order), while `damage.c` and `snapshot.c` carried a
   duplicate `optics_ui_tooltip_visual` diffing and snapshotting path.
2. **Unimplemented placement modes**: `optics_ui__resolve_abs_rect` in
   `libs/ui/src/layout/solve.c` left both `OPTICS_UI_PLACE_TOOLTIP` and
   `OPTICS_UI_PLACE_BACKDROP` unhandled, falling through to `EXACT` placement
   (overlapping the anchor at its top-left instead of flipping/clamping, or
   leaving a zero-sized backdrop).
3. **Hit-testing on tooltip surfaces**: Only `OPTICS_UI_BAND_BACKDROP` defaulted
   to hit-transparent. A non-interactive tooltip in `OPTICS_UI_BAND_TOOLTIP`
   would occlude underlying controls and cause hover-flicker loops whenever a
   tight viewport clamped a tooltip over its own anchor.

## Decision

Amend [ADR-0060](0060-lens-single-tree-placement-and-z-bands.md) (items 3–5),
[ADR-0068](0068-lens-frame-scoped-node-stamped-opacity.md) (removing the
separate tooltip opacity stamp), and
[ADR-0149](0149-damage-scoped-windowed-frames.md) (item 8, removing bespoke
tooltip damage):

1. **Single-tree tooltip realization (`libs/ui/src/layout/tree.c`, `core/frame.c`)**:
   - Delete the out-of-tree `optics_ui_tooltip_visual`, `current_tooltip`,
     `presented_tooltip`, `snapshot->tooltip`, bespoke `damage.c` tooltip
     tracking, and bespoke `replay.c` tooltip encoder.
   - During build, `optics_ui__node_box` records only lightweight frame-scoped
     hover intent (`active`, arena-copied `text`, `anchor_node`, fallback
     `anchor_rect`, `opacity`, scoped frame clip, `text_family`) when
     `box->tooltip` is non-empty. Empty strings do not arm a tooltip.
   - `box->tooltip` also populates `n->semantics.description` when unset so
     assistive technology receives control hints without pointer hover
     ([ADR-0035](0035-lens-accessibility-tree.md)).
   - At `optics_ui_end` (after closing caller containers and before reaping and
     layout), `optics_ui__tooltip_emit` realizes the active tooltip once as a
     standard `optics_ui_place_begin` container holding one wrapping
     `optics_ui_label` (`max_width` capped at 320 logical px and constrained by
     the active placement width), styled with the theme's elevated surface,
     corner radius, hairline border, and scaled `shadow_overlay`. Both nodes
     are decorative (`OPTICS_UI_ROLE_NONE`) and `pinned` in `ui->store` so
     hover/unhover sweeps preserve the zero-allocation steady-state contract
     ([`[INV-ARCH-ARENA]`](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/docs/dev/standards/architecture.md#steady-state-ui-allocation)).
   - The realized tooltip sits in `OPTICS_UI_BAND_TOOLTIP` (above `MODAL`,
     below `NOTIFY`). If its anchor itself belongs to a band above
     `OPTICS_UI_BAND_TOOLTIP` (such as `OPTICS_UI_BAND_NOTIFY` for toasts or
     DevTools), it promotes to that band so it paints above its owner while
     staying hit-transparent.
   - When the tooltip was armed inside an `optics_ui_clip_begin` scope
     ([ADR-0167](0167-scoped-frame-clip-follows-placed-overlays.md)), that
     clip becomes both the node's frame clip and its placement `bounds`.

2. **Placement physics and hit transparency (`solve.c`, `place.c`, `snapshot.c`, `input.c`, `crates/optics-ui`)**:
   - `OPTICS_UI_PLACE_TOOLTIP` resolves against `anchor_node->final_rect` (when
     present, re-arranged after `optics_ui__scroll_clamp` for same-frame
     accuracy) or `place_rect`. It aligns horizontally by `anchor_align`
     (`START`/`CENTER`/`END`), places below with a 6 logical px gap, flips
     above on bottom overflow (or picks the side with more room when neither
     fits completely), and clamps into the placement area with a 6 logical px
     breathing margin that collapses gracefully on narrow areas.
   - `OPTICS_UI_PLACE_BACKDROP` resolves to the full placement area (`bounds`
     intersected with display, or full display).
   - `OPTICS_UI_BAND_TOOLTIP` and `OPTICS_UI_PLACE_TOOLTIP` nodes are
     hit-transparent by default (`!interactive`), matching
     `OPTICS_UI_BAND_BACKDROP` via one shared predicate
     `optics_ui__place_hit_transparent`. Setting `interactive = true` opts a
     rich hover-card into occlusion and input.
   - Rust `optics-ui` adds `PlaceOpts::tooltip(rect)` (`Band::Tooltip`,
     `PlaceMode::Tooltip`, `Align::Center`, non-transient, non-interactive).

3. **Presented-state damage baseline (`damage.c`, `snapshot.c`, `node.h`)**:
   - Store each presented node's visual baseline (`incarnation`, `cmd_hash`,
     `child_hash`, `opacity`, `hover_t`, `active_t`) in `snapshot_node` and
     copy it onto live nodes at `optics_ui_snapshot_activate`.
   - Separate `self_changed` / `subtree_changed` (comparison against the last
     activated snapshot) from `cache_dirty` (comparison against the last built
     frame for `visual_revision` / `cached_dl` invalidation). Leaving nodes
     snapshot their vacated `prev_paint_rect` during `optics_ui_end`, and
     activation clears `has_render_rect` on leaving nodes absent from the
     presented snapshot. Tooltips and ordinary widgets alike therefore preserve
     damage across skipped frames and return cleanly to zero damage when a
     skipped mutation reverts to what is already on screen.

## Alternatives and evidence

- **Patching `optics_ui__tooltip_arm` in place while keeping `ui->tooltip` out of tree**:
  Rejected. It would keep a duplicate placement solver, duplicate surface and
  shadow painter, duplicate damage/snapshot code, broken z-band ordering above
  `BAND_NOTIFY`, and an unimplemented `OPTICS_UI_PLACE_TOOLTIP` mode.
- **Allocating and reaping tooltip nodes per hover without pinning**:
  Rejected. Moving the pointer onto and off a widget with `box.tooltip` would
  allocate and free persistent store nodes and cached display lists inside
  `optics_ui_begin..end`, violating `[INV-ARCH-ARENA]` verified by
  `libs/ui/tests/test_zero_alloc.c`.
- **Adding a built-in hover dwell timer in `liboptics_ui`**:
  Rejected. Policy timing belongs to the host; built-in tooltips remain
  immediate and deterministic on hover, letting stationary windows idle without
  background dwell ticks.

## Consequences

- Edge, corner, and long-URL tooltips automatically flip, wrap, and clamp
  inside the window with consistent theme styling (rounded corners, hairline
  border, elevation shadow, opacity, and clip-scope inheritance), without
  changing the public C ABI.
- Tooltips flow through the single placement tree, band order, paint-bounds
  predictor, and regional damage walk with zero special-case replay or snapshot
  plumbing.
- Verified by [the tooltip tests](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/libs/ui/tests/widgets/test_tooltip.c),
  [the placement tests](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/libs/ui/tests/layout/test_place.c),
  [the band tests](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/libs/ui/tests/layout/test_place_bands.c),
  [the repaint tests](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/libs/ui/tests/render/test_repaint.c),
  [the zero-allocation test](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/libs/ui/tests/test_zero_alloc.c), and
  [the Rust `optics-ui` smoke tests](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/crates/optics-ui/tests/smoke.rs).

## References

- [ADR-0060: Lens single-tree placement and z bands](0060-lens-single-tree-placement-and-z-bands.md)
- [ADR-0068: Frame-scoped, node-stamped opacity for lens](0068-lens-frame-scoped-node-stamped-opacity.md)
- [ADR-0149: Damage-scoped frames on a windowed surface](0149-damage-scoped-windowed-frames.md)
- [ADR-0167: A scoped frame clip follows placed overlays](0167-scoped-frame-clip-follows-placed-overlays.md)
- [Decision process](../governance.md#decisions)
- [Record format and index generation](../dev/standards/documentation.md#decision-records)
- [ADR index](index.md)
