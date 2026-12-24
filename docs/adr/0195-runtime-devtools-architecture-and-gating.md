---
id: ADR-0195
title: "Runtime DevTools architecture, compile-time gating, platform-idiomatic activation, and zero-damage visual overlays"
status: accepted
date: 2026-12-02
scope: [ui, app, build]
superseded_by: null
negative_knowledge: true
---

# ADR-0195: Runtime DevTools architecture, compile-time gating, platform-idiomatic activation, and zero-damage visual overlays

- Status: Accepted (hotkey platform selection amended by [ADR-0202](0202-platform-support-tiers-and-thin-backends.md): it follows `optics_ui_get_key_convention`)
- Date: 2026-12-02
- Deciders: Optics Architecture Working Group
- Consulted: ui store/render/interaction, app shell, text/gfx telemetry, build system
- Informed: Core Engineering
- Supersedes: [ADR-0189](0189-introspection-contract-and-runtime-inspector.md)

---

## Context and Problem Statement

[ADR-0189](0189-introspection-contract-and-runtime-inspector.md) introduced the
public introspection ABI (`<optics/ui.h>`) and a first runtime inspector
(`<optics/ui/inspector.h>`). That first iteration exposed four structural flaws:

1. **Hardcoded `F12` inside headless `liboptics_ui`.** `optics_ui_inspector()`
   directly intercepted and consumed `OPTICS_UI_KEY_F12`. On native desktop
   applications `F12` collides with application shortcuts (IDE Go-to-Definition,
   Save As, screenshots), on macOS it requires `Fn+F12`, and keybinding policy
   does not belong inside the headless UI library.
2. **No compile-time stripping for production builds.** Optics' build policy
   (`meson_options.txt`: `observe_attribution`, `tracy`) requires that release
   builds carry zero developer-only instrumentation unless explicitly opted in.
   The inspector was unconditionally compiled into `liboptics_ui` and
   `liboptics_app`.
3. **Narrow naming and fragmented state/panels.** Naming the instrument
   `inspector` obscured its broader diagnostics scope (damage, frame timing,
   allocator/arena watchdogs, input/focus tracing, accessibility). Passing four
   separate `in-out` pointers in `optics_ui_inspector_opts` made every new
   panel or toggle a breaking change for callers, and splitting Tree and Layout
   into separate tabs forced constant tab switching.
4. **No visual overlays.** ADR-0189 avoided drawing selection boxes or damage
   outlines because emitting them as UI widgets would perturb the damage set
   being measured. Yet visual overlays are the highest-leverage instrument for
   debugging layout and damage.

---

## Decision Drivers

1. **Three-layer separation (Occam's Razor).**
   - **Introspection ABI** (`<optics/ui.h>`) is permanent, read-only, and
     production-safe (serving accessibility, automation, telemetry, and tools).
   - **DevTools instrument** (`<optics/ui/devtools.h>`) is a compile-time-gated
     headless UI panel plus a post-UI overlay painter with **zero keybindings**.
   - **Activation & wiring** (`liboptics_app`) owns platform-idiomatic
     shortcuts, environment-variable gating, and real metric collection.
2. **Release binaries pay zero DevTools cost.** A release build with default
   options compiles out DevTools UI code and shortcut bindings completely.
3. **One value-type state struct (KISS).** Callers hold a zero-initialized
   `optics_ui_devtools_state` (`{}`) instead of scattering per-feature pointers
   in `opts`.
4. **Zero-damage visual overlays compatible with dual-thread presentation
   (ADR-0124).** Visual overlays (selection box vs. paint rect, layout bounds,
   damage rects) are drawn outside the UI node tree, after damage calculation,
   and baked into the immutable snapshot display list.

---

## Architectural Decisions

### 1. Public Introspection ABI stays permanent and grows honest fields (`<optics/ui.h>`)

All introspection queries from ADR-0189 (`optics_ui_get_stats`,
`optics_ui_node_at`, `optics_ui_node_child_count`, `optics_ui_node_band`,
`optics_ui_node_paint_rect`, `optics_ui_node_semantics`,
`optics_ui_node_style`) remain permanent public ABI in every build (debug and
release).

`optics_ui_stats` is extended with already-tracked engine state (zero extra
per-node memory):

- `focused_id` (`optics_ui_id`): currently focused node id (`0` = none).
- `active_id` (`optics_ui_id`): currently active/captured node id (`0` = none).
- `text_glyphs` (`uint32_t`): live glyph count in `ui->text`'s atlas.
- `text_atlas_pages` (`uint32_t`): active glyph atlas page count.
- `text_atlas_uploads` (`uint64_t`): cumulative GPU atlas region uploads.

### 2. Compile-time gate (`meson_options.txt`, `meson.build`)

A Meson feature option governs whether DevTools code is compiled:

```meson
option('devtools', type : 'feature', value : 'auto',
       description : 'Compile in-process runtime DevTools (auto = enabled in debug builds, disabled in release)')
```

Resolution rule:
- `enabled`: `OPTICS_DEVTOOLS_ENABLED=1`
- `disabled`: `OPTICS_DEVTOOLS_ENABLED=0`
- `auto`: `OPTICS_DEVTOOLS_ENABLED=1` when `get_option('debug')` is true, else `0`.

When `OPTICS_DEVTOOLS_ENABLED == 0`:
- `libs/ui/src/devtools/devtools.c` is excluded from `liboptics_ui`.
- `<optics/ui/devtools.h>` exposes inline no-op stubs so caller code compiles
  unmodified with zero runtime or binary-size overhead.
- `liboptics_app` compiles out shortcut handling, environment checks, and
  DevTools state wiring.

### 3. Clean break: `<optics/ui/devtools.h>` replaces `<optics/ui/inspector.h>`

`<optics/ui/inspector.h>` and `libs/ui/src/inspect/inspector.c` are deleted.
The replacement `<optics/ui/devtools.h>` defines:

- **Docking & viewport reservation (no forced occlusion)**:
  DevTools supports three dock modes (`optics_ui_devtools_dock : uint32_t`):
  1. `OPTICS_UI_DEVTOOLS_DOCK_RIGHT` (default) — docks to the right edge and
     reserves `root_inset.right` on the `optics_ui` context so the application
     root reflows into the remaining viewport without occlusion.
  2. `OPTICS_UI_DEVTOOLS_DOCK_BOTTOM` — docks to the bottom edge and reserves
     `root_inset.bottom` (switching `Elements` to a side-by-side split).
  3. `OPTICS_UI_DEVTOOLS_DOCK_OVERLAY` — floats over the right edge with an
     analytic drop shadow and zero `root_inset`, preserving exact application
     dimensions when needed.
  An interactive resize edge adjusts `dock_size` live with EW/NS cursor hints.
- **Four structured panels** (`optics_ui_devtools_panel : uint32_t`):
  1. `OPTICS_UI_DEVTOOLS_ELEMENTS` — the live node tree rendered with the
     library's own `optics_ui_tree_view` (indent guides, collapse/expand,
     expanded by default, presented size per row) and a details pane, divided
     by an `optics_ui_split_handle` (stacked in the tall docks, side by side
     in the bottom dock). Details show identity, parent and a11y rows, a Box
     Model (presented `box`, `paint`, and the padding ring around the content
     box), color swatches for `bg`/`fg`, and resolved style. Geometry is the
     last presented snapshot's, since DevTools builds after the application
     and this frame's rects are not arranged yet. The element picker hands
     off through `optics_ui_begin`: while DevTools is armed, a primary press
     outside its subtree is removed from the application's input before any
     widget builds, so picking never presses or activates the target.
  2. `OPTICS_UI_DEVTOOLS_RENDERING` — color-coded zero-damage overlay toggles
     (`Selection`, `Layout Bounds`, `Damage`), 2×2 rendering & text-atlas KPI
     cards, and scrollable damage region list.
  3. `OPTICS_UI_DEVTOOLS_FRAME` — invariant health strip (`ZERO-ALLOC`,
     `OVERFLOW`, `DUP IDS`), 32-frame CPU timing sparkline (with 16.6ms
     reference), Arena and Node Store `optics_ui_progress` gauges, and
     on-demand GPU resident memory.
  4. `OPTICS_UI_DEVTOOLS_INPUT_A11Y` — clickable `focused`/`active` jump
     targets, live modifier pills, keycap trace, live-region announcement
     history ring, and clickable scrollable accessibility tree.
- **Single caller-owned value state** (`optics_ui_devtools_state`):
  Zero-initializable (`optics_ui_devtools_state state = {};`), holding `open`,
  `picking`, `selected`, `panel`, `overlays` (`optics_ui_devtools_overlay_flags`),
  the Elements split extent and collapsed-node set, key-event trace ring, and
  frame-time ring.
- **Versioned host metrics** (`optics_ui_devtools_metrics`):
  Carries leading `uint32_t struct_size`, host-measured `cpu_frame_ms`,
  `gpu_frame_ms`, `draw_commands`, `passes`, `bytes_resident`, `frame_allocs`,
  and `damage` / `damage_count`. Unknown (`0`) fields render as `n/a`.
- **Zero hardcoded keybindings in `liboptics_ui`**:
  `optics_ui_devtools(ui, &opts)` never checks `F12` or any toggle shortcut.
  When `!state->open`, it returns `false` immediately with zero widget
  emission and zero key consumption.
- **Zero-damage visual overlays**:
  `optics_ui_devtools_paint_overlay(ui, state, canvas)` paints enabled overlays
  (selected node box & paint rect, layout bounds wireframes, last-frame damage
  rects) directly onto an `optics_gfx_canvas`. Inside `optics_ui_snapshot_create`
  (`compile_visuals`), if DevTools overlays are active for the frame, the same
  overlay commands are appended into the snapshot's immutable display list
  **after** `optics_ui_end` has already computed UI damage. Thus overlays add
  zero UI nodes, perturb zero UI damage rects, and remain 100% thread-safe
  under ADR-0124 presentation.

### 4. Host activation and platform-idiomatic shortcut (`liboptics_app`)

`optics_app_opts.inspector` (`bool`) is replaced by:

```c
typedef enum optics_app_devtools_mode : uint32_t {
    OPTICS_APP_DEVTOOLS_OFF = 0, /* default: disabled */
    OPTICS_APP_DEVTOOLS_ENV = 1, /* enabled when OPTICS_DEVTOOLS=1 or =open */
    OPTICS_APP_DEVTOOLS_ON  = 2, /* shortcut active immediately */
} optics_app_devtools_mode;
```

Plus runtime control `optics_app_toggle_devtools(void)` so applications can
trigger DevTools from a menu item or command palette.

Platform-idiomatic default shortcut owned exclusively by `liboptics_app`:
- **macOS (`__APPLE__`)**: `Cmd + Option + I` (`OPTICS_WINDOW_MOD_SUPER | OPTICS_WINDOW_MOD_ALT` + `'i'`)
- **Linux / Windows**: `Ctrl + Shift + I` (`OPTICS_WINDOW_MOD_CTRL | OPTICS_WINDOW_MOD_SHIFT` + `'i'`)

`F12` is never bound. When the shortcut fires on its press edge (non-repeat),
`liboptics_app` toggles `devtools.open` and strips the key event before
`opts->build` runs so application shortcuts do not double-fire.

### 5. Verification contracts

- `tests/ui/test_devtools.c` verifies: `optics_ui_devtools` never reacts to
  `F12` or any toggle key; all 4 panels build cleanly; picker selects target
  nodes and excludes the DevTools subtree; `optics_ui_devtools_paint_overlay`
  produces overlay geometry without adding UI nodes or perturbing damage;
  `optics_ui_stats` reports `focused_id`, `active_id`, and text atlas stats.
- `tests/ui/test_zero_alloc.c` verifies that the static `ELEMENTS` panel runs
  allocation-free in steady state.
- `tests/app/test_host_binding.c` verifies: `OFF` ignores shortcuts; `ON`
  toggles on `Ctrl+Shift+I` (`Cmd+Option+I` on macOS), ignores `F12`, consumes
  the key, and feeds measured `cpu_frame_ms` and damage; `ENV` respects
  `OPTICS_DEVTOOLS=1` and `OPTICS_DEVTOOLS=open`.
- A `-Ddevtools=disabled` build verifies clean compile-out with zero dead
  references.

---

## Consequences

### Positive

- Production release builds carry zero DevTools UI code, zero shortcut
  interception, and zero debug surface.
- Native desktop applications no longer lose `F12` to the UI library, and
  macOS users get the native `Cmd+Option+I` shortcut.
- Visual overlays (selection box, paint rect, layout bounds, damage rects)
  work accurately without corrupting the damage model they measure.
- `optics_ui_devtools_state` lets future diagnostics evolve without breaking
  host call sites.

### Negative & Trade-offs

- Clean-break removal of `<optics/ui/inspector.h>`, `optics_ui_inspector`, and
  `optics_app_opts.inspector` requires updating callers (pre-1.0 policy allows
  clean breaks).
- `optics_ui_devtools_state` is a plain struct whose size grows if new fields
  are added; pre-1.0 full-version SONAME gates matching headers.

---

## Rejected Alternatives & Negative Knowledge

### 1. Keep `F12` as a secondary alias alongside `Ctrl+Shift+I`

- **Why considered**: browser muscle memory.
- **Why rejected**: preserving `F12` still hijacks a common desktop shortcut
  and violates single-mechanism KISS. Hosts that genuinely want `F12` can call
  `optics_app_toggle_devtools()` from their own key handler.

### 2. Separate `liboptics_devtools` shared library

- **Why considered**: physical packaging separation.
- **Why rejected**: adds a 6th library to the 5-library topology without
  solving any dependency cycle; a Meson compile-time feature option achieves
  identical zero-overhead release stripping inside the existing topology.

### 3. Multi-window detached DevTools or embedded HTTP/JSON remote server

- **Why considered**: browser DevTools ergonomics.
- **Why rejected**: violates ADR-0174 (no format parsers or network servers in
  core) and doubles window/swapchain complexity. External remote tools can be
  built out-of-tree against the public Introspection ABI.

---

## Links

- Related Standards: [API Design](../dev/standards/api-design.md),
  [Architecture](../dev/standards/architecture.md),
  [ADR Standards](../governance.md#decisions)
- Supersedes: [ADR-0189](0189-introspection-contract-and-runtime-inspector.md)
- Related ADRs: [ADR-0124](0124-dual-thread-ui-and-presentation-pipeline.md),
  [ADR-0143](0143-regional-damage-rect-lists-and-paint-bounds-localization.md),
  [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md),
  [ADR-0191](0191-capability-truth-and-accessibility-parity.md)
- ADR Index: [ADR Index](index.md)
