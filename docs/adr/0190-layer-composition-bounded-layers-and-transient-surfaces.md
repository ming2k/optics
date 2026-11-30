---
id: ADR-0190
title: "Layer composition: one surface, bounded layers, and the transient-surface tier"
status: accepted
date: 2026-11-30
scope: [gfx, window, ui]
superseded_by: null
negative_knowledge: true
---

# ADR-0190: Layer composition — one surface, bounded layers, transient surfaces

- Status: Accepted
- Date: 2026-11-30
- Deciders: Optics Architecture Working Group
- Consulted: gfx canvas backends, window presenters, ui render
- Informed: Core Engineering
- Supersedes: [ADR-0123](0123-layered-compositing-subsurfaces-and-damage-tracking.md),
  [ADR-0146](0146-composed-layers-advance-in-lockstep.md)
- Amends: [ADR-0088](0088-optics-clean-break-architecture-display-lists-orthogonal-brushes-and-transient-graphs.md),
  [ADR-0091](0091-drawing-group-and-effect-semantics.md),
  [ADR-0149](0149-presenter-surface-continuity-and-background-damage.md)

---

## Context and Problem Statement

ADR-0123 claims "hardware dual-plane subsurface composition (`wl_subcompositor`
+ `wl_subsurface`) … **Landed on Wayland, Win32, and Cocoa**", and ADR-0146 is
wholly about "synchronized subsurfaces, single present point". Neither is true
of the tree:

- `libs/window` **binds** `wl_subcompositor` (`app_wayland.c:1827`) and destroys
  it (`:1858`, `:3485`); no `wl_subcompositor_get_subsurface` call exists.
- There is no `WS_EX_LAYERED`, no DirectComposition, no second HWND; no
  `CALayer`/`CAMetalLayer`. Each window has exactly one surface and one commit.

What *is* real is the in-surface layer: `optics_gfx_canvas_save_layer` /
`restore_layer` (ADR-0088/0091), the ui band stack (ADR-0060), nested display
lists (ADR-0181), and dma-buf handoff to an external compositor (ADR-0013/
ADR-0168). But that real mechanism has a defect of its own:

- **`bounds` is ignored by both backends.** `vk_save_layer` casts it away
  (`backend_vk.c:1441`), derives the area from the current scissor, and
  allocates a **full-framebuffer** linear attachment (`:1483`); `cpu_save_layer`
  casts it away (`backend_cpu.c:506`), `calloc`s a **full-extent** float buffer
  **every save** (`:513-521`), and `cpu_restore_layer` blends the **whole
  extent** (`:531-560`). The header meanwhile promises a "tightly scissored
  transient offscreen buffer" (`canvas.h:235-236`). That is a false contract:
  a caller that passes `bounds` gets neither a bounded allocation nor a bounded
  composite.

A stack whose damage model is its central claim cannot have a layer operation
that writes or blends outside the rectangle it was given, and cannot have two
ADRs describing hardware composition that does not exist.

---

## Decision Drivers

1. **A stated bound must be a real bound.** `bounds` is the caller's statement
   of the pixels the layer may touch; ignoring it makes damage accounting and
   pixel-parity testing lie.
2. **Composition must be paid for once.** A layer per frame cannot allocate and
   free a full-extent buffer on every save; intermediates are high-water,
   pooled, and reused by depth.
3. **One surface is the product, subsurfaces are a tier.** Native subsurfaces
   are a latency/scanout optimization for latency-critical overlays, not the
   definition of composition. They are specified here and gated; they are not
   claimed until they exist.
4. **No second scene graph.** Composition is the existing node tree → display
   list → canvas path. A parallel compositor subsystem would duplicate identity,
   clipping and damage.

---

## Architectural Decisions

### 1. Tier structure (honest capability table)

| Tier | Mechanism | Status |
|---|---|---|
| **In-surface layers** | `optics_gfx_canvas_save_layer` / `restore_layer`, ui bands, nested display lists | **Landed.** This ADR fixes its bounds contract. |
| **Native transient surfaces** | Wayland `wl_subsurface`, Win32 layered/child window, Cocoa child `NSWindow`/`CALayer` | **Not landed.** Specified below; no ADR may claim it until its gate passes. |
| **External compositor handoff** | offscreen dma-buf export + explicit sync (ADR-0013/0168) | **Landed** for offscreen surfaces; the host owns the protocol. |

ADR-0123's and ADR-0146's "landed" claims are corrected by supersession. The
incremental-damage half of ADR-0123 (damage rects, pass clipping,
`wl_surface_damage_buffer`) was real and is re-stated here as landed.

### 2. `bounds` is authoritative (breaking, clean)

`optics_gfx_canvas_save_layer_opts.bounds` is transformed from logical UI
coordinates through the current transform and intersected with the active clip
and the framebuffer. The result is the **layer area**:

- Drawing inside the layer is clipped to the area; pixels outside it are never
  part of the layer.
- Compositing on `restore_layer` touches **only** the area, with premultiplied
  `SRC_OVER` and the layer opacity applied once.
- `bounds == nullptr` keeps the old meaning: the intersection of the current
  clip with the framebuffer.
- An empty area is legal: the layer records no work and restores to a no-op.

The Vulkan backend keeps its per-depth linear attachment as a **high-water,
reused** resource — storage is not shrunk per area, because the driver
allocation is not the contract and reallocating per layer would be worse. It
now renders with `renderArea = area` and composites the same area (the code
already uses `render_offset_x/y`; the defect was deriving the area from the
scissor instead of `bounds`).

The CPU backend gains a per-depth pooled layer buffer (no `calloc`/`free` per
save), zeroes the area before use, and blends only the area. Full-extent
storage with area-bounded traffic is the documented implementation; the
**observable** contract is the destination pixels.

This is a pre-1.0 clean break in behaviour, not ABI: a caller that relied on
`bounds` being ignored was relying on the defect.

### 3. Damage and nesting

- A layer inside a damage-scoped pass still owns only the damaged part of its
  clip: `area = bounds ∩ clip ∩ damage`. ADR-0149's rule is preserved.
- Nested layers compose parent-relative: each layer's area is expressed in the
  destination it returns to, and each restore applies one opacity.
- Layer depth remains bounded (`OPTICS_GFX_VK_MAX_LAYERS`,
  `OPTICS_GFX_CPU_MAX_LAYERS`); exceeding it returns
  `OPTICS_GFX_ERROR_OUT_OF_RANGE` and is a programming error, not a silent
  no-op.

### 4. Native transient surfaces (specified, gated)

The tier exists for content whose latency or scanout behaviour must not wait
for the parent's frame: tooltips, IME candidate windows, drag ghosts, and
hardware cursor-like overlays. Contract:

```c
typedef struct optics_window_transient_opts {
    const char *id;              /* stable per overlay */
    optics_gfx_surface *parent;  /* the window's surface */
    int32_t x, y;                /* parent-relative logical position */
    uint32_t width, height;      /* logical size */
} optics_window_transient_opts;

OPTICS_WINDOW_NODISCARD OPTICS_API optics_gfx_result
optics_window_transient_create(const optics_window_transient_opts *opts,
                               optics_window_transient **out);
OPTICS_WINDOW_API void optics_window_transient_commit(optics_window_transient *t,
                                                      const optics_gfx_damage *damage);
OPTICS_WINDOW_API void optics_window_transient_destroy(optics_window_transient *t);
```

Acceptance gates — **all** must pass before any status document says "landed":

1. Wayland: `wl_subsurface` parent/child with `set_desync` off, one parent
   commit per frame carrying both surfaces, damage per surface.
2. Win32: a child HWND or DirectComposition visual with its own swapchain,
   positioned in DIPs, DPI-change handled.
3. Cocoa: a child `NSWindow`/`CALayer` attached to the parent view, resize and
   `backingScaleFactor` handled.
4. The capability query reports the tier per build (`optics_window_supports`),
   and absence degrades to an in-surface layer (`save_layer` + band), not to a
   missing overlay.
5. A headless test proves the degradation path (no transient support ⇒ the
   host's overlay still paints in-surface and its damage is bounded).

Until then `optics_window_transient_*` does not exist in the headers.

### 5. Tests are the contract

- `tests/gfx/unit/test_canvas_cpu.c` gains a bounds test: a layer whose
  `bounds` is a strict sub-rectangle of the clip must leave every pixel outside
  `bounds` bit-identical, blend inside it at the requested opacity, and produce
  identical output across repeated frames (pooled storage, no stale content).
- `tests/gfx/integration/test_canvas_render.c` keeps the GPU opacity-group case
  and adds the same sub-rectangle assertion on a real device.

---

## Consequences

### Positive

- The layer contract becomes true on both backends and is testable per pixel.
- Per-frame layer allocation on the CPU backend disappears; GPU intermediates
  were already high-water and now describe what they actually do.
- Two ADRs that described non-existent hardware composition are retired, and
  the real optimization becomes a gated tier instead of a claim.

### Negative & Trade-offs

- A caller that passed a wrong `bounds` will now see pixels it previously got
  for free disappear. That is the defect being fixed; the clean-break rule
  covers it pre-1.0.
- Vulkan storage remains full-extent per depth. Sizing it to the area is a
  measured optimization, not a correctness requirement; the invariant is about
  destination pixels, and the high-water allocation is reported through the
  existing transient-byte accounting.
- Native transient surfaces are a per-platform project with no shared code;
  the gate list is deliberately strict so the tree never again contains an ADR
  claiming them without them.

---

## Rejected Alternatives & Negative Knowledge

### 1. Keep the scissor-derived area and document `bounds` as a hint

- **Why considered**: zero risk, no behaviour change.
- **Why rejected**: it makes a public field meaningless, and a "hint" that
  changes what pixels are written is exactly the kind of silent contract
  divergence ADR-0183 calls out. `bounds` has one meaning or it has none.

### 2. Size every Vulkan layer attachment to its area

- **Why considered**: memory proportional to the layer, not the window.
- **Why rejected**: it requires a translated viewport per layer pass, creates a
  new attachment cache keyed by area (reallocation churn on animated bounds),
  and changes nothing observable. The contract is the destination rectangle;
  the allocation strategy is an implementation detail measured separately.

### 3. Build a standalone compositor subsystem

- **Why considered**: the word "compositor" implies a layer graph with its own
  resource planner.
- **Why rejected**: the node tree already *is* the layer graph, the display
  list already *is* the command stream, and ADR-0089's render plan already
  orders and prunes passes. A second graph would duplicate identity, clipping,
  damage and retirement — the exact inflation ADR-0174 removed from `scene`.

### 4. Implement sub-surfaces before fixing the in-surface contract

- **Why considered**: the flashier capability.
- **Why rejected**: every transient surface still falls back to an in-surface
  layer, so the bounded-layer defect would ship twice. Fix the tier every
  configuration uses first.

---

## Links

- Related ADRs: [ADR-0013](0013-offscreen-surface.md),
  [ADR-0089](0089-rendering-program-and-execution-plan.md),
  [ADR-0091](0091-drawing-group-and-effect-semantics.md),
  [ADR-0149](0149-presenter-surface-continuity-and-background-damage.md),
  [ADR-0168](0168-exported-dmabuf-image-leases.md),
  [ADR-0181](0181-first-class-compositional-display-list-viewports.md)
- Implementation: `libs/gfx/src/canvas/backend_vk.c`,
  `libs/gfx/src/canvas/backend_cpu.c`,
  `libs/gfx/include/optics/gfx/canvas.h`,
  `tests/gfx/unit/test_canvas_cpu.c`, `tests/gfx/integration/test_canvas_render.c`
