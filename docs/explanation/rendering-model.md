# Value-Semantic Rendering (VSR) Architecture

This document formalises the rendering architecture of gfx. It defines **Value-Semantic Rendering (VSR)**—the paradigm that replaces the traditional, decades-old dichotomy between "Immediate Mode" and "Retained Mode"—and details its physical data flow, caching model, and alignment with modern GPU hardware.

---

## 1. The Fallacy of the False Dichotomy

For more than two decades, computer graphics and UI frameworks have framed rendering architecture around a rigid binary choice:

```text
               Traditional Retained Mode                  Traditional Immediate Mode
            (e.g., Browser DOM, Qt, WPF)                    (e.g., Classic IMGUI, OpenGL)
          ┌───────────────────────────────┐               ┌───────────────────────────────┐
Coupling: │ Procedural API ➔ State Tree   │     versus    │ Procedural API ➔ Ephemeral    │
          │ (Forced Object Retention)     │               │ (Zero Caching / Full Recompute)│
          └───────────────┬───────────────┘               └───────────────┬───────────────┘
                          │                                               │
                          ▼                                               ▼
          • Massive object memory footprint               • Catastrophic CPU waste on static
          • Complex mutation invalidation bugs              content (re-tessellating 120 FPS)
          • Data races across threads                     • Zero cross-thread recording
```

This dichotomy rests on a fundamental **category error**: it conflates the **API mental model** (how the programmer expresses drawing commands) with the **underlying data lifecycle** (how the engine stores and executes them).

* **Traditional Retained Mode** assumed that in order to cache rendered content, the engine *must* own and maintain a mutable, stateful graph of persistent objects (`Node`, `Element`, `Widget`).
* **Traditional Immediate Mode** assumed that in order to keep the API stateless, procedural, and simple, the engine *must* discard everything every frame and recompute all geometry from scratch.

gfx rejects both assumptions.

---

## 2. Defining Value-Semantic Rendering (VSR)

gfx introduces and implements **Value-Semantic Rendering (VSR)**:

> **Value-Semantic Rendering (VSR)** is an architectural paradigm where drawing operations are expressed via a **stateless, procedural API**, while their execution payloads are captured into **immutable, relocatable, value-semantic command streams**.

In VSR:
1. **There are no "living" engine objects**: The graphics core maintains no stateful widget trees, parent-child links, layout graphs, or mutation listeners.
2. **Commands are immutable values**: A recorded drawing sequence is not an object graph; it is a frozen, contiguous byte slice (`optics_gfx_display_list`) with atomic reference counting. Like a string or an integer, it is pure data.
3. **Threading is inherently safe**: Because display lists are immutable, worker threads can record them concurrently and pass them across thread boundaries with zero synchronization locks.
4. **Caching is decoupled from application state**: Caching does not require scene-graph invalidation algorithms. The engine provides lightweight, value-keyed geometry caches and submission caches.

---

## 3. The Orthogonal Primitive Foundation (`Geometry × Brush`)

A core pillar of VSR is the complete decoupling of **spatial shape** from **optical material**. In gfx, every 2D draw operation converges onto a single orthogonal entry point:

```c
OPTICS_GFX_API void
optics_gfx_canvas_draw_geometry(optics_gfx_canvas *c,
                                const optics_gfx_canvas_draw_geometry_opts *opts);
```

### Separation of Concerns

* **`optics_gfx_geometry` (Spatial Boundary & Topology)**:
  * Shape Kind: `Rect`, `RRect` (unified with G2 superellipse squircles via `curvature`, ADR-0175), `Circle`, `Line`, `Path`.
  * Stroke Style: `width` (0 = fill, > 0 = stroke), `cap` (butt, round, square), `join` (miter, round, bevel), and `miter_limit`.
  * *Purity*: Geometry knows nothing about colors, textures, or shaders. It only dictates analytic SDF evaluation or tiled analytic coverage.

* **`optics_gfx_brush` (Optics & Material)**:
  * Material Kind: `Solid` color, `LinearGradient`, `RadialGradient`, `ImagePattern`.
  * Optical Attributes: `blend` mode (`SRC_OVER`, `SRC`, `PLUS`, `MULTIPLY`) and `opacity` ($0.0 \sim 1.0$).
  * *Purity*: Brush knows nothing about bounding boxes or line caps. It is packaged directly into GPU push constants.

### Zero-Cost Ergonomic Layer

To provide immediate-mode convenience without dynamic symbol table bloat, `<optics/gfx/canvas_helpers.h>` provides `static inline` functions that compile down to stack-allocated C23 compound literals:

```c
// High-level call:
optics_gfx_canvas_fill_rect_color(canvas, rect, 0xFF00FF00u);

// Expands at compile-time with zero runtime overhead into:
optics_gfx_geometry geom = optics_gfx_geom_rect(rect);
optics_gfx_brush brush = optics_gfx_brush_solid(0xFF00FF00u);
optics_gfx_canvas_draw_geometry(
    canvas, &(optics_gfx_canvas_draw_geometry_opts){ .geom = &geom, .brush = &brush });
```

---

## 4. The Physical Pipeline: From Recording to Pixels

VSR operates across three distinct, physically decoupled phases:

```text
  Phase 1: Recording (CPU)            Phase 2: Freezing (Value)          Phase 3: Execution (GPU)
┌───────────────────────────┐       ┌───────────────────────────┐      ┌───────────────────────────┐
│ optics_gfx_encoder        │       │ optics_gfx_display_list   │      │ optics_gfx_canvas         │
│ • Linear Byte Buffer      │ ───►  │ • Immutable Byte Slice    │ ──►  │ • Analytic SDF / Tile Bin │
│ • Zero GPU interaction    │       │ • Atomic refcount         │      │ • Bindless Storage Buffers│
│ • Retains image resources │       │ • Relocatable & threadsafe│      │ • Native GPU Draw         │
└───────────────────────────┘       └───────────────────────────┘      └───────────────────────────┘
```

### Phase 1: Recording (`optics_gfx_encoder`)
* When an application records drawing operations, `optics_gfx_encoder` does **not** call graphics drivers and does **not** perform expensive polygon triangulation.
* It writes packed internal binary command records, geometries, and brushes into a contiguous, cache-local byte stream.
* External GPU dependencies (such as `optics_gfx_image`) are retained via atomic reference counts so recorded bindless handles never dangle.

### Phase 2: Freezing (`optics_gfx_display_list`)
* Calling `optics_gfx_encoder_finish` seals the recording into an immutable `optics_gfx_display_list`.
* The list owns its memory budget. It has no pointer dependencies into transient recorder storage.
* It can be cached indefinitely by userland UI frameworks (e.g., `ui`), shared across thread boundaries, or submitted repeatedly.

### Phase 3: Replay & Tiered Acceleration (`optics_gfx_canvas`)
When submitted via `optics_gfx_canvas_submit_display_list(c, list)`, the engine executes the stream through three converged 1x analytic routes:

1. **Analytic SDF Fast-Path**: For rounded rectangles, circles, and squircles under similarity transforms, CPU vertex generation is bypassed. `CANVAS_PIPE_SDF` evaluates exact shape-space signed distance fields per fragment.
2. **Batched Axis-Aligned Integers**: Integer axis-aligned solid/gradient rectangles batch into `submit_triangles` (`CANVAS_PIPE_SOLID` / `CANVAS_PIPE_GRADIENT`), and unclipped integer axis-aligned images keep `CANVAS_PIPE_IMAGE`.
3. **Tiled Analytic Coverage (`CANVAS_PIPE_VECTOR`)**: Arbitrary paths (nonzero and even-odd), strokes, rotated/fractional rectangles, image-pattern fills/strokes, and rounded-clip images dispatch through GPU compute 16×16 tile binning with per-pixel-row suffix winding backdrops (`canvas_tile_bin_*` / `canvas_tile_scan_*`) and fragment area evaluation (`canvas_vector.frag.slang`), with no segment cap, stencil buffer, ear-clipping tessellator, or MSAA attachment. The CPU backend evaluates the matching shapes through 1x `canvas_coverage_rasterize` across all blend modes.

---

## 5. Architectural Separation: Display Lists vs. Submission Caches

Per [ADR-0095](../adr/0095-flux-public-contract-convergence.md), gfx strictly separates content description from hardware optimization:

| Capability | `optics_gfx_display_list` | `optics_gfx_canvas_cache_*` |
| :--- | :--- | :--- |
| **Role** | Portable, immutable content description | Low-level, disposable hardware submission cache |
| **Coordinate Space** | Logical / device-independent units | Physical framebuffer pixels |
| **State Coupling** | Decoupled; valid under any transform or scissor | Anchored to exact transform, target extent, and scissor |
| **Scope** | Cross-frame, cross-canvas, cross-thread | Local to one `optics_gfx_canvas` instance |
| **Lifecycle** | Explicit refcount (`_retain` / `_release`) | Canvas-owned LRU byte budget with auto-eviction |

---

## 6. Native GPU Hardware Alignment & Low-Latency Mechanics

VSR maps directly to modern explicit graphics APIs (Vulkan 1.3+ on Linux, Direct3D 12 on Windows, Metal 4 on macOS — [ADR-0212](../adr/0212-native-platform-gpu-backends-and-cross-native-shader-abi.md)). Traditional APIs forced continuous driver state changes; gfx aligns with hardware pipelines:

### 1. Deterministic Hot-Path (Zero Heap Allocations)
* Dynamic per-frame scratch memory uses per-frame ring buffers (`optics_gfx_frame_alloc_transient`). Allocation is a single atomic pointer bump ($< 1\text{ ns}$).
* Temporary contour and link arrays (`scratch_pts`, `scratch_verts`) are pre-allocated per canvas. Draw operations never trigger `malloc` or `free`.

### 2. Presentation Modes (`FIFO` vs `MAILBOX`)
* In `libs/gfx/src/vulkan/surface/swapchain.c`, `pick_present_mode` selects `VK_PRESENT_MODE_FIFO_KHR` when `vsync = true` (the default in `OPTICS_GFX_SURFACE_DESC_INIT`) for tear-free, vblank-paced presentation.
* When `vsync = false`, gfx prioritises `VK_PRESENT_MODE_MAILBOX_KHR` (falling back to `IMMEDIATE` / `FIFO` if unavailable). Mailbox does not build a deep present queue; it replaces the pending backbuffer with the newest completed frame before vblank, reducing input-to-photon latency.

### 3. Register-Direct Data Flow (Bindless Storage Buffers & Push Constants)
* **Bindless Storage Buffer Handles**: Per-draw vertex and tile streams are addressed via packed bindless storage-buffer handles (`ByteAddressBuffer` / `RWByteAddressBuffer`) passed in push constants rather than raw 64-bit BDA pointers, keeping the internal Slang shader ABI portable across SPIR-V 1.6, DXIL SM 6.6, and Metal MSL while avoiding per-draw descriptor or vertex-buffer rebinding.
* **Device-Wide Bindless Sets**: All sampled images, storage images, and storage buffers live in a shared descriptor heap (`set = 0` in Vulkan), eliminating pipeline stalls from texture slot swapping.
* **Dynamic Rendering**: Rendering passes begin directly without legacy render-pass or framebuffer object churn (`vkCmdBeginRendering` on Vulkan, and equivalent native pass encoders on D3D12/Metal).

---

## 7. Industry Convergence: The Universal Modern Pattern

gfx's Value-Semantic Rendering is not an isolated experiment. It is the C23 native embodiment of the architecture to which all world-class graphics engines have converged:

* **Google Chromium (`cc::PaintRecord`)**: WebKit originally painted directly; modern Blink paints procedurally into immutable display item lists (`cc::PaintRecord`), rasterized asynchronously by worker pools.
* **Google Flutter (`Impeller::Picture`)**: Flutter replaced Skia's runtime state machine with Impeller, where widgets record into immutable `Picture` command streams executed on Vulkan/Metal entity pipelines.
* **Android OS (`HWUI::DisplayList`)**: Android 5.0+ eliminated direct OpenGL calls from views; views record into `DisplayList` structures consumed by a dedicated `RenderThread`.
* **Microsoft Direct2D (`ID2D1CommandList`)**: Windows modern UI uses serialized command lists to separate layout execution from GPU presentation.

---

## Summary

Value-Semantic Rendering provides:
* **The Ergonomic Clarity of Immediate Mode**: Clean, procedural, state-free call sites.
* **The High Throughput of Retained Mode**: Static subtree display lists, hardware submission cache reuse, and zero redundant CPU math.
* **Thread-Safe Architecture**: Immutable values that can be generated on thread pools and consumed without locks.
* **Hardware Native Execution**: Direct mapping to explicit native GPU dynamic rendering and command buffer recording (Vulkan 1.3+, Direct3D 12, Metal 4).
