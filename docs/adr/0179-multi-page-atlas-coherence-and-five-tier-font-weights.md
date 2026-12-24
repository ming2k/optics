---
id: ADR-0179
title: "Multi-Page Glyph Atlas Coherence, Five-Tier CSS Font Weights, and Safe Rust Recording APIs"
status: accepted
date: 2026-11-29
scope: [text, gfx, rust]
amends: [ADR-0015, ADR-0054, ADR-0090]
superseded_by: null
negative_knowledge: true
---

# ADR-0179: Multi-Page Glyph Atlas Coherence, Five-Tier CSS Font Weights, and Safe Rust Recording APIs

- Status: Accepted
- Date: 2026-11-29
- Deciders: Optics Architecture Working Group
- Consulted: Text engine (`text`), Rendering foundation (`gfx`), Rust bindings
- Informed: Core Engineering
- Amends: [ADR-0015](0015-text-layering.md), [ADR-0054](0054-font-discovery-platform-layer.md), [ADR-0090](0090-display-list-resource-ownership.md)

---

## Context and Problem Statement

Auditing `libs/text` and the Rust safe wrappers (`crates/optics-gfx`, `crates/optics-text`, `crates/optics-ui`) under heavy CJK editing and modern desktop UI typography uncovered three issues:

1. **Multi-page atlas staging corruption and unzeroed gutters**: `libs/text/src/atlas.c` shares one CPU staging buffer (`t->atlas_pixels`) across up to `TXT_ATLAS_MAX_PAGES` GPU textures. When page `N` filled, `atlas_advance_page()` opened page `N+1` without first flushing page `N`'s pending dirty box, allowing subsequent blits at `(0, 0)` on page `N+1` to overwrite page `N`'s unflushed texels. In addition, `blit_glyph` copied only `gw × gh` without zeroing the 1 px `ATLAS_PAD` right/bottom gutter, leaving stale texels in gutters on auxiliary pages and after `atlas_clear()`.
2. **Two-weight typography collapse**: `TXT_STYLE_SLOTS` was fixed to 4 (Regular `<=500` vs Bold `>500`, × italic), collapsing CSS Light (300), Medium (500), and SemiBold (600) into either 400 or 700 even though the platform font discovery backends (Fontconfig, DirectWrite, CoreText) already resolve fine-grained CSS weights and variable-font named instances.
3. **Missing safe Rust recording & input read APIs**: Rust consumers recording display lists had to drop into `unsafe` `-sys` FFI for `optics_gfx_encoder_draw_geometry`, `optics_text_record`, and reading `optics_ui_input` snapshots.

---

## Decision Drivers

1. **Zero visual corruption** across multi-page atlas transitions and O(1) atlas clears without adding 16 MiB full-buffer memsets.
2. **Authentic typographic hierarchy** (Light / Regular / Medium / SemiBold / Bold + Italic) with zero startup cost for unused tiers.
3. **Zero unnecessary `unsafe` FFI** in Rust application code using `optics-gfx`, `optics-text`, and `optics-ui`.

---

## Architectural Decisions

### 1. Flush-Before-Advance & O(glyph) Gutter Clearing in `libs/text/src/atlas.c`
- `atlas_advance_page()` unconditionally calls `txt_atlas_flush(t)` before opening the new GPU atlas page, guaranteeing every pending dirty rect on the outgoing page reaches the GPU before `t->atlas_pixels` is reused from `(0, 0)`.
- `blit_glyph()` clears the 1 px right column and 1 px bottom row of each rasterized glyph inside its allocated `(gw + ATLAS_PAD) × (gh + ATLAS_PAD)` cell and expands the dirty box to include that gutter.

### 2. Five-Tier CSS Weight Matrix (`TXT_STYLE_SLOTS = 10`)
- Expand `TXT_STYLE_SLOTS` from 4 to 10 (5 CSS weight tiers × 2 italic):
  - Tier 0: Regular (`400`, default for `<= 0` or `350..450`) — kept at index 0 so slot 0 remains the eager baseline in `txt_engine_init`.
  - Tier 1: Light (`300`, `< 350`).
  - Tier 2: Medium (`500`, `450..550`).
  - Tier 3: SemiBold (`600`, `550..650`).
  - Tier 4: Bold (`700`, `>= 650`).
- Slots 1..9 remain lazily initialized on first use with their canonical tier weight, preserving startup time and memory footprint.
- Verified by `test_five_weight_tiers` in `tests/text/unit/test_text_layout_contracts.c`.

### 3. Safe Rust Surface Parity
- `optics_gfx::Encoder`: add safe `fill_rect`, `stroke_rect`, `fill_rrect`, and `stroke_rrect`.
- `optics_text::Text`: add safe `record` and `record_outlined`.
- `optics_ui::Input`: add safe read-only accessors (`cursor`, `display_size`, `dt`, `mods`, `scroll`, `scroll_pixels`, `mouse_down`, `mouse_pressed`, `mouse_released`, `text`, `preedit`, `pressed_keys`).

---

## Consequences

### Positive
- Eliminates subtle glyph corruption when CJK working sets span multiple atlas pages or survive an atlas clear.
- Desktop UIs can distinguish Light, Regular, Medium, SemiBold, and Bold typography cleanly using installed system or variable fonts.
- Application crates like Terse can eliminate manual `unsafe sys::*` glue for display-list drawing, text recording, and input reading.

### Negative & Trade-offs
- Increasing `TXT_STYLE_SLOTS` from 4 to 10 increases `optics_text_ctx.slots` array metadata by ~2.5× (~1 KiB per context); faces are loaded lazily so RSS only grows for weight tiers actually rendered.

---

## Rejected Alternatives & Negative Knowledge

### 1. Allocate one 16 MiB CPU staging buffer per atlas page
- **Why considered**: Completely isolates each page's CPU pixels.
- **Why rejected**: Multiplies idle CPU RSS by `TXT_ATLAS_MAX_PAGES` (64 MiB per text context) for a page transition that happens at most 3 times per clear cycle. Flushing the outgoing page before switching keeps CPU memory fixed at 16 MiB with zero corruption.

### 2. Full `memset(atlas_pixels, 0, 16 MiB)` on every `atlas_clear` / `atlas_advance_page`
- **Why considered**: Trivially guarantees clean gutters everywhere.
- **Why rejected**: Defeats the O(1) clear guarantee documented in `atlas.c` by adding a multi-millisecond memory write stall right on the render path. Per-glyph 1 px right/bottom clearing is O(glyph) and covers both page advance and clear uniformly.

---

## Links

- Related ADRs: [ADR-0015](0015-text-layering.md), [ADR-0054](0054-font-discovery-platform-layer.md), [ADR-0090](0090-display-list-resource-ownership.md)
- ADR Index: [ADR Index](index.md)
