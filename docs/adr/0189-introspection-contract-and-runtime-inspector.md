---
id: ADR-0189
title: "A public introspection contract and a runtime developer inspector"
status: superseded
date: 2026-11-30
scope: [ui, app, gfx]
amends: [ADR-0085]
superseded_by: ADR-0195
negative_knowledge: true
---

# ADR-0189: A public introspection contract and a runtime developer inspector

- Status: Superseded by [ADR-0195](0195-runtime-devtools-architecture-and-gating.md)
- Date: 2026-11-30
- Deciders: Optics Architecture Working Group
- Consulted: ui store/render/interaction, app shell, gfx profiling
- Informed: Core Engineering
- Amends: [ADR-0085](0085-lens-borrowed-string-registry.md) (the debug-only borrow checker stays; runtime inspection is now a product capability)

---

## Context and Problem Statement

Everything needed to inspect a running UI exists as **private** machinery: the
node store, the band buckets, the per-node damage flags, the resolved style, the
draw list, the accessibility snapshot. The public API exposes only
`optics_ui_root/find/node_bounds/node_phase_of/parent/first_child/next_sibling/
node_state` (`libs/ui/include/optics/ui.h:1768-1780`). Consequences:

- No hit-test from a point to a node exists anywhere, public or private except
  the per-overlay `optics_ui_place_hovered` and the replay-time occlusion test
  (`libs/ui/src/render/replay.c:1078`). An inspector cannot answer "what did
  the user just click".
- There is no way to read a node's band, paint rectangle, child count,
  semantics, or the context's frame statistics (live nodes, arena usage,
  damage count). A host cannot build a diagnostics overlay without linking
  private translation units.
- There is no developer inspector. Debugging layout, damage, focus and
  accessibility today means printf, a debugger, or a rebuild.

This is not a request for a debugger window bolted onto one application. Every
serious UI toolkit ships an in-process inspector (Flutter DevTools, GTK
Inspector, React DevTools), because **the engine's own invariants — identity,
layout, damage — are only observable at runtime**, and a stack whose damage
model is its central claim needs an instrument that shows damage.

---

## Decision Drivers

1. **Introspection is ABI, not internals.** The accessors an inspector needs are
   the same ones a host needs for automation, testing and diagnostics; they
   must be public, documented, and stable.
2. **The inspector must be ordinary ui.** Built from the same widgets, laid out
   by the same engine, drawing through the same canvas. A second renderer would
   be a second truth about damage and clipping.
3. **No window dependency.** `ui` is headless (ADR-0166). The inspector
   lives in `ui`; the F12 binding and the metrics feed live in `app`, the only
   library that links both `window` and `ui`.
4. **The steady-state invariant survives.** The inspector runs inside
   `optics_ui_begin…optics_ui_end`, so it may only use the per-frame arena and
   retained node state — exactly like any widget (`tests/ui/test_zero_alloc.c`).

---

## Architectural Decisions

### 1. Public introspection additions (`<optics/ui.h>`)

```c
typedef struct optics_ui_stats {
    uint32_t struct_size;
    uint32_t live_nodes;        /* occupied store entries */
    uint32_t node_capacity;     /* store table capacity (power of two) */
    uint32_t damage_rects;      /* last completed build's damage count */
    size_t arena_used;          /* per-frame arena high-water this frame */
    size_t arena_capacity;
    uint32_t style_depth;       /* push_style depth */
    uint32_t open_overlays;     /* transient open set */
    bool overflowed;            /* arena/scratch overflow this frame */
    bool duplicate_ids;         /* id collision reported this frame */
    uint64_t generation;        /* built-frame generation */
    uint64_t presented_generation;
    uint32_t pending_announcements; /* live-region ring depth (ADR-0191) */
} optics_ui_stats;

OPTICS_UI_API bool optics_ui_get_stats(const optics_ui *ui, optics_ui_stats *out);

/* Topmost node under a point, in the same order the engine hit-tests:
 * band, then band registration order, then scroll clipping. Returns nullptr
 * when nothing is under the point. `p` is in the same coordinate space as
 * optics_ui_input.cursor (logical UI pixels). */
OPTICS_UI_API optics_ui_node *optics_ui_node_at(optics_ui *ui, optics_gfx_point p);

OPTICS_UI_API uint32_t optics_ui_node_child_count(const optics_ui_node *n);
OPTICS_UI_API optics_ui_band optics_ui_node_band(const optics_ui_node *n);
/* Node paint extent (the union of everything the node itself emitted), in UI
 * logical pixels. Empty when the node emitted nothing. */
OPTICS_UI_API optics_gfx_rect optics_ui_node_paint_rect(const optics_ui_node *n);
/* Copy the node's semantic record. Returns false when the node declares no
 * semantics (OPTICS_UI_ROLE_NONE). */
OPTICS_UI_API bool optics_ui_node_semantics(const optics_ui_node *n, optics_ui_semantics *out);
```

Contract notes:

- `optics_ui_node_at` uses **last frame's arranged rects**, exactly like
  interaction (`prev_rect`, ADR-0029's documented one-frame latency). It is a
  query over the presented frame, so it is meaningful between `optics_ui_end`
  and the next `optics_ui_begin`; calling it mid-build returns the previous
  frame's answer.
- `optics_ui_node_paint_rect` reports what the node itself painted (the same
  extent damage uses), not its subtree; a caller unions up the tree.
- These are additive ABI; the pre-1.0 rule allows the addition without a
  compatibility shim.

### 2. The inspector is a ui widget tree (`<optics/ui/inspector.h>`)

```c
typedef struct optics_ui_inspector_metrics {
    float cpu_frame_ms;      /* previous build + layout, host-measured */
    float gpu_frame_ms;      /* host-measured GPU time, 0 = unknown */
    uint32_t draw_commands;  /* last presented frame, 0 = unknown */
    uint32_t passes;         /* last presented frame, 0 = unknown */
    size_t bytes_resident;   /* host allocator attribution, 0 = unknown */
    uint32_t text_glyphs;    /* atlas glyph count, 0 = unknown */
    const optics_gfx_rect *damage; /* host damage rects from previous end */
    uint32_t damage_count;
} optics_ui_inspector_metrics;

typedef enum optics_ui_inspector_panel : uint32_t {
    OPTICS_UI_INSPECTOR_TREE = 0,
    OPTICS_UI_INSPECTOR_LAYOUT,
    OPTICS_UI_INSPECTOR_DAMAGE,
    OPTICS_UI_INSPECTOR_A11Y,
    OPTICS_UI_INSPECTOR_FRAME,
    OPTICS_UI_INSPECTOR_PANEL_COUNT,
} optics_ui_inspector_panel;

#define OPTICS_UI_INSPECTOR_MAX_ROWS 48

typedef struct optics_ui_inspector_opts {
    const char *id;            /* identity seed; nullptr = "inspector" */
    bool *open;                /* required, in-out: F12 edge-toggles */
    optics_ui_id *selected;    /* in-out: selected node id */
    bool *picking;             /* in-out: element-picker armed */
    optics_ui_inspector_metrics metrics;
    optics_ui_inspector_panel *panel; /* in-out, optional (defaults to TREE) */
    float width;               /* 0 = 380 logical px */
} optics_ui_inspector_opts;

OPTICS_UI_API bool optics_ui_inspector(optics_ui *ui, const optics_ui_inspector_opts *opts);
```

Behavioural contract:

- **Toggle.** `F12` (`OPTICS_UI_KEY_F12`, 291) on its press edge flips
  `*open`. The inspector consumes the key so an application shortcut does not
  also fire (`optics_ui_consume_key`).
- **Placement.** The panel is one ABS node in `OPTICS_UI_BAND_NOTIFY`, docked
  to the right edge, full height, `width` wide (the host may pass a smaller
  width for narrow windows). Band membership is what makes it paint above every
  ordinary overlay and makes its damage its own rect (ADR-0060/ADR-0143).
- **Panels.**
  - *Tree*: a depth-limited walk from the root using the new accessors, one
    selectable row per node showing id, phase, band and arranged size; selecting
    sets `*selected`. Up/Down/Home/End walk the same flattened tree while the
    inspector is open (a dev overlay owns the arrows, so a session never
    depends on the pointer).
  - *Layout*: selected node's rect, paint rect, band, parent id, child count,
    and current scroll offsets when it is a scroll container.
  - *Damage*: the damage set the host named for the frame (`metrics.damage`
    from `optics_ui_damage_rects`, up to 12 regions), listed numerically with
    the selected node's box vs painted extent. It does not paint outlines over
    the UI: an overlay that draws into the application's bands would itself
    become a second painter of those pixels and perturb the damage it is
    reporting.
  - *A11y*: the first 12 entries of `optics_ui_accessibility_walk` (name and
    bounds).
  - *Frame*: `optics_ui_stats` plus the host-supplied metrics, with `0`
    rendered as "n/a" — the inspector never invents a number.
- **Picker.** While `*picking`, the next primary press selects
  `optics_ui_node_at(cursor)` and disarms. The inspector ignores hits inside
  its own subtree so it cannot select itself.
- **No new identity system.** Rows are keyed by the inspected node's id; the
  panel's own ids are scoped under the inspector id, so two contexts (or two
  monitors) do not collide.

### 3. The app shell owns the binding, `ui` owns the instrument

`optics_app_opts.inspector` (bool, default false) enables the inspector for the
run. `libs/app/src/app.c`:

- keeps `open`, `selected`, `panel`, `picking` in its own state;
- calls `optics_ui_inspector` **after** the application build callback, before
  `optics_ui_end`, so the panel is part of the same frame and the same damage
  set;
- fills `metrics.damage` from the damage query the window already asks for,
  fills `metrics.cpu_frame_ms` with the previous build's duration (begin
  through end, on `optics_window_now_ns`), and leaves every measurement it
  does not own at `0` ("n/a"). A host that streams
  frame timing can call `optics_ui_inspector` itself with the full
  `optics_ui_inspector_metrics`; `app` does not invent a number it never
  measured.

`window` gains only its clock (`optics_window_now_ns`) and still never
includes a UI header.

### 4. Tests are the contract

`tests/ui/test_inspector.c` asserts: F12 toggles on the press edge only; the
panel builds and lays out in `BAND_NOTIFY`; `optics_ui_node_at` returns the
topmost node in band order and respects scroll clipping; the picker selects an
application node and never an inspector node; the tree/layout/damage/frame
panels render the selected node; and `optics_ui_get_stats` called during a
build reports the previous end's damage count (cached once per
`optics_ui_end`). `tests/app/test_host_binding.c` asserts that the app shell
feeds a measured, non-zero `cpu_frame_ms`.

The **static** panels (Tree, Layout, Damage, A11y with a fixed selection) join
`tests/ui/test_zero_alloc.c`'s measured scene and are allocation-free in steady
state. The Frame panel is deliberately **not** part of that claim: its live
numbers change the label text every frame, and a changed text run populates the
text layout cache (`libs/text/src/layout.c:289-355`), which is outside the
zero-allocation invariant for any widget. The measured scene therefore enables
the Tree panel; the Frame panel remains inspectable, it is just not the
allocation claim.

---

## Consequences

### Positive

- Damage, identity, focus and accessibility become observable at runtime with
  public API — the instrument finally matches the engine's central claim.
- Hosts get a supported diagnostics seam for bug reports ("open F12, select the
  row, copy the frame panel") instead of debugger sessions.
- The accessors are useful beyond the inspector: automated UI tests can assert
  what is under a point and what a node painted.

### Negative & Trade-offs

- `optics_ui_stats` reports the size the library wrote in a leading
  `struct_size` (the `optics_gfx_device_limits` convention); adding a field is
  an ABI append that the full-version SONAME gates. `optics_ui_inspector_metrics`
  is embedded by value in the inspector opts and carries no size field: it
  cannot version apart from the struct that holds it.
- The inspector is a real widget tree: it raises live-node count and per-frame
  work while open. It is off by default and has no cost when `*open == false`
  beyond the F12 key check.
- Element picking returns the topmost node, which is usually a leaf; inspecting
  a container means walking up in the Tree panel. A future "pick container"
  modifier is an additive flag, not a redefinition.

---

## Rejected Alternatives & Negative Knowledge

### 1. A separate `liboptics_devtools` library

- **Why considered**: clean separation, no production-binary surface.
- **Why rejected**: it would need `ui` internals or a parallel copy of every
  accessor, and it would become a sixth library whose only dependency is the
  library it inspects — a build-graph cycle in spirit. The accessors belong in
  the public ABI regardless; keeping the instrument in `ui` makes it draw with
  the engine it measures.

### 2. A JSON/HTML remote inspector

- **Why considered**: the browser model, and it would decouple the UI thread.
- **Why rejected**: ADR-0174 forbids embedding document/format parsers in the
  core, and a socket protocol would add a second serialization contract for
  node state. The in-process panel is the 90% case; an external exporter can be
  built from the same public accessors outside the core.

### 3. Expose the resolved style and draw list per node

- **Why considered**: an inspector that shows computed styles is the familiar
  web experience.
- **Why rejected here**: resolved style is computed per widget at emission and
  is not retained on the node; storing it would grow every node and change the
  memory model for a diagnostic. The answer that landed is narrower than
  "store it everywhere": while a host asks, the skin captures the resolved
  style of **exactly one node per frame** (the selected one) into a single
  context slot, exposed as `optics_ui_node_style`. Widgets pay nothing when
  nobody inspects, no node grows, and the Layout panel shows the style the
  widget actually resolved rather than a re-derivation.

---

## Links

- Related Standards: [API Design](../dev/standards/api-design.md),
  [Architecture](../dev/standards/architecture.md)
- Related ADRs: [ADR-0030](0030-lens-damage-tracking.md),
  [ADR-0060](0060-lens-single-tree-placement-and-z-bands.md),
  [ADR-0143](0143-regional-damage-rect-lists-and-paint-bounds-localization.md),
  [ADR-0185](0185-text-containment-and-text-edit-viewport.md)
- Implementation: `libs/ui/include/optics/ui/inspector.h`,
  `libs/ui/src/inspect/inspector.c`, `libs/ui/src/core/context.c`
  (accessors), `libs/app/src/app.c` (binding), `tests/ui/test_inspector.c`
