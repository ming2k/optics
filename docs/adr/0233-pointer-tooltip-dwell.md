---
id: ADR-0233
title: "Delayed pointer hints and explicit rectangle placement"
status: draft
date: 2026-12-29
scope: [ui, optics-ui, app]
amends: [ADR-0229]
superseded_by: null
negative_knowledge: true
---

# 0233. Delayed pointer hints and explicit rectangle placement

- Status: Draft
- Date: 2026-12-29
- Decider: Pending
- Decision record: Pending

## Context and problem statement

A large account row can span the width of a sidebar. Centering a hint
above the row puts it far from a pointer at its lower corner. Immediate
hints also obscure adjacent rows when the pointer crosses a navigation
list. Application timers duplicate input handling and custom text panels
can lose the accessible description, clipping and damage behavior of the
standard widget.

## Decision

Amend items 1 and 2 of [ADR-0229](0229-unified-single-tree-tooltips-and-placement-physics.md#decision)
for automatic widget hints, revisiting its timing alternative.

- The UI context selects the winning eligible owner once per build. Track
  its store incarnation, elapsed hover time and reveal point. Keep node
  pointers and text frame-local. A change of owner starts a fresh wait.
  Ignore the frame delta on entry since it includes time before hover.
- After 500 ms on that owner, sample the current pointer once. Place the
  hint 12 logical pixels to its right and 18 below it. On vertical overflow
  prefer 18 pixels above the pointer. The existing solver handles margins,
  clipping, wrapping and tight areas. The anchor stays fixed during motion
  within that owner. Geometry changes can still require clamping.
- Leaving, occlusion, pointer button activity, scrolling, keyboard edges
  and touch cancel the wait or visible hint. Continue exposing the widget
  description immediately. Reduced motion affects animation independently.
- Report pending dwell through the existing frame scheduling query.
  Hosts supply elapsed frame time. Waiting alone contributes no damage.
  A settled hint needs no further ticks.
- Explicit `OPTICS_UI_PLACE_TOOLTIP` and Rust `PlaceOpts::tooltip(rect)`
  continue to accept caller-supplied rectangles and lifetimes. Applications
  own persistent status surfaces such as mail link destinations.

## Alternatives and evidence

- A host timer can sleep until a deadline, but would need to track which
  nested widget won, cancel stale callbacks and handle headless clocks.
  Reusing the build cadence costs a bounded number of builds per entry.
  Measure that cost before extending host scheduling with a deadline API.
- Tracking every pointer move keeps the hint close but moves text during
  reading and damages both old and new bounds. A frozen point avoids this.
- A rectangle remains useful for explicit overlays. Changing the generic
  solver to read global pointer state would break those callers.

## Consequences

The default timing and position change for C and Rust widget users.
No public descriptor or ABI changes. Hosts that build only on input must
honor `optics_ui_anim_pending` even when repaint is unnecessary. A host
that supplies no elapsed time cannot advance the delay.

Check [widget behavior](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/libs/ui/tests/widgets/test_tooltip.c),
[damage across skipped frames](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/libs/ui/tests/render/test_repaint.c),
[allocation](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/libs/ui/tests/test_zero_alloc.c) and
[Rust scheduling and placement](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/crates/optics-ui/tests/smoke.rs).

## References

- [Touch modality](0230-touch-modality-scroll-physics-and-android-host-integration.md)
- [Decision process](../governance.md#decisions)
- [Record format and index generation](../dev/standards/documentation.md#decision-records)
- [ADR index](index.md)
