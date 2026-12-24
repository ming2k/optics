---
id: ADR-0180
title: "Compositional UI Expressiveness — Per-Edge Insets, Selective Borders, Ellipsis Overflow, and Analytic Drop Shadows"
status: accepted
date: 2026-11-29
scope: [ui, rust]
amends: [ADR-0028, ADR-0104, ADR-0105, ADR-0143, ADR-0175]
superseded_by: null
negative_knowledge: true
---

# ADR-0180: Compositional UI Expressiveness — Per-Edge Insets, Selective Borders, Ellipsis Overflow, and Analytic Drop Shadows

- Status: Accepted
- Date: 2026-11-29
- Deciders: Optics Architecture Working Group
- Consulted: UI engine (`ui`), Rust bindings
- Informed: Core Engineering
- Amends: [ADR-0028](0028-lens-flexbox-layout.md), [ADR-0104](0104-lens-unified-orthogonal-2d-grid-and-1d-flex-layout.md), [ADR-0105](0105-lens-flow-wrap-and-stack-layout-and-surface-tokens.md), [ADR-0143](0143-regional-damage-rect-lists-and-paint-bounds-localization.md), [ADR-0175](0175-per-corner-analytic-squircle-sdf-and-unified-corner-radii.md)

---

## Context and Problem Statement

Building polished desktop application chrome on `optics-ui` exposed four recurring layout and visual bottlenecks that forced ugly workarounds:

1. **Scalar-only container padding (`float pad`)**: Containers could not express horizontal vs. vertical padding (e.g., `14px × 6px` toolbars, pills, and status bars), causing squeezed headers (`height(30)` + `pad(14)` leaving 2 px of content height) or nested spacer hacks.
2. **All-or-nothing container borders**: Containers had only a uniform 4-sided stroke; drawing a 1 px hairline divider on a sidebar's right edge or a status bar's top edge forced hosts to paint lines outside `optics-ui` or inject extra layout separator nodes.
3. **No single-line text truncation (`ellipsis`)**: Long labels and selectable list titles inside fixed-width panels overflowed or clipped abruptly mid-glyph.
4. **No lightweight container elevation shadow**: Menus, dropdowns, modals, and floating cards had no visual elevation cue outside hard borders, even though pure geometric drop shadows are a core 2D UI primitive (distinct from retired branded OS material packs per ADR-0174).

---

## Decision Drivers

1. **Clean break, single representation, enforced by the compiler**: Replace scalar `pad` outright with `optics_ui_insets padding` rather than carrying dual `pad` + `pad_insets` fields (mirroring ADR-0175's `optics_gfx_corner_radii`). The field is renamed, not only retyped, so every stale initializer fails to compile instead of silently changing meaning (see Rejected Alternative 3).
2. **Zero steady-state heap allocations**: Ellipsis truncation and shadow emission must use only the frame arena (`ui->arena`) and pass `test_zero_alloc`.
3. **Exact regional damage tracking**: Shadows extending outside `final_rect` must report their expanded bounds in `optics_ui__cmd_paint_extent` so partial repaints never leave shadow trails.
4. **GPU and CPU backend parity**: Every visual primitive must compile through `optics_gfx_encoder_draw_geometry` with zero extra offscreen passes.

---

## Architectural Decisions

### 1. Per-Edge `optics_ui_insets` (Break-Clean Replacement of `float pad`)
- Introduce `typedef struct optics_ui_insets { float top, right, bottom, left; }` with inline constructors `optics_ui_insets_all`, `optics_ui_insets_xy`, and `optics_ui_insets_trbl`.
- Replace `float pad` with `optics_ui_insets padding` on `optics_ui_layout_opts` and `optics_ui_grid_opts` (and on `place` layouts through `optics_ui_place_opts.layout`). Internally `optics_ui_node.pad` / `optics_ui_ghost_node.pad` become `optics_ui_insets`, sanitized once on entry (negative / non-finite edges → 0).
- Mirror in Rust as `optics_ui::Insets` implementing `From<f32>`, `From<(f32, f32)>`, and `From<[f32; 4]>`. `LayoutOpts::padding`, `.padding(impl Into<Insets>)` and `.padding_xy(h, v)` on `FlexBuilder`, `StackBuilder`, `GridBuilder`, `VStack`, and `HStack` replace `pad` / `.pad()` / `.pad_xy()`; the duplicate `Theme::with_pad`, `Theme::pad`, and `Style::with_pad` aliases are removed so `padding` is the only spelling.

### 2. Selective Border Edges (`optics_ui_edge`)
- Introduce `optics_ui_edge` bitmask (`TOP`, `RIGHT`, `BOTTOM`, `LEFT`, `ALL`; `0` defaults to `ALL` when `border_width > 0`).
- Add `uint32_t border_edges` to `optics_ui_layout_opts`, `optics_ui_grid_opts`, and `optics_ui_draw_cmd`.
- When a proper subset of edges is requested, `replay.c` emits crisp edge rectangles for each enabled side; full-box borders continue using the analytic rounded-rect/squircle stroke path.

### 3. Arena-Backed, Post-Layout Ellipsis Overflow (`optics_ui_text_overflow`)
- Introduce `optics_ui_text_overflow` (`OPTICS_UI_TEXT_OVERFLOW_CLIP`, `OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS`) on `optics_ui_label_opts` and `optics_ui_selectable_opts`, forwarded to skins as `optics_ui_widget_content.overflow` and accepted by `optics_ui_skin_text_opts.overflow` (+ `fit_inset`), so custom skins get the same policy (Rust: `SkinTextOpts`, `TextOverflow::from_raw`).
- Widgets measure and lay out their **full** intrinsic text; a text command flagged ELLIPSIS is registered in an arena-backed fit list. `optics_ui_end` runs `optics_ui__text_fit_resolve` after the solve (beside the scrollbar emission, ADR-0059) and before damage tracking, fitting each run to `final_rect.w - text_fit_inset`. A run a flex parent shrinks is therefore truncated in the very frame that shrinks it, and restored in the frame its box grows back — no frame of lag, no follow-up frame for a demand-driven host to schedule, and no layout feedback loop (measurement never depends on the fitted run).
- `optics_ui__ellipsize_to_arena()` measures against available width via `optics_text_byte_for_x`, steps back to a valid UTF-8 codepoint boundary (then whole codepoints until the shaped prefix fits), trims trailing ASCII whitespace, and appends U+2026 (`…`) in `ui->arena`. The fitted advance is folded into the node's command hash so a re-fit that changes pixels without moving the box still dirties the node. Accessibility semantics retain the full untruncated label.
- End-aligned ellipsized labels anchor to the **solved** trailing edge through an explicit `text_anchor_end` command flag (a zero padding cannot be expressed through the sign of `rel.x`, since `-0.0f < 0` is false).

### 4. Multi-Layer Analytic Drop Shadows (`optics_ui_shadow`)
- Introduce `optics_ui_shadow { float offset_x, offset_y, blur, spread; optics_gfx_color color; }` on `optics_ui_layout_opts` and `optics_ui_grid_opts`, plus `OPTICS_UI_DRAW_SHADOW` on `optics_ui_draw_cmd`.
- `replay.c` renders `OPTICS_UI_DRAW_SHADOW` under the container fill using 6 concentric weighted rounded-rect/squircle layers preserving `corner_radii` and `corner_curvature`.
- `optics_ui__cmd_paint_extent()` expands `OPTICS_UI_DRAW_SHADOW` by `blur + spread + 2.0f` shifted by `(offset_x, offset_y)` so damage tracking and culling always cover the full shadow penumbra.
- Built-in popup menus (`patterns/menu.c`) and Rust `Frame::dropdown` adopt subtle elevation shadows by default.

- Verified by `test_asymmetric_insets_and_edges`, `test_text_overflow_ellipsis` (`tests/ui/test_layout.c`), `tests/ui/test_compositional_cmds.c` (first-frame fit under flex shrink, regrow, end anchoring, icon column, custom skins, shadow/edge command stream and paint extent), `test_zero_alloc` (ellipsis + shadow + edges in the measured frame), and `test_repaint`.

---

## Consequences

### Positive
- Eliminates spacer/canvas hacks for asymmetric padding, single-edge chrome dividers, truncated titles, and elevated overlays.
- Maintains 0 steady-state allocations (`test_zero_alloc` passes) and identical visuals across GPU and CPU backends.
- Rust builder `.padding(12.0)` stays ergonomic via `impl Into<Insets>` while `.padding_xy(14.0, 8.0)` and `.padding([8.0, 12.0, 8.0, 12.0])` unlock full per-edge control.

### Negative & Trade-offs
- Pre-1.0 clean break for C callers initializing `.pad = 8.0f` on `optics_ui_layout_opts` / `optics_ui_grid_opts`: the build fails (`no member named 'pad'`) and they migrate to `.padding = optics_ui_insets_all(8.0f)` (or `{8, 8, 8, 8}` in static initializers). Rust callers rename `.pad(...)` → `.padding(...)`.
- ELLIPSIS is single-line: a wrapping label wraps instead, and a CLIP end-aligned label keeps its build-time placement.
- Concentric multi-layer SDF shadows trade exact mathematical Gaussian convolution for zero-pass cost and GPU/CPU parity; applications needing exact image-domain Gaussian shadows retain `optics_gfx_effect_shadow` in `libs/gfx`.

---

## Rejected Alternatives & Negative Knowledge

### 1. Keep `float pad` alongside a second `optics_ui_insets pad_insets` field
- **Why considered**: Avoids touching existing C initializers.
- **Why rejected**: Creates permanent ambiguity ("which field wins when both are non-zero?") and violates Optics' single-representation rule (ADR-0175). Clean pre-1.0 migration keeps the descriptor minimal and unambiguous.

### 2. Render UI drop shadows via offscreen Gaussian blur passes (`optics_gfx_effect_blur`)
- **Why considered**: True image-domain Gaussian blur.
- **Why rejected**: Requires offscreen render target pooling and command-buffer barrier synchronization per shadow-casting widget, breaks CPU canvas parity, and complicates `optics-ui`'s pure display-list snapshot model. Analytic concentric rrect layers fit directly into `optics_gfx_encoder` with zero render targets.

### 3. Keep the field name `pad` and change only its type
- **Why considered**: Smallest diff; the type change was assumed to break stale code at compile time.
- **Why rejected (negative knowledge)**: C brace elision accepts a scalar for a struct member, so `(optics_ui_layout_opts){.pad = 8.0f}` still compiles — with only `-Wmissing-braces` — and silently means `{.top = 8, .right = 0, .bottom = 0, .left = 0}`. Every downstream caller would lose three sides of padding without an error. Renaming the field turns that into a hard compile error.

### 4. Ellipsize at build time against last frame's rect (`prev_rect.w`)
- **Why considered**: Keeps truncation inside the widget call.
- **Why rejected (negative knowledge)**: Without a fixed or max width the widget does not know its box until layout solves it. Fitting against last frame's rect paints the first frame clipped, lags every resize by a frame, and in a demand-driven host may never settle because nothing schedules the follow-up frame.

---

## Links

- Related ADRs: [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md), [ADR-0175](0175-per-corner-analytic-squircle-sdf-and-unified-corner-radii.md), [ADR-0143](0143-regional-damage-rect-lists-and-paint-bounds-localization.md)
- ADR Index: [ADR Index](index.md)
