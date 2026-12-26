# Inspect and Debug a UI

Optics ships an in-process runtime DevTools instrument (`<optics/ui/devtools.h>`) built on top of a permanent public introspection ABI (`<optics/ui.h>`), specified in [ADR-0195](../adr/0195-runtime-devtools-architecture-and-gating.md).

- **Compile-time gated**: governed by Meson's `-Ddevtools=auto|enabled|disabled` option (`auto` enables DevTools in debug builds and compiles them out completely in release builds).
- **Dockable & resizable**: defaults to **Right** dock (reserving viewport space so DevTools never occludes the application), with one-click switching to **Bottom** (side-by-side split) or **Float** (overlay with drop shadow) and interactive edge dragging.
- **Headless and zero-keybinding in `liboptics_ui`**: `optics_ui_devtools()` never hardcodes `F12` or any toggle shortcut. Activation belongs strictly to the host (`liboptics_app`).
- **Zero-damage visual overlays**: selection boxes, layout bounds, and damage rects are painted outside the UI node tree (baked into the snapshot display list after `optics_ui_end`, or drawn via `optics_ui_devtools_paint_overlay`), adding zero UI nodes and perturbing zero UI damage.

---

## 1. Enable DevTools in `liboptics_app`

Set `.devtools` in `optics_app_opts` (`OPTICS_APP_DEVTOOLS_OFF` by default):

```c
#include <optics/app.h>

int main(void) {
    const optics_app_opts opts = {
        .title = "My App",
        .width = 1280,
        .height = 800,
        .build = build_ui,
        .devtools = OPTICS_APP_DEVTOOLS_ENV, /* or OPTICS_APP_DEVTOOLS_ON */
    };
    return optics_app_run(&opts);
}
```

Activation modes:

- `OPTICS_APP_DEVTOOLS_OFF` (default): completely disabled.
- `OPTICS_APP_DEVTOOLS_ENV`: active only when `OPTICS_DEVTOOLS=1` (shortcut enabled) or `OPTICS_DEVTOOLS=open` (starts open).
- `OPTICS_APP_DEVTOOLS_ON`: platform shortcut active immediately (`Ctrl+Shift+I` on Linux/Windows, `Cmd+Option+I` on macOS).

Hosts can also trigger DevTools from a menu item or command palette via `optics_app_toggle_devtools()`.

To try it immediately, run `./build/examples/showcase/widget_gallery` and press `Ctrl+Shift+I` (or `Cmd+Option+I` on macOS) — see [Run and Explore Examples](run-and-explore-examples.md).

---

## 2. Panels, Element Picker, and Visual Overlays

### Element Picker

Click **`pick`** in the DevTools title bar to arm the picker, then click any application widget:

- The next primary mouse press queries `optics_ui_node_at(ui, cursor)`, selects the topmost hit node in presented paint order, and disarms the picker.
- The press is taken from the application, so the picked widget is never pressed or activated.
- Hits inside DevTools' own subtree are ignored so it cannot select itself; `Esc` cancels the picker.
- The picked node's collapsed ancestors re-expand so it is visible in the tree.
- Picking switches to **Elements** and focuses the tree. While the tree has focus, `Up`/`Down`/`Home`/`End` walk visible rows (scrolling them into view), `Left` collapses or steps to the parent, `Right` expands or steps into the first child.
- Collapsing an ancestor of the selection moves the selection to that ancestor.

### Four Orthogonal Panels

| Panel | Contents | Notes |
| :--- | :--- | :--- |
| **Elements** | Collapsible node tree (expanded by default, indent guides, presented size per row, keyboard navigation) above a details pane (`id`, `band`, `phase`, `parent`, `children`, box model with `box`, `paint` and padding, on-demand resolved style, accessibility role/name). Drag the divider between them to resize. | Tree + details live in one view (no tab ping-ponging). Geometry is from the last presented frame. Resolved style is captured on demand for the selected node only (one-frame warmup). |
| **Rendering** | Zero-damage visual overlay toggles (**Selection box / paint**, **Layout bounds**, **Damage rects**), draw/pass counters, `liboptics_text` glyph atlas stats (`glyphs`, `pages`, `uploads`), and host damage rect regions. | Overlays are emitted outside the UI node tree after damage resolution. |
| **Frame** | Host `cpu_frame_ms` (with rolling peak), `gpu_frame_ms`, steady-state heap allocation watchdog (`frame_allocs`), GPU resident bytes, and live `optics_ui_stats` (`live_nodes`, `arena_used`, `generation`, `overflowed`, `duplicate_ids`). | Any unknown (`0`) host metric displays as `n/a`. |
| **Input & A11y** | Live `focused_id`, `active_id`, `open_overlays`, cursor/modifier state, pending announcement count, recent key-press trace ring, and `optics_ui_accessibility_walk` semantic tree. | Shows recent key presses with generation and modifiers. |

---

## 3. Integrate in a Custom Host (Without `liboptics_app`)

Keep a single zero-initialized `optics_ui_devtools_state` in your host struct, toggle `state.open` from your own shortcut or UI action, and call `optics_ui_devtools` **after** your application build and **before** `optics_ui_end`:

```c
#include <optics/ui.h>
#include <optics/ui/devtools.h>

typedef struct host_state {
    optics_ui_devtools_state devtools;
    optics_gfx_rect last_damage[OPTICS_UI_DAMAGE_RECTS_CAPACITY];
    uint32_t last_damage_count;
    bool have_damage;
    float last_cpu_ms;
    float last_gpu_ms;
} host_state;

static void build_frame(optics_ui *ui, const optics_ui_input *in, host_state *host) {
    optics_ui_begin(ui, in);

    build_application_ui(ui, in, host);

    const optics_ui_devtools_metrics metrics = {
        .struct_size = (uint32_t)sizeof(optics_ui_devtools_metrics),
        .cpu_frame_ms = host->last_cpu_ms,
        .gpu_frame_ms = host->last_gpu_ms,
        .damage = host->have_damage ? host->last_damage : nullptr,
        .damage_count = host->last_damage_count,
    };
    (void)optics_ui_devtools(
        ui, &(optics_ui_devtools_opts){
                .id = "host_devtools",
                .state = &host->devtools,
                .metrics = &metrics,
            });

    optics_ui_end(ui);

    /* Copy damage after optics_ui_end so the next build and overlays can use it. */
    const uint32_t n = optics_ui_damage_rects(
        ui, &(optics_ui_damage_opts){
                .rects = host->last_damage,
                .capacity = OPTICS_UI_DAMAGE_RECTS_CAPACITY,
            });
    host->last_damage_count =
        n < OPTICS_UI_DAMAGE_RECTS_CAPACITY ? n : OPTICS_UI_DAMAGE_RECTS_CAPACITY;
    host->have_damage = true;
}
```

If your host submits directly to an `optics_gfx_canvas` without `optics_ui_snapshot_create`/`optics_ui_snapshot_submit`, call `optics_ui_devtools_paint_overlay(ui, &host->devtools, canvas)` after UI replay to draw enabled visual overlays.

---

## 4. Query the Introspection API Programmatically

The public introspection accessors in `<optics/ui.h>` are always compiled into every build (including release builds with `-Ddevtools=disabled`) for diagnostics, accessibility, and automated UI tests (see [Symbol Reference](../reference/symbols.md) and [API Reference](../reference/api.md)):

```c
optics_ui_stats stats = {};
if (optics_ui_get_stats(ui, &stats)) {
    /* stats.live_nodes, stats.arena_used, stats.damage_rects,
     * stats.focused_id, stats.active_id, stats.text_glyphs, stats.overflowed */
}

/* Hit-test the last presented snapshot in logical UI coordinates. */
optics_ui_node *hit = optics_ui_node_at(ui, (optics_gfx_point){120.0f, 48.0f});
if (hit != nullptr) {
    const optics_gfx_rect box = optics_ui_node_bounds(hit);
    const optics_gfx_rect paint = optics_ui_node_paint_rect(hit);
    const optics_ui_band band = optics_ui_node_band(hit);
    const uint32_t children = optics_ui_node_child_count(hit);

    optics_ui_semantics sem = {};
    const bool has_a11y = optics_ui_node_semantics(hit, &sem);

    optics_ui_node_style_info style = {};
    const bool has_style = optics_ui_node_style(hit, &style);
    (void)box;
    (void)paint;
    (void)band;
    (void)children;
    (void)has_a11y;
    (void)has_style;
}
```

---

## 5. Contracts and Boundaries

- **Compile-time stripping**: Release builds (`-Ddevtools=auto` with `debug=false`, or `-Ddevtools=disabled`) omit the DevTools implementation and resolve `optics_ui_devtools()` to a zero-cost inline no-op.
- **One-frame snapshot latency**: `optics_ui_node_at` queries the last activated snapshot (matching interaction hit-testing). Before the first present it returns `nullptr`.
- **On-demand style probe**: Resolved style is not stored per node. `optics_ui_node_style` only succeeds for the single node probed on the previous build while DevTools is open; all other nodes return `false` and pay zero overhead.
- **Steady-state allocation**: Static panels (**Elements**, **Rendering**, **Input & A11y** with a fixed selection) allocate no heap memory in steady state (`tests/ui/test_zero_alloc.c`). The **Frame** panel is outside that claim because its changing numeric labels populate the text layout cache.
