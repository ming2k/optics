---
id: ADR-0193
title: "Append-Only Atlas Images, Batched Text Recording Flushes, and Atomic Scale Updates"
status: accepted
date: 2026-12-01
scope: [gfx, text, ui, examples]
amends: [ADR-0090, ADR-0179]
superseded_by: null
negative_knowledge: true
---

# 0193. Append-Only Atlas Images, Batched Text Recording Flushes, and Atomic Scale Updates

- Status: Accepted
- Date: 2026-12-01
- Deciders: Optics Architecture Working Group
- Consulted: Rendering foundation (`gfx`), Text engine (`text`), UI engine (`ui`), Showcase examples
- Informed: Core Engineering
- Amends: [ADR-0090](0090-display-list-resource-ownership.md), [ADR-0179](0179-multi-page-atlas-coherence-and-five-tier-font-weights.md)

---

## Context and Problem Statement

Interactive scale transitions in `examples/showcase/widget_gallery` (such as toggling the 90% / 100% / 115% text scale or crossing DPI scales) exhibited visible frame drops. Root-cause profiling across `ui` -> `text` -> `gfx` identified three compounding mechanisms:

1. **Per-run whole-atlas Copy-On-Write (COW) storm**: Under [ADR-0090](0090-display-list-resource-ownership.md), `optics_gfx_encoder_draw_glyph_run` snapshots `desc->atlas` (`optics_gfx_image_snapshot`), incrementing `im->shared->refs`. In `compile_visuals` (`libs/ui/src/render/replay.c`), each text node called `optics_text_record`, which flushed newly rasterised glyphs at the end of every run via `optics_gfx_image_update_region`. Because the previous text node in the *same* frame had already snapshotted the `4096×4096` R8 atlas (`16 MiB`), `image_cow` triggered `image_copy_owned` — allocating a fresh `16 MiB` `VkImage`, issuing a full-texture `vkCmdCopyImage`, and calling `optics_gfx_vk_submit_one_shot_and_wait` (`vkWaitForFences`) on the UI thread — *for every text node with a glyph cache miss*. A single text-scale switch on the Typography page triggered dozens of `16 MiB` texture clones and synchronous CPU-GPU stalls within one frame.
2. **Per-run GPU upload fragmentation**: Even without COW, calling `txt_atlas_flush` at the end of every `optics_text_record` issued one staging buffer, transient command buffer, fence, and `vkQueueSubmit2` per text node rather than coalescing the frame's dirty bounding box into a single per-page upload.
3. **Mid-frame scale split in `widget_gallery`**: `examples/showcase/widget_gallery/main.c` applied `optics_ui_set_text_scale` inside the sidebar footer control without requesting a follow-up frame, leaving the sidebar at the old scale and the main canvas at the new scale until a subsequent unrelated input event arrived.

---

## Decision Drivers

1. **Zero whole-image COW for monotonic glyph atlases**: Shelf-packed glyph atlas pages only write to previously unused, disjoint regions between `atlas_clear` cycles; `atlas_clear` already retires old pages and allocates fresh `optics_gfx_image` instances.
2. **One GPU upload per dirty atlas page per compiled frame**: Coalesce all newly rasterised glyphs across a UI snapshot's `compile_visuals` pass into a single `optics_gfx_image_update_region` submission per page (while preserving [ADR-0179](0179-multi-page-atlas-coherence-and-five-tier-font-weights.md) flush-before-advance and flush-before-clear coherence).
3. **Preserve ADR-0090 snapshot safety**: Snapshot handles must remain immutable (`mutable == false`, rejecting `update_region`) and keep retired atlas pages alive until all referencing display lists and in-flight GPU batches complete.
4. **Atomic visual transitions in showcase apps**: Shell-wide preference changes (theme, text scale, reduced motion) apply at the top of `on_build` and request a frame explicitly.

---

## Architectural Decisions

### 1. First-Class `OPTICS_GFX_IMAGE_USAGE_APPEND_ONLY` in `libs/gfx`
- Add `OPTICS_GFX_IMAGE_USAGE_APPEND_ONLY = 3` to `optics_gfx_image_usage` (`libs/gfx/include/optics/gfx/core.h`).
- Contract:
  - Callers commit that every `optics_gfx_image_update_region` writes strictly to previously unused, disjoint texels that are not sampled by any already-recorded or in-flight draw.
  - To rearrange or clear texels, the caller must release the image and create a fresh one (so existing snapshots continue sampling the retired backing image safely).
  - `optics_gfx_image_snapshot` still returns an immutable handle (`mutable = false`) that rejects `update_region` with `OPTICS_GFX_ERROR_INVALID_STATE` and shares refcounted lifetime over the backing `VkImage`.
  - `image_cow` skips whole-image copy-on-write when `im->append_only` is true, performing the region upload in place on the graphics queue (where same-queue pipeline barriers serialize against in-flight fragment reads).
  - `optics_gfx_device_supports_image_usage` reports `OPTICS_GFX_IMAGE_USAGE_APPEND_ONLY` with the same sampled-format capability check as `OPTICS_GFX_IMAGE_USAGE_SAMPLED`.
- Verified by `tests/gfx/integration/test_image_update.c` (asserting `SAMPLED` still COWs to a new `VkImage` while `APPEND_ONLY` keeps the same `VkImage` across snapshot + update and rejects snapshot mutation).

### 2. Append-Only Atlas Pages and Scoped Upload Batching in `libs/text`
- `atlas_page_create` and `atlas_clear` (`libs/text/src/atlas.c`) create GPU atlas pages with `.usage = OPTICS_GFX_IMAGE_USAGE_APPEND_ONLY`.
- Add nestable batching scope APIs to `libs/text/include/optics/text.h`:
  - `void optics_text_begin_batch(optics_text_ctx *t);`
  - `[[nodiscard]] optics_gfx_result optics_text_end_batch(optics_text_ctx *t);`
- While `atlas_batch_depth > 0`, `optics_text_record` defers per-run `txt_atlas_flush` calls so all newly rasterised glyphs expand a single per-page dirty bounding box; closing the outermost batch flushes once before display-list publication.
- `atlas_advance_page` and `atlas_clear` continue to flush unconditionally before reusing `atlas_pixels`, preserving [ADR-0179](0179-multi-page-atlas-coherence-and-five-tier-font-weights.md).
- Expose `atlas_uploads` on `optics_text_stats` to make batching behavior mechanically observable.
- Verified by `tests/text/integration/test_text_render_pipeline.c` (recording 6 distinct font sizes in nested batches produces `0` mid-batch uploads and exactly `1` upload on outermost `optics_text_end_batch`, with verified rendered pixels).

### 3. Single-Flush UI Visual Compilation in `libs/ui`
- `compile_visuals` (`libs/ui/src/render/replay.c`) brackets the full scene traversal with `optics_text_begin_batch(ui->text)` and `optics_text_end_batch(ui->text)` (including error paths) prior to `optics_gfx_encoder_finish`.
- Every compiled UI snapshot therefore submits at most one GPU region upload per dirty atlas page (unless an atlas page rollover or clear occurs mid-frame) with zero whole-atlas COW stalls.

### 4. Atomic Text Scale & Reduced-Motion Application in `widget_gallery`
- `examples/showcase/widget_gallery` tracks `applied_text_scale_idx` and `applied_reduced_motion` alongside `applied_dark`, applying changes at the top of `on_build` and invoking `optics_app_request_frame()` when controls change.

---

## Consequences

### Positive
- Eliminates O(N_text_nodes) `16 MiB` GPU image allocations, full-atlas `vkCmdCopyImage` transfers, and synchronous `vkWaitForFences` stalls on text-scale changes, DPI changes, and first-visit page switches.
- Reduces per-frame atlas upload submissions during cache-miss bursts from O(N_text_nodes) to 1 per dirty page.
- Eliminates the 1-frame sidebar/main-area scale split in `widget_gallery`.

### Negative & Trade-offs
- `OPTICS_GFX_IMAGE_USAGE_APPEND_ONLY` places the disjoint-write invariant on its caller; violating it (overwriting live texels without recreating the image) would mutate texels observed by earlier snapshots. This is strictly upheld by `libs/text`'s monotonic shelf packer and `atlas_clear` page replacement.

---

## Rejected Alternatives & Negative Knowledge

### 1. Bypass `optics_gfx_image_snapshot` inside `optics_gfx_encoder_draw_glyph_run`
- **Why considered**: Directly calling `optics_gfx_image_retain` for glyph runs would avoid incrementing `shared->refs`.
- **Why rejected**: Violates [ADR-0090](0090-display-list-resource-ownership.md) for arbitrary caller-supplied glyph atlases that might overwrite texels in place, and leaks domain assumptions about `libs/text` into `libs/gfx`. An explicit `OPTICS_GFX_IMAGE_USAGE_APPEND_ONLY` contract keeps `libs/gfx` domain-agnostic while enforcing immutability on snapshot handles.

### 2. Two-pass UI compilation (pre-rasterise all glyphs, then record)
- **Why considered**: Avoids touching `libs/gfx` image semantics for same-frame runs.
- **Why rejected**: Fails whenever the *previous* frame's snapshot is still held by the decoupled presenter thread ([ADR-0124](0124-dual-thread-ui-and-presentation-pipeline.md)), because the first flush of frame `N` still sees `shared->refs >= 2` from frame `N-1` and triggers a `16 MiB` synchronous COW stall anyway.

---

## Links

- Related ADRs: [ADR-0090](0090-display-list-resource-ownership.md), [ADR-0124](0124-dual-thread-ui-and-presentation-pipeline.md), [ADR-0179](0179-multi-page-atlas-coherence-and-five-tier-font-weights.md)
- ADR Index: [ADR Index](index.md)
