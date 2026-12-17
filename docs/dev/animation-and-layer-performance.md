# Animation, Opacity, and Layer Performance Know-How

Engineering know-how and root-cause patterns for high-refresh (60Hz/120Hz/144Hz) UI fade animations, premultiplied sRGB color pipelines, Vulkan offscreen layer passes, and GPU text recording across `ui`, `gfx`, and `text` (see [ADR-0109](../adr/0109-premultiplied-command-opacity-scissor-bounded-layers-and-glyph-run-batching.md)).

## 1. Core Architectural Invariants

1. **Command-Level Opacity Over Per-Node Offscreen Layers (`ui`)**:
   - `optics_ui_set_opacity` stamps `ui->opacity` onto every node allocated while the scope is active (`optics_ui__store_touch` in `libs/ui/src/store/store.c`).
   - During `optics_ui__compile_node_body` (`libs/ui/src/render/replay.c`) and `compile_ghost_node` (`libs/ui/src/render/ghost.c`), node opacity must be passed directly into `optics_ui__compile_commands(..., n->opacity)` rather than wrapping every individual `optics_ui_node` in `optics_gfx_encoder_save_layer` / `optics_gfx_encoder_restore`.
   - Wrapping each node in `save_layer` turns a 200-node panel fade into 200 separate offscreen `RGBA16_SFLOAT` render-pass interruptions, clears, pipeline barriers, and full-screen composite draws per frame (~30 GB/frame at 4K).

2. **Premultiplied sRGB Scaling Invariant (`R, G, B <= A`)**:
   - `optics_gfx_color` stores premultiplied sRGB channels (`0xAARRGGBB` where `R, G, B` are already multiplied by `A / 255`).
   - Both the Vulkan vertex shader (`optics_gfx_decode_premul_srgb` in `canvas_color.slang`) and the CPU rasterizer (`optics_gfx_color_to_linear` in `color.c`) un-premultiply by dividing `rgb / a` before applying the sRGB-to-linear transfer function, then re-multiply by `a`.
   - Therefore, any opacity modulation helper (`optics_ui__opacity_color`) **must scale all four channels (`A, R, G, B`) proportionally by `opacity`**. Scaling only the `A` byte leaves `R, G, B > A`, which causes `rgb / a > 1.0` during linear decoding and produces severe additive highlight blowout.
   - Similarly, `optics_gfx::Color::with_alpha(a)` (re-exported by `optics_ui`) in Rust bindings must un-premultiply non-opaque colors (`0 < a0 < 255`) before re-premultiplying with the new alpha `a`.

3. **Bounded `save_layer` Offscreen Passes (`gfx`)**:
   - When an explicit `optics_gfx_canvas_save_layer` is invoked on the Vulkan backend (`libs/gfx/src/canvas/backend_vk.c`), the offscreen `RGBA16_SFLOAT` pass restricts its `optics_gfx_pass_desc` (`render_offset_x`, `render_offset_y`, `width`, `height`) to the intersection of the layer `bounds` and the active scissor (`layer->area`), and `vk_restore_layer` composites only that `layer->area` sub-rectangle.
   - `bounds` passed to `optics_gfx_canvas_save_layer` are authoritative in both CPU and Vulkan backends ([ADR-0190](../adr/0190-layer-composition-bounded-layers-and-transient-surfaces.md)): they bound both the backing allocation and the clip region.

4. **GPU Glyph Run Batching (`text`)**:
   - In `draw_layout_pass` (`libs/text/src/layout.c`), flushing `optics_gfx_encoder_draw_glyph_run` before `txt_glyph_get` is only required on device-less CPU canvases (`!t->atlas`) where `run.host_coverage` points into mutable host memory that an `atlas_clear` could overwrite in place.
   - On GPU canvases (`t->atlas != NULL`), glyph quads must accumulate up to `TEXT_RUN_BATCH` (256 quads) per `OPTICS_GFX_CMD_DRAW_GLYPH_RUN` command.

---

## 2. Diagnostic Recipe

| Symptom | Root-Cause Location | Verification / Check |
|---------|---------------------|----------------------|
| Severe frame drops / GPU bandwidth saturation whenever a panel or HUD fades (`0 < opacity < 1`) | Per-node `optics_gfx_encoder_save_layer` emission in `replay.c` or unbounded full-screen `vk_save_layer` in `backend_vk.c` | Inspect `optics_gfx_canvas_get_plan_stats(canvas).pass_count` during fade frames; an entire UI snapshot should execute in 1 pass unless explicit group layers are requested. |
| Semi-transparent text, icons, or surfaces glow overly bright / blow out mid-fade | `optics_ui__opacity_color` or `Color::with_alpha` scaling only `A` instead of all 4 premultiplied channels `(A, R, G, B)` | Check `test_opacity.c`: `optics_ui__opacity_color(optics_gfx_color_rgba_premul(r, g, b, 255), 0.5f)` must equal `optics_gfx_color_rgba_premul(r, g, b, 128)`. |
| High CPU command overhead on text-heavy screens | `draw_layout_pass` flushing `optics_gfx_encoder_draw_glyph_run` per character when `t->atlas != nullptr` | Verify `if (encoder && !t->atlas && n > 0)` guard in `libs/text/src/layout.c`. |
