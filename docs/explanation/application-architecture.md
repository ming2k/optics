# Application Architecture

What goes where, and why? This document explains how an application, the
Optics libraries, and the native GPU backend fit together.

## The Stack

```text
application
  ├── app ── UI in a native window
  │     ├── window ── window, event loop, frame cadence, desktop integration
  │     │     └── gfx
  │     └── ui ── UI state, layout, input, motion, snapshots
  │           ├── text ── text shaping and dynamic atlas
  │           └── gfx canvas
  └── direct rendering
        └── gfx canvas
              ├── CPU framebuffer
              └── Native GPU backend (Vulkan 1.3+ / D3D12 / Metal 4)
```

There are three ways in. `optics_app_run` is a complete application host: a
window, a UI, and optional canvas content underneath it. `optics_window_run` on
its own is a window with gfx content and no UI toolkit, or with a different
UI layer plugged into `<optics/window/host.h>`. `ui` on its own is a headless UI
engine. The content siblings are producers of `gfx` primitives, not alternate
rendering backends.

Linux also exposes Vulkan interop, custom compute and image effects. Compute
can dispatch without a surface or share a frame submission with graphics.
The [browser build](../how-to/render-in-browser.md) ships only `gfx` and
selects CPU or WebGPU at build time.

## Boundary Rules

### The Host Owns the Window

In a `window` application, `window` owns the native OS window (Wayland, Win32,
Cocoa, or Android), event loop, and OS integration, handing the native handle
(`wl_display`+`wl_surface`, `HINSTANCE`+`HWND`, `CAMetalLayer*`, or
`ANativeWindow*`) to `gfx`
through `optics_gfx_surface_native_desc` ([ADR-0212](../adr/0212-native-platform-gpu-backends-and-cross-native-shader-abi.md))
without including any graphics-API header. In a direct Vulkan interop
application, the caller may also supply an external `VkInstance` and
`VkSurfaceKHR` via `<optics/gfx/vulkan.h>`; `gfx` borrows the surface handle
and the host destroys it.

### ui Is Headless

Input reaches `ui` as data. Windowing, portal calls, system theme watching,
and the accessibility bus remain in `window`, which keeps `ui` deterministic
and embeddable.

### window Knows No UI Toolkit

`window` depends on `gfx` only. It folds input into an `optics_window_input`, calls the
UI host's `frame`, and presents the snapshot the host publishes; what the host
is made of is not its concern. `app` is the single place where ui and
window meet, so the binding exists once rather than once per platform backend.

### `gfx` Owns the Frame

Per frame, `gfx` acquires the swapchain image, manages synchronisation,
and provides the command buffer. Modules or the application supply an
`optics_gfx_pass_desc` describing the colour attachments and any depth-stencil view
they want bound. See [ADR-0001](../adr/0001-project-foundations.md).

A caller-owned custom pipeline can supply a depth attachment, `optics_gfx_canvas`
does not need one, and a post-processing pipeline can supply its own colour
attachments without changing `gfx`'s frame core.

### gfx Modules Do Not See Each Other

The canvas, compute, and effect modules all depend on the gfx core but
not on each other. They can be used together in a single frame because each
records into the same `VkCommandBuffer` returned by
`optics_gfx_frame_vk_command_buffer`. The application is the integration point.

### Content and Domain Libraries Feed Draw Primitives

`text` shapes text and feeds `optics_gfx_canvas_draw_glyph_run`;
`<optics/ui/motion.h>` provides closed-form non-divergent motion dynamics inside `ui`
(ADR-0177). `text` links through public `gfx` APIs and remains separately consumable.

### Events Are Reified, Intercepted, Then Folded

`window` reifies each native event — Wayland `wl_pointer`/`wl_touch`, Win32
`WM_*`, Cocoa `NSEvent`, Android `AInputEvent` — into one platform-neutral
`optics_window_event`
(`<optics/window/event.h>`) in arrival order. Before folding the survivors into the
frame's `optics_window_input`, `window` runs the host's optional
`optics_window_opts.on_event` callback, which may drop or rewrite each event.
The UI host receives the folded snapshot in `frame`, and `app` converts it
to `optics_ui_input` for `build`. See [ADR-0107](../adr/0107-iris-pre-lens-event-seam.md).

On Wayland, the v5 pointer reports optional wheel steps before the matching
axis event. The backend uses those steps once on that axis. Without them,
it estimates one notch per ten surface units. Finger and continuous scrolling
use logical pixels. The host sees one scroll event per axis event and can
change its direction or channel before accumulation.

### A View's State Has Three Owners

When a view is replaced, what it held falls into three tiers, and each tier
has exactly one owner. See
[ADR-0198](../adr/0198-retained-state-destructors-and-reachable-routes.md).

| Tier | Examples | Owner | Dies when |
| --- | --- | --- | --- |
| Widget state | hover, scroll offset, text-edit buffer, focus | `ui`, per node | the node is unbuilt past the leave grace (8 frames), or the context is released |
| Screen model | view model, loaded data, in-flight work, per-page images | the host, per route | its route leaves the navigation history |
| Shared caches | glyph atlas, icon masks, decoded images | budgeted caches | the cache evicts it |

**Widget state** needs no host code. A custom widget whose
`optics_ui_node_state` owns a buffer, a gfx object or a handle passes a
release function. `ui` calls it exactly once, before freeing the bytes, on
both death paths: reap and context release.

**Business logic never lives in `ui`.** A navigation scope gives the host two
signals, and they answer different questions:

- `out_changed` says a route left the *screen*. Cancel its in-flight work and
  start a transition, but keep its data: `back()` is one keypress away.
- `out_reachable` lists every route the history can still reach (the current
  route and each back/forward entry). A model whose route is not listed can
  never be shown again without being rebuilt, so dispose it.

The second is a level, not an event: the whole set arrives every frame. The
host reconciles against it rather than reacting to a "route released" edge, so
no command sequence can slip a model past it. That includes a page that
redirects away during the very frame it was first built.

```c
const uint32_t shown = app->route; /* the route on screen last frame */
bool changed = false;
optics_ui_nav_reachable reachable = {};
if (optics_ui_nav_begin(ui, &(optics_ui_nav_opts){
                                .route_count = PAGE_COUNT,
                                .route = &app->route,
                                .out_changed = &changed,
                                .out_reachable = &reachable,
                            })) {
    build_page(ui, app->route, page_model_get_or_create(app, app->route)); /* lazy */
    optics_ui_nav_end(ui);

    if (changed && shown != app->route)
        page_model_cancel_work(app, shown); /* off screen, maybe still in history */

    /* Reconcile only when the scope opened: the report is written by nav_end. */
    for (uint32_t r = 0; r < PAGE_COUNT; r++) {
        bool keep = false;
        for (uint32_t i = 0; i < reachable.count; i++)
            keep |= reachable.routes[i] == r;
        if (!keep)
            page_model_dispose(app, r); /* no-op when route r holds nothing */
    }
}
```

`ui` deliberately does not report the death of a whole navigation scope. A host
that stops building a scope knows it did, and disposes that scope's models
itself.

## Worked Example: Custom Pipeline Content with a 2D HUD

```c
optics_gfx_frame *frame;
optics_gfx_surface_begin_frame(surface, nullptr, &frame);

/* caller-defined pipeline content with a depth attachment */
optics_gfx_pass_attachment att = {
    .view        = VK_NULL_HANDLE,
    .load_op     = OPTICS_GFX_LOAD_CLEAR,
    .store_op    = OPTICS_GFX_STORE_STORE,
    .clear_color = { 0.04f, 0.04f, 0.06f, 1.0f },
};
optics_gfx_pass_depth_attachment depth = {
    .view        = my_depth_view,
    .format      = VK_FORMAT_D32_SFLOAT,
    .load_op     = OPTICS_GFX_LOAD_CLEAR,
    .store_op    = OPTICS_GFX_STORE_DONT_CARE,
    .clear_depth = 1.0f,
};
optics_gfx_pass_desc pass = {
    .type                   = OPTICS_GFX_TYPE_PASS_DESC,
    .color_attachment_count = 1,
    .color_attachments      = &att,
    .depth                  = &depth,
};
optics_gfx_frame_begin_pass(frame, &pass);

/* Bind a caller-defined optics_gfx_graphics_pipeline and record custom draws. */
optics_gfx_graphics_pipeline_bind(frame, &(optics_gfx_graphics_pipeline_bind_opts){
    .pipeline = my_pipeline,
});
VkCommandBuffer cmd = optics_gfx_frame_vk_command_buffer(frame);
vkCmdDraw(cmd, 3, 1, 0, 0);

optics_gfx_frame_end_pass(frame);

/* 2D HUD on top of the rendered content: load instead of clear. */
optics_gfx_canvas_pass_desc hud_pass = OPTICS_GFX_CANVAS_PASS_DESC_INIT;
hud_pass.frame = frame;
optics_gfx_canvas_begin(canvas, &hud_pass);
optics_gfx_canvas_fill_rect_color(canvas, hud_rect, panel_color);
optics_gfx_canvas_end(canvas);

optics_gfx_frame_submit(frame);
optics_gfx_frame_present(frame);
```

`optics_gfx_canvas_begin` with a non-null `clear_color` clears; with `nullptr` it
loads the existing framebuffer content, making the overlay pattern work
naturally.

## The Deliberate Vulkan Interop Seam

`<optics/gfx/core.h>` is graphics-API-agnostic so `text`, `window`, `ui`, and
`app` remain portable across compile-time native GPU backends
([ADR-0212](../adr/0212-native-platform-gpu-backends-and-cross-native-shader-abi.md)).
On Vulkan builds, `<optics/gfx/vulkan.h>` deliberately exposes raw Vulkan
handles without an abstraction layer: `optics_gfx_frame_vk_command_buffer`
returns a raw `VkCommandBuffer`, and `optics_gfx_device_vk_device` returns a
raw `VkDevice`. A module or application can record Vulkan commands between
`optics_gfx_frame_begin_pass` and `optics_gfx_frame_end_pass`.

The modules are not privileged consumers; they use the same public API that an
application can use to build a custom renderer on top of `gfx`. See
[ADR-0001](../adr/0001-project-foundations.md).

## See Also

- [Canvas passes, display lists and caching](rendering-model.md) — the rendering architecture, display lists, and GPU hardware mapping.
- [Vulkan backend](vulkan-backend.md) — the per-frame lifecycle in detail.
- [ADR-0001 — project foundations](../adr/0001-project-foundations.md)
- [ADR-0002 — per-module device state](../adr/0002-per-module-device-state.md)
- [ADR-0023 — unified monorepo build](../adr/0023-unified-monorepo-build.md)
- [ADR-0107 — the pre-ui event seam](../adr/0107-iris-pre-lens-event-seam.md)
