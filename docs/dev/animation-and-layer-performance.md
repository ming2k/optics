# Animation, Opacity, and Layer Performance Know-How

Engineering know-how and root-cause patterns for high-refresh (60Hz/120Hz/144Hz) UI fade animations, straight sRGB color pipelines, Vulkan offscreen layer passes, and GPU text recording across `ui`, `gfx`, and `text` (see [ADR-0109](../adr/0109-premultiplied-command-opacity-scissor-bounded-layers-and-glyph-run-batching.md) and [ADR-0211](../adr/0211-straight-srgb-color-contract-and-linear-premultiplication.md)).

## 1. Core Architectural Invariants

1. **Command-Level Opacity Over Per-Node Offscreen Layers (`ui`)**:
   - `optics_ui_set_opacity` stamps `ui->opacity` onto every node allocated while the scope is active (`optics_ui__store_touch` in `libs/ui/src/store/store.c`).
   - During `optics_ui__compile_node_body` (`libs/ui/src/render/replay.c`) and `compile_ghost_node` (`libs/ui/src/render/ghost.c`), node opacity must be passed directly into `optics_ui__compile_commands(..., n->opacity)` rather than wrapping every individual `optics_ui_node` in `optics_gfx_encoder_save_layer` / `optics_gfx_encoder_restore`.
   - Wrapping each node in `save_layer` turns a 200-node panel fade into 200 separate offscreen `RGBA16_SFLOAT` render-pass interruptions, clears, pipeline barriers, and full-screen composite draws per frame (~30 GB/frame at 4K).

2. **Straight sRGB Color Contract (`optics_gfx_color`) & Linear Premultiplication**:
   - `optics_gfx_color` stores straight (unpremultiplied) sRGB channels (`0xAARRGGBB`, linear alpha in `A`, full-precision sRGB in `R, G, B`). Textures, surfaces, and framebuffers remain premultiplied.
   - Both the Vulkan shaders (`optics_gfx_decode_straight_srgb` in `canvas_color.slang`) and the CPU rasterizer (`optics_gfx_color_to_linear` in `color.c`) decode straight sRGB directly and premultiply in linear light (`srgb_to_linear(rgb) * a`), with no `1 / a` division — eliminating low-alpha quantization flicker during hover and fade transitions.
   - Opacity modulation (`optics_ui__opacity_color`, `optics_ui__color_alpha`, `canvas_scale_color_alpha`, and Rust `Color::with_alpha`) scales only the alpha byte while preserving straight RGB verbatim (canonicalizing `a == 0` to `0x00000000`).
   - Color interpolation (`optics_ui__lerp_color` and Rust `Color::lerp`) interpolates in premultiplied linear light via `optics_gfx_color_to_linear` / `optics_gfx_color_from_linear` so fades to/from transparent never fringe through dark or wrong-hue midpoints.

3. **Bounded `save_layer` Offscreen Passes (`gfx`)**:
   - When an explicit `optics_gfx_canvas_save_layer` is invoked on the Vulkan backend (`libs/gfx/src/canvas/backend_vk.c`), the offscreen `RGBA16_SFLOAT` pass restricts its `optics_gfx_pass_desc` (`render_offset_x`, `render_offset_y`, `width`, `height`) to the intersection of the layer `bounds` and the active scissor (`layer->area`), and `vk_restore_layer` composites only that `layer->area` sub-rectangle.
   - `bounds` passed to `optics_gfx_canvas_save_layer` are authoritative in both CPU and Vulkan backends ([ADR-0190](../adr/0190-layer-composition-bounded-layers-and-transient-surfaces.md)): they bound both the backing allocation and the clip region.

4. **GPU Glyph Run Batching (`text`)**:
   - In `draw_layout_pass` (`libs/text/src/layout.c`), flushing `optics_gfx_encoder_draw_glyph_run` before `txt_glyph_get` is only required on device-less CPU canvases (`!t->atlas`) where `run.host_coverage` points into mutable host memory that an `atlas_clear` could overwrite in place.
   - On GPU canvases (`t->atlas != nullptr`), glyph quads must accumulate up to `TEXT_RUN_BATCH` (256 quads) per `OPTICS_GFX_CMD_DRAW_GLYPH_RUN` command.

---

## 2. Diagnostic Recipe

| Symptom | Root-Cause Location | Verification / Check |
|---------|---------------------|----------------------|
| Severe frame drops / GPU bandwidth saturation whenever a panel or HUD fades (`0 < opacity < 1`) | Per-node `optics_gfx_encoder_save_layer` emission in `replay.c` or unbounded full-screen `vk_save_layer` in `backend_vk.c` | Inspect `optics_gfx_canvas_get_plan_stats(canvas).pass_count` during fade frames; an entire UI snapshot should execute in 1 pass unless explicit group layers are requested. |
| Semi-transparent hover or fade flickers / drops luminance at low alpha | Premultiplied 8-bit sRGB rounding (`rgb / a` amplification) or mismatched shader decode path | Check `test_math.c`, `test_canvas_cpu.c`, and `test_canvas_render.c`: low-alpha ramps must produce strictly monotonic linear luminance and framebuffer pixels; `optics_ui__opacity_color(optics_gfx_color_rgba(r, g, b, 255), 0.5f)` must preserve straight RGB and equal `optics_gfx_color_rgba(r, g, b, 128)`. |
| High CPU command overhead on text-heavy screens | `draw_layout_pass` flushing `optics_gfx_encoder_draw_glyph_run` per character when `t->atlas != nullptr` | Verify `if (encoder && !t->atlas && n > 0)` guard in `libs/text/src/layout.c`. |
