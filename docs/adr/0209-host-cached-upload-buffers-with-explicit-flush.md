---
id: ADR-0209
title: "Prefer HOST_CACHED memory for retained upload buffers with explicit flush"
status: accepted
date: 2026-12-18
scope: [gfx, bindings, tests]
amends: [ADR-0206]
superseded_by: null
negative_knowledge: true
---

# ADR-0209: Prefer HOST_CACHED memory for retained upload buffers with explicit flush

- Status: Accepted (amends [ADR-0206](0206-retained-upload-buffers.md))
- Date: 2026-12-18

## Context and Problem Statement

[ADR-0206](0206-retained-upload-buffers.md) required `HOST_VISIBLE | HOST_COHERENT`
memory for `optics_gfx_upload_buffer` while exposing a CPU-readable pointer
(`optics_gfx_upload_buffer_data`) for retained SHM snapshots.

On modern UMA GPUs (such as Intel Arrow Lake / Meteor Lake `i915` + ANV),
Vulkan exposes `HOST_VISIBLE | HOST_COHERENT` as **Write-Combining (WC)
uncached memory** and `HOST_VISIBLE | HOST_CACHED` as **Write-Back (WB)
non-coherent memory** — with no combined `COHERENT | CACHED` type. When a
compositor reads back a busy 22.5 MiB (`3072x1920`) retained snapshot during a
partial SHM repair or window close, CPU reads from WC memory stall at ~140 MB/s
(**130–175 ms on the compositor frame thread**), starving `libinput` and
dropping ~17 frames at 120 Hz.

## Architectural Decisions

1. **Prefer `HOST_CACHED` for `UploadBuffer`**:
   `staging_memory_props` and `optics_gfx_upload_buffer_acquire` select memory
   in preference order:
   1. `HOST_VISIBLE | HOST_COHERENT | HOST_CACHED`
   2. `HOST_VISIBLE | HOST_CACHED` (non-coherent WB)
   3. `HOST_VISIBLE | HOST_COHERENT` (fallback only when no cached type exists)
2. **Pool segregation by cacheability**:
   `optics_gfx_staging_buf` records `host_cached` so cached `UploadBuffer`
   allocations and uncached transient staging buffers never cross-contaminate
   `d->staging_idle`.
3. **Automatic `vkFlushMappedMemoryRanges` on upload**:
   `flush_staging_range` aligns `[offset, offset + span)` to
   `nonCoherentAtomSize` and flushes non-coherent mappings automatically in both
   `optics_gfx_vk_upload_to_image` and `optics_gfx_vk_upload_to_buffer`.
4. **Observability**:
   If `optics_gfx_upload_buffer_acquire` ever falls back to uncached WC memory
   (`!host_cached`), emit a one-time `OPTICS_GFX_LOG_WARN` (`gfx/upload`).

## Rejected Alternatives & Negative Knowledge

- **Keeping WC memory and maintaining a second CPU shadow buffer in callers**:
  Doubles resident RAM (~45 MiB per 3K/4K SHM window) and forces every consumer
  to work around a leaky `UploadBuffer` abstraction instead of fixing the memory
  type where it belongs.
- **Requiring `HOST_COHERENT` on `UploadBuffer`**:
  Silently forces WC memory on Intel Arrow Lake / Meteor Lake UMA GPUs, where
  `HOST_CACHED` is only available on the non-coherent type.
