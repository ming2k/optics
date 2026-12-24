---
id: ADR-0181
title: "First-Class Compositional DisplayList Viewports (`optics_ui_viewport`) — Unified Scene Graph Over Chrome and Custom Surfaces"
status: accepted
date: 2026-11-29
scope: [ui, gfx, rust]
amends: [ADR-0088, ADR-0094, ADR-0143]
superseded_by: null
negative_knowledge: true
---

# ADR-0181: First-Class Compositional DisplayList Viewports (`optics_ui_viewport`) — Unified Scene Graph Over Chrome and Custom Surfaces

- Status: Accepted
- Date: 2026-11-29
- Deciders: Optics Architecture Working Group
- Consulted: UI engine (`ui`), Rendering foundation (`gfx`), Rust bindings
- Informed: Core Engineering
- Amends: [ADR-0088](0088-optics-clean-break-architecture-display-lists-orthogonal-brushes-and-transient-graphs.md), [ADR-0094](0094-lens-scene-snapshots-and-invalidation.md), [ADR-0143](0143-regional-damage-rect-lists-and-paint-bounds-localization.md)

---

## Context and Problem Statement

Applications that combine `optics-ui` application chrome with custom vector/text rendering (document editors, artboards, timelines, code views) previously had only one integration seam: `RecordHost` (`optics_window_run`'s host `record` callback), which composites an opaque background `optics_gfx_display_list` underneath the entire `optics-ui` scene.

That two-track split introduced four architectural flaws:

1. **Fragmented layout coordinates**: The custom surface did not exist in the `optics-ui` layout tree, forcing hosts to hardcode chrome offsets (`EDITOR_X`, `STATUS_BAR_H`) and preventing custom surfaces from participating naturally in `Flex`, `Grid`, `Stack`, or draggable `SplitPane` containers.
2. **Fragmented focus and hit-testing**: Because the surface had no retained UI node, clicking it did not blur focused chrome text inputs and cursor hints had to be arbitrated outside `optics-ui`.
3. **Forced full-screen repaints**: Because `RecordHost`'s display list was opaque to `optics-ui` damage tracking (ADR-0178), every frame with a custom canvas had to paint full extent instead of localizing damage to the changed region.
4. **Manual scale/translate boilerplate**: Hosts had to manually push `scale` and `translate` transforms matching chrome geometry when recording their display list.

---

## Decision Drivers

1. **One unified retained scene graph**: Custom recorded `DisplayList`s should compose inside `optics-ui` with the exact same layout, clipping, focus, z-order, ghost replay, and damage localization guarantees as built-in widgets.
2. **Zero steady-state allocations**: Embedding a `DisplayList` must keep `test_zero_alloc` clean and reuse per-node `cached_dl` when the caller's content `revision` has not changed.
3. **Local logical coordinates**: Hosts record their `DisplayList` in `(0, 0, w, h)` logical space; `optics-ui` handles origin translation, ancestor/viewport clipping, and HiDPI scaling automatically.

---

## Architectural Decisions

### 1. `optics_ui_viewport` Public Widget (`<optics/ui.h>`) & Fluent Descriptor-Backed Rust Builders
- Add `optics_ui_viewport_opts` (with `optics_ui_box` at offset 0) and `optics_ui_viewport(optics_ui *, const optics_ui_viewport_opts *)`.
- Accepts a `const optics_gfx_display_list *list` and a caller-owned `uint64_t revision`, plus optional background, border/border_edges, `optics_ui_cursor_hint`, and `focusable`. The list is always clipped to the solved viewport rect.
- **ui owns the list's lifetime for the frame.** `optics_ui__drawlist_push` retains the list (and, uniformly, any `OPTICS_UI_DRAW_IMAGE` image) into an arena-backed frame reference ledger, released at the next `optics_ui_begin` or at `optics_ui_release`. The caller may release its reference as soon as `optics_ui_viewport` returns: the ledger spans `optics_ui_end` and the `optics_ui_snapshot_create` that compiles the frame, after which the snapshot holds its own nested reference. This is what makes `Frame::viewport` sound in safe Rust, where a `DisplayList` created inside the build closure is dropped before the frame ends.
- Mirror `optics_ui_viewport` and the core `optics_ui_box`-carrying widgets in `crates/optics-ui/src/builders.rs` as self-contained fluent builders (`Frame::viewport`, `Frame::text`, `Frame::action`, `Frame::icon_action`, `Frame::item`, `Frame::field`), eliminating Dear-ImGui-style floating-state boilerplate (`push_id`/`size_next`/`flex`/`push_style`/`response` side-channels) and mapping 1:1 to single C23 descriptors.
- Add `optics_app::Application::builder(config)` so unified-scene applications configure lifecycle hooks (`on_start` / `on_stop`) without referencing `RecordHost`.

### 2. `OPTICS_UI_DRAW_DISPLAY_LIST` Replay, Hashing, and Ghost Safety
- `drawlist.c` hashes `display_list_revision` (falling back to pointer identity only when `revision == 0`; sound because the ledger keeps the address from being reused by another list while the frame's commands live). Identical revision + identical bounds yields `self_changed == false` and zero damage; incrementing `revision` localizes damage strictly to the viewport node's `final_rect`.
- `replay.c` intersects `r` with `command_clip`, saves encoder state, clips, translates to `(r.x, r.y)`, and calls `optics_gfx_encoder_draw_display_list(enc, c->display_list)` — inheriting `compile_visuals`'s HiDPI scale transform and retaining the nested display list on the compiled scene snapshot. The clip equals the command's paint extent, so damage tracking and culling describe exactly the pixels the list can touch.
- `ghost.c` retains/releases `OPTICS_UI_DRAW_DISPLAY_LIST` on ghost snapshot capture/free so leave animations never dangle if the caller drops its display list.
- Verified by `test_viewport_layout_and_localized_damage` in `tests/ui/test_layout.c`, `test_viewport_list_outlives_caller_reference` in `tests/ui/test_compositional_cmds.c` (caller releases mid-frame; ASan-clean), the ledger and identity-hash cases in `tests/ui/test_drawlist_hash.c`, `viewport_display_list_may_drop_inside_the_frame` in `crates/optics-ui/tests/smoke.rs`, and `test_zero_alloc` (a viewport in the measured frame).

---

## Consequences

### Positive
- Custom editor/canvas apps can drop `RecordHost` entirely and run through one unified `optics-ui` scene graph with true regional damage localization.
- Custom surfaces automatically gain `Flex` / `Grid` / `SplitPane` layout, exact clipping under modals/menus, native `optics-ui` focus participation, and automatic hover cursor hints.
- Unchanged viewport revisions incur zero re-recording and zero GPU repaint.

### Negative & Trade-offs
- Because `optics-ui` resolves layout at `optics_ui_end`, a viewport's exact solved `Response.rect` is observed on the following frame (the standard ADR-0029 one-frame layout contract). Callers that resize their recorded content based on `Response.rect` can request one follow-up frame when `recorded_size != solved_size`.

---

## Rejected Alternatives & Negative Knowledge

### 1. Add a callback hook inside `replay.c` (`void (*paint)(optics_gfx_encoder *, rect, void *)`)
- **Why considered**: Allows recording inside `compile_visuals` with the exact same-frame `final_rect`.
- **Why rejected**: Breaks the strict separation between scene declaration (`build`) and pure snapshot compilation (`compile_visuals`), re-introduces mutable app closures during replay, and defeats immutable `DisplayList` caching/reuse across frames.

### 2. Borrow the list until snapshot publication (caller keeps it alive)
- **Why considered**: Mirrors the original image contract ("must outlive snapshot publication") and needs no retain.
- **Why rejected (negative knowledge)**: The commands are compiled by `optics_ui_snapshot_create`, after `optics_ui_end` and outside any scope the caller can see. A safe Rust caller that drops its `DisplayList` at the end of the build closure produced a heap-use-after-free in `optics_gfx_encoder_draw_display_list` (reproduced under ASan). Lifetime has to be owned by ui, not documented to the caller.

### 3. An `unclipped` viewport flag
- **Why considered**: Lets content spill past the viewport (overhanging handles, drop shadows drawn by the host).
- **Why rejected (negative knowledge)**: gfx display lists carry no bounds, so ui cannot know how far unclipped content paints. Culling and damage tracking would describe only the viewport rect while pixels landed outside it, leaving stale trails under partial repaints. Content that must overhang belongs in a larger viewport (or an ABS-placed one), whose rect then is its true extent.

### 4. Keep `RecordHost` and add manual damage rect reporting on `optics_window`
- **Why considered**: Avoids adding a widget to `optics-ui`.
- **Why rejected**: Still leaves layout coordinates, clipping, z-order under overlays, and focus split across two unrelated systems. Composing `DisplayList` inside `optics-ui` solves all four problems with one minimal primitive.

---

## Links

- Related ADRs: [ADR-0088](0088-optics-clean-break-architecture-display-lists-orthogonal-brushes-and-transient-graphs.md), [ADR-0094](0094-lens-scene-snapshots-and-invalidation.md), [ADR-0143](0143-regional-damage-rect-lists-and-paint-bounds-localization.md), [ADR-0178](0178-host-surface-presentation-integrity-and-wayland-fractional-ime.md)
- ADR Index: [ADR Index](index.md)
