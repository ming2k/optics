---
id: ADR-0208
title: "Runtime Custom Font Family Registration and Extensible `FontFamily` Handles"
status: accepted
date: 2026-12-17
scope: [text, ui, optics-ui-sys, optics-ui]
superseded_by: null
negative_knowledge: false
---

# ADR-0208: Runtime Custom Font Family Registration and Extensible `FontFamily` Handles

- Status: Accepted
- Date: 2026-12-17
- **Scope**: `libs/text`, `libs/ui`, `crates/optics-ui-sys`, `crates/optics-ui`
- **Extends**: [ADR-0033](0033-lens-text-seam.md), [ADR-0179](0179-multi-page-atlas-coherence-and-five-tier-font-weights.md), [ADR-0204](0204-styled-text-spans.md)

## Context

`optics` previously exposed only three fixed system-resolved font family slots (`OPTICS_TEXT_FAMILY_SANS = 1`, `SERIF = 2`, `MONO = 3`). Applications that ship curated offline typefaces (e.g., editorial display serifs, geometric sans, or artistic lyric typography) had no way to register TTF/OTF/TTC assets with the text engine or select them on UI widgets.

Separating mechanism from policy:
- **Framework responsibility (`optics`)**: validating, copying, shaping, caching, and fallback-chaining in-memory font faces, and exposing first-class `font_family` selection across `text`, `ui`, and language bindings.
- **Application responsibility**: selecting, licensing, and bundling offline font files.

## Decision

1. **Extensible Runtime Family Handle Space**:
   - `optics_text_family` and `optics_ui_text_family` remain `uint32_t`-backed enums with built-in slots `0..3` (`DEFAULT`, `SANS`, `SERIF`, `MONO`) and runtime-registered families starting at `OPTICS_TEXT_FAMILY_CUSTOM_BASE = 4` (up to `OPTICS_TEXT_MAX_CUSTOM_FAMILIES = 16`).
   - In `optics-ui-sys`, `optics_ui_text_family` is generated via `.newtype_enum("optics_ui_text_family")` (mirroring `optics_ui_icon_id`) so runtime custom IDs are completely UB-free in Rust.

2. **Synchronous Registration with Engine-Owned Memory & Fallback Chain**:
   - `optics_text_register_font_family(ctx, desc, out_family)` and `optics_ui_register_font_family(ui, desc, out_family)` accept `1..OPTICS_TEXT_MAX_FACES_PER_FAMILY` (up to 32) `font_face_desc` entries (raw TTF/OTF/TTC bytes, face index, optional CSS weight, italic flag) plus a generic `fallback` (`SANS` / `SERIF` / `MONO`).
   - Each face is probe-validated synchronously via `FT_New_Memory_Face`; missing weight/italic metadata is inferred from the `OS/2` table and FreeType style flags, and variable fonts exposing a `wght` axis are probed and instantiated per weight slot via `FT_Set_Var_Design_Coordinates`. Bytes are copied into engine-owned allocations freed only after every `FT_Done_Face` completes on shutdown.
   - When initializing any `(custom_family, weight_tier, italic)` slot, the best-matching registered custom face occupies `slot->faces[0]`, followed by the platform fallback chain for `fallback` in `slot->faces[1..]`. Coverage checks for memory-backed faces use `FT_Get_Char_Index(f->face, cp) != 0`, enabling seamless mixed-script shaping (e.g., custom Latin display font + automatic system CJK/emoji fallback).

3. **First-Class Component Selection**:
   - Every existing text seam (`optics_ui_set_text_family`, styled spans, paragraph layout, layout/glyph caches) accepts custom handles directly with zero steady-state overhead.
   - `optics_ui::FontFamily` gains `FontFamily::Custom(u32)`, `Ui::register_font_family` / `Ui::register_font` (plus `Frame::register_font_family` / `Frame::register_font` for mid-frame registration), and `LabelBuilder::family(FontFamily)`.

## Consequences

- Applications can bundle offline TTF/OTF fonts and apply them per-widget or context-wide while retaining full BiDi, HarfBuzz shaping, 5-tier CSS weight matching, CJK auto-spacing, and multi-page atlas caching.
- No network I/O or bundled font assets enter `optics`; the core remains lean and asset-free (ADR-0174).
