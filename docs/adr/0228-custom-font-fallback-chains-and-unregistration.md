---
id: ADR-0228
title: "Ordered custom font fallback chains and generational unregistration"
status: accepted
date: 2026-12-29
scope: [text, ui, optics-text-sys, optics-text, optics-ui-sys, optics-ui]
amends: [ADR-0208]
superseded_by: null
negative_knowledge: false
---

# 0228. Ordered custom font fallback chains and generational unregistration

- Status: Accepted
- Date: 2026-12-29
- Decider: Project maintainer
- Decision record: On 2026-12-29 the maintainer explicitly approved extending
  custom font registration with ordered fallback chaining and generational
  unregistration across `text`, `ui`, and the Rust bindings.

## Context and problem statement

[ADR-0208](0208-custom-font-family-registration.md) introduced runtime custom
font family registration, keeping font policy and offline assets in
applications while putting validation, shaping, caching, and fallback-chaining
in `optics`. Two structural gaps remained in the mechanism:

1. **Generic-only fallback**: `optics_text_font_family_desc.fallback` accepted
   only the three built-in generic families (`SANS`, `SERIF`, `MONO`). A custom
   Latin or display family could not chain into another registered in-memory
   custom family (for example, an application-bundled CJK face) before falling
   back to host Fontconfig, forcing applications to either bundle monolithic
   multi-script fonts or split text runs manually and break HarfBuzz shaping.
2. **Append-only custom family slots**: Custom families occupied a monotonic
   16-slot array freed only on context teardown. Applications with live font
   pickers or removable user fonts could not reclaim font memory or slot
   capacity without tearing down the entire `optics_ui` / `optics_text_ctx`
   context.

## Decision

Amend [ADR-0208](0208-custom-font-family-registration.md) with two cohesive
mechanisms across `libs/text`, `libs/ui`, and `crates/optics-ui`:

1. **Ordered Custom Fallback Chains via Existing `fallback` Field**:
   - `optics_text_font_family_desc.fallback` (and `optics_ui_font_family_desc.fallback`)
     now accepts either a built-in generic family (`DEFAULT` normalizing to
     `SANS`, or `SANS` / `SERIF` / `MONO`) or any live custom family handle
     previously registered on the same context.
   - Stale or unknown custom handles in `desc->fallback` fail synchronously
     with `OPTICS_GFX_ERROR_INVALID_ARGUMENT`. Because registration only
     references already-live handles, fallback chains are strictly acyclic
     (DAG) by construction.
   - When initializing a style slot (`txt_init_slot_faces`), the engine walks
     the custom fallback chain in registration order, appending each family's
     best-matching face to `slot->faces[]` (up to `MAX_FACES_PER_SLOT`), and
     fills the remaining primary slots and lazy codepoint patch queries from
     the chain's terminal generic family.

2. **Generational Handles and Explicit Unregistration**:
   - Custom family handles pack a 23-bit non-zero generation (`1..=0x7FFFFF`,
     shifted left 8 bits, keeping bit 31 clear for `int32_t` drawlist fields)
     with the slot index (`OPTICS_TEXT_FAMILY_CUSTOM_BASE + slot_idx`). Recycled
     slots always produce distinct handles, preventing stale-handle aliasing
     across `ui` memoization, drawlist hashes, and text caches.
   - Add `optics_text_unregister_font_family(optics_text_ctx *, optics_text_family)`
     and `optics_ui_unregister_font_family(optics_ui *, optics_ui_text_family)`
     (exposed in Rust as `Text::unregister_font_family`,
     `Ui::unregister_font_family`, and `Frame::unregister_font_family`;
     `optics-text-sys` marks `optics_text_family` as a `newtype_enum` for UB-free
     runtime handles). Passing `nullptr`, a built-in family, or a stale handle
     is an idempotent no-op, mirroring `optics_ui_icon_unregister`.
   - Unregistering a live custom family `B` computes the transitive set of live
     families whose fallback chains pass through `B`, tears down all affected
     style slots (`FT_Done_Face` / `hb_font_destroy` / `FT_Done_Size`) before
     freeing `B`'s byte buffers, invalidates all affected `glyph_cache` entries
     and hinted outlines, resets layout and paragraph caches, splices direct
     dependents (`A -> B -> C` becomes `A -> C`), resets `default_family` or
     `ui->text_family` when it named `B`, and advances `ui->font_epoch` so
     retained `memo` subtrees and custom-font drawlist hashes invalidate
     automatically when a dependent family's fallback chain changes.

## Alternatives and evidence

- **Adding a `fallbacks[]` pointer + count array to `optics_text_font_family_desc`**:
  Rejected under KISS / Occam's Razor. Chaining through the existing
  `optics_text_family fallback` handle achieves arbitrary ordered multi-font
  fallback with zero descriptor bloat and guarantees acyclicity by construction.
- **Refusing `unregister` while dependent families reference the target**:
  Rejected. Splicing direct dependents around the unregistered family and
  tearing down dependent slots is 10 lines of C, guarantees zero dangling
  `FT_Face` pointers into freed memory, and avoids brittle teardown ordering
  requirements in callers.
- **Introducing a separate refcounted `optics_font_blob` C object for cross-context sharing**:
  Rejected as premature ABI surface. Explicit unregistration plus application-side
  lazy registration already bounds active custom font memory tightly without
  adding a new cross-library C object lifecycle.

## Consequences

- Applications can compose offline multi-font fallback chains (such as a custom
  Latin or display face falling back to an offline CJK face before system
  fonts) with native HarfBuzz shaping and zero cluster splitting.
- Font pickers and theme switches can register and unregister custom families
  indefinitely within a single context without hitting the 16-slot ceiling or
  retaining stale font bytes.
- Verified by deterministic synthetic-TTF proofs in
  [the text lifecycle tests](../../libs/text/tests/test_text_lifecycle.c),
  [the `optics-text` Rust bindings](../../crates/optics-text/src/lib.rs), and
  [the `optics-ui` custom font integration tests](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/crates/optics-ui/tests/custom_fonts.rs).

## References

- [ADR-0208: Runtime Custom Font Family Registration](0208-custom-font-family-registration.md)
- [Decision process](../governance.md#decisions)
- [Engineering standards](../dev/standards/README.md)
- [Record format and index generation](../dev/standards/documentation.md#decision-records)
- [ADR index](index.md)
