# API Reference

Version-agnostic description of how the current `gfx` public API is shaped.
The installed headers and [symbol reference](symbols.md) are the canonical
lookup surfaces for this checkout.

## Headers

| Header                | Always available | Contents                                                              |
|-----------------------|------------------|-----------------------------------------------------------------------|
| `<optics/gfx.h>`       | Yes              | Target-specific umbrella.                                 |
| `<optics/gfx/core.h>`       | Yes              | Device, surface (incl. native surface descriptor), frame, buffer, sampled image, sampler, bindless handles, allocator, logger, results, version. |
| `<optics/gfx/math.h>`       | Yes              | Vector, matrix, quaternion, colour, corner radii, arena. No Vulkan dependency. |
| `<optics/gfx/curve.h>`      | Yes              | Analytic Bézier curve kernel (reduction, inflections, offset, winding). |
| `<optics/gfx/sdf.h>`        | Yes              | Analytic signed distance fields (`circle`, per-corner `rrect`/squircle) and derivatives. |
| `<optics/gfx/vulkan.h>` | Linux              | Raw Vulkan interop handle accessors, graphics pipeline, pass, one-shot submission. |
| `<optics/gfx/canvas.h>`     | Yes              | Canvas passes, geometry, brushes, glyph runs and display lists.                    |
| `<optics/gfx/canvas_helpers.h>` | Yes | Inline shape, path and image helpers over `optics_gfx_canvas_draw_geometry`. |
| `<optics/gfx/canvas_cpu.h>` | Yes              | Headless software (CPU) canvas: `optics_gfx_canvas_create (CPU backend)`, pixel readback. No Vulkan. |
| `<optics/gfx/dmabuf.h>`     | Linux | Linux dma-buf import into sampled `optics_gfx_image` objects.            |
| `<optics/gfx/shader_abi.h>` | Yes (preprocessor-only) | The shader-visible bindless and push-constant ABI: `OPTICS_GFX_SHADER_ABI`, the four set-0 binding numbers, the handle mask/shift, and `OPTICS_GFX_SHADER_PUSH_CONSTANT_BYTES` (160). Usable from C, C++, GLSL, HLSL, or Slang (ADR-0210). |
| `<optics/gfx/compute.h>` | Linux              | Compute pipeline + dispatch (consumes Vulkan 1.3 SPIR-V directly). |
| `<optics/gfx/effect.h>` | Linux              | Image-domain effects (blur, shadow). See [effect reference](effect.md). |
| `<optics/text.h>`     | Iff `-Dtext=true`   | Sibling library: shaping, glyph atlas, text measure/draw.          |
| `<optics/ui.h>` | Iff `OPTICS_HAVE_UI` | Immediate-mode UI, layout, widget, introspection, and snapshot surface. |
| `<optics/ui/motion.h>` | Iff `OPTICS_HAVE_UI` | Header-only closed-form spring, easing, and hysteresis vocabulary (included by `<optics/ui.h>`; standalone-includable). |
| `<optics/ui/devtools.h>` | Iff `OPTICS_HAVE_UI` | Compile-time-gated runtime DevTools drawer (Elements, Rendering, Frame, Input & A11y), zero-damage visual overlays, and versioned host metrics contract (ADR-0195). See [Inspect and Debug a UI](../how-to/inspect-ui.md). |
| `<optics/window.h>` | Desktop | Native window shell, event pump and desktop integration. |
| `<optics/window/headless.h>` | Desktop | Portable headless window session (`optics_window_headless_*`) for CPU or offscreen Vulkan rendering, event injection, pixel readback, and accessibility tree queries without a display server. |
| `<optics/app.h>` | Iff `OPTICS_HAVE_APP` | Application shell joining `window` and `ui`, including `optics_app_headless_*` headless sessions. |

`<optics/optics.h>` exposes optional layers only when `optics.pc` supplies the
matching `-DOPTICS_HAVE_<MODULE>=1` compile definition. Header presence on the
host is not feature detection; see [ADR-0164](../adr/0164-umbrella-feature-detection-flags.md).

`ui` and `app` require `text`. Disabling `text` removes the UI stack from the
build rather than leaving unresolved symbols behind. `window` depends on `gfx`
only on desktop. The [WASI profile](../how-to/render-in-browser.md) builds gfx alone.

`<optics/gfx/core.h>` and `<optics/gfx/math.h>` do **not** include `<vulkan/vulkan.h>`.
Include `<optics/gfx/vulkan.h>` at the seam where you hand gfx a `VkSurfaceKHR`
or pull a raw `VkCommandBuffer` back.

## Object model

| Pattern              | Applied to                                                                                  |
|----------------------|---------------------------------------------------------------------------------------------|
| Opaque pointer       | `optics_gfx_device`, `optics_gfx_surface`, `optics_gfx_frame`, `optics_gfx_buffer`, `optics_gfx_target`, `optics_gfx_image`, `optics_gfx_canvas`, `optics_gfx_path`, `optics_gfx_sampler`, `optics_gfx_graphics_pipeline`, `optics_gfx_compute_pipeline`. Never dereferenced by the caller. |
| Atomic refcount      | Resources with a matching `_retain` and `_release` pair. `_retain` is `[[nodiscard]]` and returns the same pointer; `_release` is null-safe.  |
| Value type           | `optics_gfx_vec2/3/4`, `optics_gfx_mat3x2`, `optics_gfx_mat4`, `optics_gfx_quat`, `optics_gfx_color`, `optics_gfx_point`, `optics_gfx_corner_radii`, `optics_gfx_rect`, `optics_gfx_brush`, `optics_gfx_geometry`. Pass by value; live on the stack or in a `optics_gfx_arena`. |
| Arena-owned          | `optics_gfx_path`. Reset/destroy the arena to free; no per-element release. |

## Resource lifecycle

### Refcounted resources

Heavy resources are refcounted with atomic counters. The conventions:

- `_create` returns a fresh handle at refcount 1.
- `_retain(handle)` increments the count and returns the same handle.
  Marked `[[nodiscard]]` so the additional reference can't be silently
  discarded.
- `_release(handle)` decrements and destroys when the count hits zero.
  Null-safe.

### Descriptor ownership

Ownership depends on the field and the outcome of the constructor.

| Descriptor field | Caller responsibility |
|---|---|
| `optics_gfx_canvas_desc.surface` | A GPU canvas retains the surface until canvas destruction. The caller may release its own reference after successful creation. |
| `optics_gfx_surface_desc.vk_surface_khr` | The caller owns this Vulkan handle and keeps it alive through surface destruction. |
| `optics_gfx_surface_native_desc` | Keep the OS window or layer alive. The backend owns the presentation resources it creates (ADR-0212). |
| `optics_gfx_image_desc.initial_data` | Supply readable bytes through the creation call. |
| `optics_gfx_dmabuf_image_desc` | Ownership of the plane and supplied acquire-sync file descriptors transfers to gfx only when import returns `OPTICS_GFX_OK`. On failure the caller still owns them. |

### Recording and replay

The inline helpers in `<optics/gfx/canvas_helpers.h>` consume path and style
arguments during the call. A cached canvas segment retains its images and
custom samplers for the segment lifetime. Host glyph coverage has a separate
borrowing and generation contract in `<optics/gfx/canvas.h>`.

| Call | Inputs |
|---|---|
| `optics_gfx_canvas_fill_path(c, path, rule, brush)` | Path and fill rule with a brush |
| `optics_gfx_canvas_stroke_path(c, path, stroke, brush)` | Path and stroke style with a brush |
| `optics_gfx_canvas_fill_rect(c, rect, brush)` | Rectangle and brush |
| `optics_gfx_canvas_draw_image(c, image, dst, style)` | Image with destination rectangle and image style |
| `optics_gfx_canvas_draw_image_sampled(c, image, sampler, dst, style)` | Image with an explicit sampler |

For raw Vulkan recording with `optics_gfx_compute_dispatch(opts)`, push
constant bytes are consumed during recording. Keep the pipeline and all
referenced GPU resources alive until the submitted work completes.

### GPU completion

On desktop, check the result of `optics_gfx_device_wait_idle(device)`
before relying on completion. Only `OPTICS_GFX_OK` confirms that the device
finished the previously submitted work. Rust callers use `device.wait_idle()?`.

WebGPU copies the command bytes during submission. The host can release
the recording resources after presentation, while the browser retains its
queued GPU work. Synchronous waits return `OPTICS_GFX_ERROR_UNSUPPORTED`.
Use `await gpu.idle()` for completion or `await gpu.readPixels(token)` for
a snapshot. Neither operation establishes when the browser displayed a frame.
Release the surface before unregistering its canvas token.

### ui frame references

ui calls that embed a host gfx object in the frame's draw commands take
**their own reference** for as long as those commands live (ADR-0181):
from the call until the next `optics_ui_begin`, or `optics_ui_release`.
That span covers `optics_ui_end` and the `optics_ui_snapshot_create` that
compiles the frame; the compiled snapshot then holds its own references.
The caller may drop its reference as soon as the call returns.

| Call                                         | Retained for the frame |
|----------------------------------------------|------------------------|
| `optics_ui_viewport(ui, &{.list = ...})`     | `list`                 |
| `optics_ui_image(ui, &{.image = ...})`       | `image`                |
| `optics_ui_button(ui, &{.image = ...})`      | `image`                |

Strings take the same frame lifetime by copy rather than by reference:
widget text and `optics_ui_set_text_context`'s UTF-8 slice are copied into
the per-frame arena. On arena exhaustion the copy is dropped (the frame
raises `OPTICS_UI_OVERFLOW_ARENA` in `optics_ui_stats.overflow`) and is never
handed on truncated.

The references live in an arena-backed ledger, so a steady-state frame
retains and releases them without touching the heap
(`tests/ui/test_zero_alloc.c`).

### Arena boundary

`optics_gfx_path` is allocated inside an `optics_gfx_arena`. Its lifetime is the
arena's lifetime; freeing the arena (`optics_gfx_arena_deinit`) or resetting it
(`optics_gfx_arena_reset`) invalidates every pointer previously returned.
(`optics_gfx_brush` and `optics_gfx_geometry` are plain stack value structs.)

**Passing a stale `optics_gfx_path*` into any canvas call after its arena
has been reset or destroyed is undefined behaviour.** Common safe
pattern: build paths into a frame-local arena, submit the frame, then
reset the arena for the next frame.

## Execution model

gfx supports both immediate target-driven execution and pure CPU command
encoding with immutable publication (ADR-0089 through ADR-0094):

1. **Draw merging** (automatic): consecutive canvas submits with an
   identical pipeline, scissor, and push constants can merge into a single
   draw, so `recorded_draws <= submit_calls`
   (`optics_gfx_canvas_recorded_draws` / `optics_gfx_canvas_submit_calls` report
   both).
2. **Immutable DisplayLists & Encoder** (ADR-0089, ADR-0090): `optics_gfx_encoder`
   records on the CPU. Call `optics_gfx_encoder_finish` once and destroy the
   encoder after success or failure. A published list owns the command
   buffer, copied paths, glyph quads and host coverage. It snapshots image
   content and retains samplers. Supply borrowed dma-buf images through
   dynamic input slots at submission. The canvas retains the supplied
   image for the frame.

   [Display list serialization](../adr/0157-display-list-serialization-protocol.md)
   uses little-endian fields and caller-assigned resource IDs. The writer
   emits version 2 for geometry and version 3 when a rounded-rectangle
   shadow is present. The reader accepts both versions and checks command
   boundaries and glyph coverage sizes before publishing a list.
3. **Algebraic Geometry x Brush Model** (ADR-0091, ADR-0175): Primitives are expressed
   strictly as the orthogonal product `optics_gfx_geometry` $\times$ `optics_gfx_brush`
   dispatched via `optics_gfx_canvas_draw_geometry`. Geometries support Rect, unified
   per-corner RRect / G2 continuous-curvature squircle (`optics_gfx_path_add_rrect`),
   Circle, Line, and Path.
4. **Rounded-rectangle shadows**: `optics_gfx_canvas_draw_rrect_shadow` draws
   an analytic Gaussian shadow on CPU and Vulkan canvases.
   `optics_gfx_encoder_draw_rrect_shadow` records the same operation for replay.
   Both take `optics_gfx_rrect_shadow_opts` with per-corner radii, curvature,
   offset, blur, spread, and a straight sRGB colour (`optics_gfx_color`,
   [ADR-0211](../adr/0211-straight-srgb-color-contract-and-linear-premultiplication.md)). The caster masks the
   shadow interior, with antialiasing along its boundary. Non-positive blur
   or zero alpha disables the shadow. Serializing a list with a shadow
   command writes DisplayList format v3. Other lists still write v2, and
   the reader accepts both versions.
5. **Opacity Groups (`save_layer`)** (ADR-0091): `optics_gfx_canvas_save_layer` and
   `optics_gfx_encoder_save_layer` allocate isolated compositing layers. Subtree draws
   render in isolation and are composed back into parent targets with layer
   opacity and premultiplied SRC_OVER upon `restore`, eliminating double-blending
   artifacts on overlapping child elements.
6. **Deferred uploads** (automatic): `optics_gfx_uploads_begin`/`flush`
   accumulate buffer/image copies into one queue submission that is
   ordered before every later batch on the same queue (ADR-0022).
7. **Rust Session Lifetimes** (ADR-0093): `Canvas::begin_session` returns an
   exclusive `CanvasSession<'canvas, 'target, T>` that holds a mutable borrow
   of the target and canvas, statically preventing concurrent mutation,
   presentation, or reference escape during recording. Safe targets implement
   sealed `AsTarget`.

| Layer              | What happens on each call                                                |
|--------------------|--------------------------------------------------------------------------|
| `optics_gfx_encoder_*`   | CPU-only stream recording with owned transitive payload cloning. No GPU device required. |
| `optics_gfx_canvas_draw_geometry` | Direct dispatch of orthogonal Geometry x Brush primitive (ADR-0091). |
| `optics_gfx_canvas_save_layer` | Pushes an isolated layer buffer for group opacity compositing. |
| `optics_gfx_canvas_submit_display_list` | Unpacks and executes an immutable `optics_gfx_display_list`. |
| `optics_gfx_canvas_*`    | Evaluates analytic SDFs or tiled analytic coverage, writes draw data into the frame's transient ring, and records Vulkan commands against the active pipeline. |
| `optics_gfx_compute_dispatch` | Records `vkCmdBindPipeline` + bindless set + push constants + `vkCmdDispatch`. |
| `optics_gfx_compute_submit` | Queues one or more compute dispatches with dependencies between them on the same device. |
| `optics_gfx_graphics_pipeline_bind` | Records `vkCmdBindPipeline` + bindless set + push constants. |

Pipeline-bound state is cached per-canvas / per-pass so an identical
paint kind drawn N times in a row costs one `vkCmdBindPipeline`; with
unchanged scissor/push constants those draws also merge (see the
execution model above), so a run of like paints is one `vkCmdDraw`.

Recording is bounded by `optics_gfx_surface_begin_frame` → `optics_gfx_frame_submit`.
The frame's command buffer is reset (pool-level) at the start of
every frame, so per-frame allocations and recorded commands do not
accumulate across frames.

### Frame damage

A frame may describe what changed through `optics_gfx_frame_begin_desc.damage`
and `damage_full` (ADR-0155). The two fields are an explicit verdict:

- `damage_full = true` means the whole extent changed or could not be
  localized. `OPTICS_GFX_FRAME_BEGIN_DESC_INIT` defaults to this conservative
  value; a `NULL` desc means the same.
- `damage_full = false` with a non-empty `damage` set is a localized
  change. The array is borrowed only for the `begin_frame` call.
- `damage_full = false` with an empty set is a real no-change frame (pacing
  or capture), not a full repaint.

`optics_gfx_frame_repaint_scope()` returns the pixels the acquired image must
paint, combining the current damage with history the image missed. On a
windowed content-backed surface the engine repairs history internally and
returns only the current damage. The result is copied into the caller's
rectangle buffer; the frame retains no borrow.

`optics_gfx_surface_scanout_damage()` answers a different question: what has the
display not seen since the most recent successful present? It includes
submitted-but-abandoned frames and is independent of the next image
acquired. Use it for KMS/scanout hints, not as a Canvas pass scope.

`optics_gfx_surface_invalidate_damage()` forgets the history after a VT switch or
backend takeover; the next frame repaints in full. Image-history lookup must
key on `optics_gfx_frame_image_index()`, not the frame-in-flight slot returned by
`optics_gfx_frame_index()`.

Multi-pass image dependencies, reverse ROI, forward damage, and target
lifetimes are planned through gfx's RenderPlan compiler (ADR-0089 / ADR-0092),
replacing external graph planning with a single dependency-driven execution path.

### The frame's target (ADR-0200)

`optics_gfx_frame_get_target_info()` returns what the recording frame writes
into: `width`/`height` in **device pixels** and the negotiated `format`. It is the accessor a caller-owned
`optics_gfx_graphics_pipeline` needs — take `color_format` from it rather than
hard-coding a container, and size the viewport/scissor from the reported extent.
Extent and format come from one snapshot, so a resize cannot produce a viewport
that disagrees with its attachment format.

The extent is device pixels, not the logical size returned by
`optics_window_get_geometry()` / `optics_app_get_geometry()`; on a HiDPI surface
they differ by the scale. A NULL or not-yet-begun frame yields a zeroed struct.

The Rust binding mirrors it as `Frame::target_info()`.

## ui composition contracts

- **Widget identity** (ADR-0203): an id comes from the explicit `box.id`, else
  from the label of an interactive widget (button, checkbox, slider,
  selectable), else from the widget's position among its siblings. Content —
  labels, separators, icons, images, id-less fields — is positional, so equal
  text and label-less siblings never collide. Two siblings collide only when
  they share an explicit id or an interactive label; the later one is dropped
  and reported. `optics_ui_current_id(ui, "")` is 0: an empty key names nothing.
- **`"##key"` suffixes** (ADR-0203): only a keyed widget's label is reduced to
  its visible prefix; all other text — labels, Markdown headings, code — is
  drawn, measured and announced literally.
- **Frame diagnostics** (ADR-0203): `optics_ui_get_stats` reports
  `overflow` (`optics_ui_overflow` bits: `ARENA`, `MEMORY`, `ID_STACK`,
  `CONTAINER_STACK`, `STYLE_STACK`, `CLIP_STACK`; depth limits
  `OPTICS_UI_*_DEPTH_MAX`) and the first sibling collision
  (`duplicate_count`, `duplicate_id`, `duplicate_parent_id`). Only `ARENA`
  makes a frame unpresentable. Rust: `Ui::stats()`.
- **Placed and pressable containers** (ADR-0203): `optics_ui_place_opts` and
  `optics_ui_pressable_opts` carry one box, `layout.box` (identity, size,
  style). Place ids are ordinary scoped ids: call `optics_ui_place_open` /
  `close` / `toggle` / `is_open` in the same id scope as `optics_ui_place_begin`.
- **Main-axis alignment**: `optics_ui_layout_opts.align` distributes children
  along the main axis (`START` packs first, `CENTER`, `END`); `cross` aligns
  them across it. Rust: `FlexBuilder::align`, `FlexBuilder::cross`.
- **Scroll anchoring** (ADR-0203): `optics_ui_scroll_opts.anchor =
  OPTICS_UI_SCROLL_ANCHOR_END` keeps a view resting at the end on the end as
  content changes size; a user move detaches it and returning to the end
  re-attaches. A new area starts at the end. Rust: `ScrollBuilder::anchor`,
  `Frame::{scroll_offset, scroll_to}`.
- **Styled text** (ADR-0204): `optics_ui_label_opts.spans` partitions the text
  into `optics_ui_text_span`s (size, weight, colour, background, family,
  italic; zero inherits). The label lays out through the paragraph engine,
  wraps and aligns as one paragraph, and draws each run as its own slice;
  invalid spans are ignored. `optics_text_paragraph_opts.spans` is the engine
  contract: runs in visual order with `span`, `x` and baseline-aligning `y`;
  `line_gap` adds leading without fixing the line height. Rust:
  `Frame::rich_text(&[TextSpan])`.
- **Motion**: `optics_ui_spring_critically_damped(stiffness)` constructs a
  spring configuration with damping ratio `1`, and `optics_ui_ease_out_quint(t)`
  evaluates quintic ease-out with `t` clamped to `[0, 1]`.
- **Per-edge padding** (ADR-0180): `optics_ui_layout_opts.padding` and
  `optics_ui_grid_opts.padding` are `optics_ui_insets` (`top`, `right`,
  `bottom`, `left`), built with `optics_ui_insets_all`, `optics_ui_insets_xy`
  or `optics_ui_insets_trbl`. Negative and non-finite edges are treated as 0.
- **Selective borders and shadows** (ADR-0180): `border_edges` is an
  `optics_ui_edge` bitmask (0 = all edges). `shadow` paints an analytic
  Gaussian shadow outside the box silhouette and is disabled when `blur <= 0`
  or the colour's alpha is 0. Damage bounds are shifted by the shadow offset
  and expanded by three standard deviations, positive spread, and the
  antialiasing margin.
- **Ellipsis** (ADR-0180): `OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS` on labels and
  selectables (and on `optics_ui_skin_text_opts.overflow` for custom skins) is
  fitted **after layout**, against the solved node width minus the run's
  insets. A run a flex parent shrinks is truncated in the same frame and
  restored in the same frame when its box grows back. It applies to single-line
  text; a wrapping label wraps instead.
- **Text containment** (ADR-0185): a measured text run never paints past the
  extent damage reports for it. Under `OPTICS_UI_TEXT_OVERFLOW_CLIP` an
  over-long run is cut at its box's edge; a run that fits takes no clip.
- **Text-edit viewport** (ADR-0185): `optics_ui_textedit` scrolls its content
  so the caret stays inside the solved box inset by the text padding, and its
  default skin clips the scrolled content to that viewport. An unfocused field
  rests at its origin by default. Set `rest_at_end` to show the tail of an
  overflowing single-line value. A positive finite `trailing_inset` reserves
  extra logical pixels on the right of a single-line field for a host-drawn
  accessory. Skin payload geometry (`edit_text_x`, `lines`,
  `sel_rects`, `caret`, preedit marks) is already scroll-offset and may lie
  outside the box; `optics_ui_widget_content.edit_inset` is the viewport as a
  four-sided inset (ADR-0196 — it is asymmetric once the field carries a leading
  adornment), and a skin clips to exactly that rect:
  `CLIP_PUSH rel = {left, top, box.w - left - right, box.h - top - bottom}`.
  Viewport and clip are the same rectangle, so the caret can never scroll into
  a strip the clip removes.
- **Editing history** follows the contents of the caller's UTF-8 buffer.
  Replacing the value between frames invalidates undo and redo, even when
  the byte length stays the same.
- **Password fields** use single-line editing and draw one bullet per code
  point. Set `reveal_password` only on frames that should draw the actual
  text. Revealed text can appear in rendered output and captures. In both
  modes the widget omits the value from accessibility and IME surrounding
  text, disables copy, cut and history, and accepts paste.
- **A field is one widget** (ADR-0196): `optics_ui_textedit`'s well, radius,
  hover wash, focus ring, text viewport and leading adornment are the widget's
  own. Set `box.style.bg` to paint a specific surface (alpha 0 = none), set
  `OPTICS_UI_STYLE_CORNER_RADIUS` for a shape (a radius at or past half the
  height is a pill), and use `leading_icon`/`leading_icon_size` for a glyph in
  the field's chrome — the widget reserves the glyph plus `gap` out of the text
  viewport, so caret, selection, scroll, hit-testing and IME geometry start
  after it. `content.icon_origin` is where the skin draws it. The concentric
  inset that keeps text off a corner arc is computed from the arc
  (`r - sqrt(r² - (r - pad)²)`), never estimated from the radius.
- **Themes are literal palettes** (ADR-0196): `optics_ui_set_theme` takes every
  byte the caller provides as written, alpha 0 included — a transparent surface
  token means a transparent surface. Tokens a caller's struct is too old to
  reach keep the library default through the struct's size tag. Start from a
  preset (`_default`, `_dark`, `_classic`) and change what you mean; only
  geometry tokens keep the "0 = engine default" idiom.
- **Well surfaces** (ADR-0196): a field, checkbox or radio rests on
  `color_surface_sunken` unless it carries an explicit `bg` atom, in which case
  that atom decides, verbatim. Hover is a wash composited *over* the resting
  surface, and a transparent base derives no hover/pressed colour.
- **Tab titles** (ADR-0185): `optics_ui_tab_strip` ellipsizes titles and, for
  closable tabs, always reserves the close button's slot.
- **Viewports** (ADR-0181): `optics_ui_viewport` draws a display list
  translated to the viewport origin and clipped to the viewport rect, which is
  also its damage extent. A non-zero `revision` identifies the content (equal
  revisions on consecutive frames promise identical pixels); 0 identifies it by
  list identity.
- **Wrap rows** (ADR-0105): a wrap row's height is its line count, so it needs a
  break width. That is `box.width`, else `box.max_width`, else the width the row
  is stretched to by its parent. Because a bottom-up measure pass has no width
  yet, the solver re-runs measure+arrange within the frame until no wrap row
  needs more height than it was given: the height settles before anything paints,
  and the row's siblings are placed below all of its lines, never on top of them.
  A wrap row whose width nothing bounds is one line, like a shrink-to-fit box.
- **Tree rows** (ADR-0035): `optics_ui_tree_view` rows are keyed on
  `optics_ui_tree_item.id` when it is non-zero, so hover, focus and the keyboard
  cursor stay on the same item when a subtree collapses or the caller rebuilds
  its pre-order array. An item with `id == 0` falls back to its array position.
  Assistive technology sees a `TREE` container (named by
  `optics_ui_tree_opts.label`) owning `TREEITEM` rows with `SELECTED`/`EXPANDED`.
- **Accessibility roles** (ADR-0035): every non-decorative `optics_ui_role`
  has a producer, so a role in the header always means some widget publishes it:
  `optics_ui_datagrid` is a `TABLE` of content-named `ROW`s under
  `COLUMN_HEADER`s, `optics_ui_popup_menu` and the combobox list are `MENU`s of
  `MENUITEM`s, the combobox trigger is a `DISCLOSURE` carrying `EXPANDED`,
  `optics_ui_palette` is a `DIALOG`, and `optics_ui_tree_view` is a `TREE` of
  `TREEITEM`s. Composite widgets are one Tab stop: items that arrow keys reach
  (tree rows, grid rows and headers, menu items, list rows) set
  `skip_tab` (`optics_ui_pressable_opts` / `optics_ui_button_opts`), which leaves
  them out of the frame's tab order rather than appending and removing them.
- **Accessible descriptions** (ADR-0035): semantics carry a `description` next to
  the name — what a control *is* rather than what it is called. A sortable
  column header puts its sort order there ("sorted ascending"), because the arrow
  it draws is pixels. It reaches AT-SPI as `Accessible.Description`, UI Automation
  as `HelpText`, and AppKit as `AXHelp`.
- **Accessibility transports** (ADR-0191): one bridge per platform over one
  vocabulary — AT-SPI on Linux, UI Automation on Windows (`WM_GETOBJECT` →
  `UiaReturnRawElementProvider`), NSAccessibility on macOS. Role → affordance,
  role → UIA control type and role → AX role all live in one table
  (`libs/window/src/a11y/a11y_util.c`) that is unit-tested on every platform, so a new
  role fails the test suite, not one backend. `optics_window_ui_host.a11y_focus`
  moves focus and `a11y_activate` activates; a transport must never use the second
  for the first.
- **Overlay query**: `optics_ui_has_open_overlay` is true while any transient
  placement (menu, dropdown, modal) is open, so a host can route keys such as
  Escape before its own editing surface sees them.
- **Rounded images**: `optics_ui_image` clips to the rectangle of the call's
  `box` unless the caller set `OPTICS_UI_STYLE_CORNER_RADIUS` explicitly, in
  which case it draws the same rounded rectangle (and `corner_curvature`) as a
  rounded fill. The style atom is the whole opt-in: the theme's control radius
  never starts rounding existing textures. A radius of `min(w, h) / 2` draws a
  circle or a pill. Rust: `Frame::image_rounded`.
- **Column pressables**: `optics_ui_pressable_opts.axis` is the container's
  main axis. Zero (`OPTICS_UI_ROW`) keeps the historical row;
  `OPTICS_UI_COLUMN` stacks children vertically so an interactive card does not
  have to nest a column inside a row. `optics_ui_pressable_end` closes either.
- **Semantic interaction feedback** (ADR-0213): built-in widgets and custom
  controls emit bounded, zero-alloc interaction feedback events via
  `optics_ui_emit_feedback` (`optics_ui_feedback_kind`, `optics_ui_feedback_event`).
  Hosts drain the ring with `optics_ui_take_feedback` or receive events directly
  through `optics_app_opts.feedback` (Rust: `FeedbackEvent`, `Ui::take_feedback`,
  `AppBuilder::on_feedback`, `HeadlessAppBuilder::on_feedback`). Pending count is
  exposed on `optics_ui_stats.pending_feedback`. The ring holds 32 events and
  drops the oldest on overflow. Widget updates and role resolution only
  modify events queued in the current frame.

## Application appearance

`optics_app_prefers_dark()` reports the colour scheme the running application
actually resolves to: true when `optics_app_opts.dark` forced dark, otherwise
the live desktop preference (a host that reports no preference reads as dark).
It is a field read — safe to poll every frame — and reports the system default
when no application loop is active. A host that paints its own palette reads it
instead of running a second colour-scheme watcher; `optics_app_opts.dark` still
decides the scheme the UI theme is built from.

## Window frame ownership

Read `optics_window_get_state()` or Rust `window_state()` on the event-loop
thread. The snapshot reports the applied decoration owner, maximized,
fullscreen, activated and resizing flags, and available minimize and
maximize controls. A request can be declined. Outside a native run the
snapshot is empty.

Rust includes the applied frame hints in the same snapshot. C callers
can read `optics_window_get_frame_hints()` alongside the original state
without changing its ABI. Both update at the same surface configure.

On Wayland, a host may receive a new owner or control set at the same
size. Read the snapshot on each build before deciding to skip rendering.
See [window decorations](../how-to/window-decorations.md) for control
visibility and interactive move and resize requests.

## Host wake scheduling

`optics_window_schedule_wake_ms(delay_ms)` (ADR-0178) arms a one-shot wake of
the event loop no later than `delay_ms` from now, for demand-driven hosts that
quiesce to 0% CPU but own a deadline (a caret blink, a debounced autosave).
Several requests keep the earliest deadline, a zero delay is raised to 1 ms so
the loop never polls without blocking, and the wake runs exactly one build
before the deadline is cleared. The call is thread-affine to
`optics_window_run` and is a no-op outside an active loop. The same merge,
clamp and consume rules apply on Wayland, Win32 and Cocoa
(`libs/window/src/frame/display_pacer.h`).

## Headless sessions

`<optics/window/headless.h>` (`optics_window_headless_*`) and `<optics/app.h>`
(`optics_app_headless_*`) run the production `optics_window_ui_host`, ADR-0107
pre-fold event seam, ADR-0127 host display-list recording, and ADR-0205 damage
ledger without an OS window or display server:

- **Single-descriptor entry points**: `optics_window_headless_create(const optics_window_headless_desc *, ...)`
  and `optics_app_headless_create(const optics_app_headless_opts *, ...)` open
  either a deterministic CPU canvas (`gpu = false`, zero Vulkan dependency) or a
  headless Vulkan offscreen surface (`gpu = true`).
- **Deterministic stepping & inspection**: callers push platform-neutral
  `optics_window_event` payloads with `optics_window_headless_push_event()`,
  advance frames with `optics_window_headless_step()` / `optics_app_headless_step()`,
  read back tightly-packed RGBA8 pixels via `optics_window_headless_read_pixels()`,
  and query or drive semantic widgets via `optics_window_headless_a11y_walk()`,
  `optics_window_headless_a11y_activate()`, and `optics_window_headless_a11y_focus()`.
- **Thread-local isolation**: active headless app/window hooks
  (`optics_app_quit`, `optics_app_prefers_dark`, `optics_app_get_geometry`,
  `optics_app_post`) bind per thread so independent headless sessions can run
  concurrently without cross-talk.
- **Rust**: `optics_app::HeadlessApp`, `optics_app::HeadlessConfig`,
  `optics_app::StartHost::try_optics_gfx_device`, and
  `optics_ui::Snapshot::accessibility_nodes`.

## Swapchain present tracing

`optics_gfx_frame_set_present_trace(frame, trace)` attaches caller-owned
`optics_gfx_present_trace` storage to a `SUBMITTED` swapchain frame so
`optics_gfx_frame_present()` records CPU wall times spent waiting on the Vulkan
queue lock (`queue_lock_ns`) and inside `vkQueuePresentKHR` (`wsi_ns`) with zero
clock calls on untraced frames. Passing `nullptr` cancels the trace; the caller
keeps the storage alive until `optics_gfx_frame_present()` or
`optics_gfx_frame_abandon()` returns.

## Tagged descriptors

Every struct passed by pointer into a `_create` function begins with a
`optics_gfx_struct_type type; const void *next;` header (Vulkan sType/pNext
pattern). Each desc ships an `_INIT` macro that emits the correct tag
and zero-initializes the rest:

```c
optics_gfx_device_desc d = OPTICS_GFX_DEVICE_DESC_INIT;
d.log         = optics_gfx_console_logger;
d.validation  = OPTICS_GFX_VALIDATION_AUTO;
```

On Vulkan, `OPTICS_GFX_VALIDATION_ON` requires `VK_LAYER_KHRONOS_validation`
and `VK_EXT_debug_utils`. Device creation returns `OPTICS_GFX_ERROR_UNSUPPORTED`
if either is missing and `OPTICS_GFX_ERROR_BACKEND_FAILURE` if messenger
creation fails. `OPTICS_GFX_VALIDATION_AUTO` requests validation on a
best-effort basis in builds without `NDEBUG`. `OPTICS_GFX_VALIDATION_OFF`
does not request the layer.

**Always use the `INIT` macro** (or a designated initializer that
zero-fills) to construct a desc. The library treats an unwritten
field as zero, so any future appended field gets a sensible default
when the caller doesn't know about it yet at source level.

### Descriptor ABI policy

Source compatibility and binary compatibility are governed
differently:

| Version transition           | Source compat              | Binary compat              |
|------------------------------|----------------------------|----------------------------|
| Any pre-1.0 release (`0.x.y → 0.x.z`) | May break; called out in release notes | May break; **rebuild required** |
| Minor post-1.0 (`1.N → 1.N+1`)| Yes                        | Yes — new fields only via `next`-chained extension structs; base layouts are frozen at 1.0 |
| Major (`N.0 → N+1.0`)        | May break                  | May break                  |

Before 1.0 the SONAME carries the **full version string**, such as
`liboptics_ui.so.0.0.126`. A patch update can change descriptor layouts.
For example, `0.0.126` adds `reveal_password` and `trailing_inset` to
`optics_ui_textedit_opts`. A binary built against `0.0.125` supplies a
smaller descriptor. Rebuild consumers against matching headers and
libraries whenever you upgrade.

Post-1.0, base desc layouts are frozen. Library-side additions ride a chained
extension struct accessed through `next`. The library walks that chain looking
for `optics_gfx_struct_type` discriminators it knows; unknown extensions are ignored.
This is the same pattern Vulkan uses for ABI-stable feature growth.

### Semantic device capabilities

Chain `optics_gfx_device_features_desc` to request backend-neutral capabilities.
`required` capabilities participate in physical-device filtering. `optional`
capabilities are enabled when the normally selected device supports their
complete implementation. Query the result with
`optics_gfx_device_enabled_features`.

```c
optics_gfx_device_features_desc features = OPTICS_GFX_DEVICE_FEATURES_DESC_INIT;
features.required = OPTICS_GFX_DEVICE_FEATURE_DMABUF;
features.optional = OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE;

optics_gfx_device_desc device = OPTICS_GFX_DEVICE_DESC_INIT;
device.next = &features;
```

The semantic interface owns the Vulkan extension bundle. Use
`required_device_extensions` only for platform or application extensions that
do not have a gfx capability.

### DRM physical-device constraint

Chain `optics_gfx_device_drm_node_desc` to `optics_gfx_device_desc.next` to require the
Vulkan physical device associated with a Linux DRM primary or render node:

```c
optics_gfx_device_drm_node_desc drm = OPTICS_GFX_DEVICE_DRM_NODE_DESC_INIT;
drm.drm_major = 226;
drm.drm_minor = 1;

optics_gfx_device_desc device = OPTICS_GFX_DEVICE_DESC_INIT;
device.next = &drm;
device.headless = true;
```

gfx compares the pair with the primary and render identities reported by
`VK_EXT_physical_device_drm` before applying its normal feature checks and
device scoring. Missing extension support or no exact match returns
`OPTICS_GFX_ERROR_UNSUPPORTED`; selection never falls back to another GPU.
`optics_gfx_device_get_drm_identity` returns the selected device's available primary
and render identities without requiring raw Vulkan access.

## dma-buf Import

`<optics/gfx/dmabuf.h>` ships with core (unconditionally installed; ADR-0052
moved it out from behind the canvas gate). It imports a Linux dma-buf
file descriptor as a sampled `optics_gfx_image` for canvas draws.

| Symbol | Purpose |
|--------|---------|
| `OPTICS_GFX_DMABUF_MAX_PLANES` | Maximum plane slots in `optics_gfx_dmabuf_image_desc`; currently `4`. |
| `optics_gfx_dmabuf_plane` | One plane: `fd`, `offset`, and `stride`. |
| `optics_gfx_dmabuf_image_desc` | Import descriptor tagged with `OPTICS_GFX_TYPE_DMABUF_IMAGE_DESC`. |
| `optics_gfx_image_import_dmabuf` | Creates a refcounted `optics_gfx_image` from a dma-buf. |
| `optics_gfx_canvas_wait_dmabuf_acquire` | Waits a new producer sync-file before the current frame samples an already-imported dma-buf image. |
| `optics_gfx_dmabuf_supported` | Returns whether the complete dma-buf capability is enabled. |
| `optics_gfx_dmabuf_sync_supported` | Returns whether acquire sync-file fds can be imported. |

Request dma-buf import and optional sync-file interoperability through the
semantic device feature extension:

```c
optics_gfx_device_features_desc features = OPTICS_GFX_DEVICE_FEATURES_DESC_INIT;
features.required = OPTICS_GFX_DEVICE_FEATURE_DMABUF;
features.optional = OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE;
```

When `OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE` is enabled, `acquire_sync_fd` is
imported as a Linux sync_file fence and waited before gfx samples the image.

`optics_gfx_image_import_dmabuf` accepts 1..=`OPTICS_GFX_DMABUF_MAX_PLANES`
planes of a sampled colour format, a multi-plane modifier, or 2-plane 4:2:0
YCbCr (`OPTICS_GFX_FORMAT_NV12`, `OPTICS_GFX_FORMAT_P010`). It
validates the exact DRM format modifier against the selected physical device,
verifies that the format/modifier is externally importable with the creation
flags the import will use, and acquires image ownership from
`VK_QUEUE_FAMILY_FOREIGN_EXT` before creating the bindless view(s) (ADR-0201).

- Planes that name one dma-buf (the same fd, or fds of the same buffer) share
  one allocation. Planes in distinct buffers import as a disjoint image when
  the modifier supports `DISJOINT`; otherwise the call returns
  `OPTICS_GFX_ERROR_UNSUPPORTED` and the caller keeps its fds.
- Chain one `optics_gfx_image_ycbcr_desc` through `next` to select BT.601,
  BT.709 or BT.2020 NCL and set `full_range`. The initializer selects
  limited-range BT.709. Omitting the descriptor selects limited range and
  infers BT.2020 NCL for BT.2020 primaries, BT.709 otherwise.
  Duplicate representation tags, invalid matrices and tags on RGB images
  are invalid. The canvas converts samples before applying the independent
  RGB transform from `optics_gfx_image_color_space_desc`.
  Rust callers can pass a `YcbcrRepresentation` to
  `Image::import_dmabuf_with_representation`
  ([ADR-0214](../adr/0214-video-sample-representation.md)).
- NV12 and P010 are import-only: `optics_gfx_format_to_vk` returns
  `VK_FORMAT_UNDEFINED` for them, and every other creation path rejects them.

`optics_gfx_dmabuf_format_modifiers` returns only modifiers proven sampleable and
externally importable. Callers must not add an unreported
`DRM_FORMAT_MOD_LINEAR` fallback.

On `OPTICS_GFX_OK`, gfx owns and closes the file descriptors in
`optics_gfx_dmabuf_image_desc.planes` and `acquire_sync_fd` when provided. On any
error, the caller still owns those file descriptors and must close them. The
imported image follows the normal `optics_gfx_image` lifecycle and is released with
`optics_gfx_image_release`.

If no acquire fence is supplied, the caller must ensure the producer has
completed writes and must keep the producer from writing concurrently while
gfx samples the image.

For a producer that recommits an already-imported dma-buf with a new acquire
fence, call `optics_gfx_canvas_wait_dmabuf_acquire` after `optics_gfx_canvas_begin` and
before the first draw that samples that image. The wait is submitted to the
GPU for the current frame; it does not block the calling CPU thread or require
rebuilding the `optics_gfx_image`. On `OPTICS_GFX_OK`, gfx owns and closes the sync-file
descriptor. On error, the caller retains ownership and must close it.

## Error model

| Channel               | Use                                                                  |
|-----------------------|----------------------------------------------------------------------|
| `optics_gfx_result` return  | Every fallible call returns one. Mark `[[nodiscard]]`.               |
| `optics_gfx_get_last_error` | Thread-local diagnostic with function/file/line/message/backend code. Populated on every non-OK return. |
| `optics_gfx_log_fn`         | Caller-installed logger receives validation messages from the Vulkan layer and library-internal warnings. |

A non-`OPTICS_GFX_OK` return on thread A never affects what thread B reads
from `optics_gfx_get_last_error`.

### `optics_gfx_get_last_error` lifetime

`optics_gfx_get_last_error(out)` **copies** the diagnostic into the
caller-supplied `optics_gfx_error_info`. The struct itself becomes the
caller's; gfx retains no reference to it.

The pointer fields *inside* the copy (`function`, `file`, `message`)
reference strings owned by gfx:

- They are **never heap-allocated for the caller** — never free them.
- They remain valid **until the next fallible gfx call returns a
  non-OK result on the same thread**, at which point they may be
  overwritten in place.

In practice these strings come from `__func__`, `__FILE__`, and
string literals at the failure site, so their storage outlives the
program. The "valid until the next non-OK return" rule is the strict
guarantee; the looser observation should not be relied on.

### Void-returning calls: the sticky pass error

A handful of hot-path draw calls return `void` (`optics_gfx_canvas_draw_*`,
`optics_gfx_canvas_fill_*`). Checking a `optics_gfx_result` per call would cost
more than the call; instead the canvas defers error reporting:

- The **first** error during a canvas pass is recorded (the "sticky"
  pass error); later errors this pass do not overwrite it.
- The error surfaces when the pass completes: `optics_gfx_canvas_end` returns it
  as the pass result (it is `[[nodiscard]]`).
- Between the failing call and pass end, `optics_gfx_get_last_error` already
  carries the diagnostic — a caller that needs the reason inline (not
  just the pass outcome) can read it there.

Rules for callers:

1. Treat `void` draw calls as fallible at the *pass boundary* — check
   what `optics_gfx_canvas_end` returns; do not assume per-call success.
2. Do not try to "retry after error" mid-pass: the pass is poisoned.
   Build a new frame instead.
3. Error reason for logging: read `optics_gfx_get_last_error` right after the
   pass-end call reports non-OK (it still holds the first error).

Rules for the library:

1. Every `void` draw call may record at most one sticky error; it must
   not abort or reorder rendering on error (the bad call is skipped,
   the pass continues).
2. Sticky state lives on the canvas pass object, never in thread-local
   storage (the pass is single-threaded by contract; `optics_gfx_get_last_error`
   remains thread-local for the general case).
3. Any new fallible-but-`void` API must document which call reports its
   error, in its header comment, before landing.

## Compatibility surface

The following changes are considered breaking and trigger a minor or
major version bump:

| Change                                                      | Breaking? |
|-------------------------------------------------------------|-----------|
| Renaming a public symbol                                    | Yes       |
| Changing a public function signature                        | Yes       |
| Removing a public symbol                                    | Yes       |
| Reordering enum values                                      | Yes       |
| Restructuring a public struct (field move / union)          | Yes       |
| Adding a field to a tagged-struct descriptor                | No        |
| Adding a new enum value at the end                          | No        |
| Adding a new function                                       | No        |
| Adding a new header                                         | No        |
| Internal refactor without ABI change                        | No        |

### Deprecation

When a public symbol is on the way out, the preferred path is:

1. Mark deprecated at minor `0.N`. The header carries a
   standard C23 `[[deprecated("use X")]]` attribute and the release notes name
   the replacement.
2. Remove at minor `0.N+1` or later.

A one-cycle deprecation is the floor, not the ceiling. Symbols with
no plausible replacement (e.g. a misnamed accessor with no remaining
callers) may be renamed or removed immediately at a minor bump, with
the removal called out in the release notes. Historical example: the
separate GPU-only pass wrappers were removed outright once the backend-agnostic
`optics_gfx_canvas_begin` / `optics_gfx_canvas_end` pair (returning `optics_gfx_result`)
covered every caller, including the CPU backend.

## Vulkan handle stability

`<optics/gfx/vulkan.h>` accessors (`optics_gfx_device_vk_device`,
`optics_gfx_frame_vk_command_buffer`, `optics_gfx_buffer_vk_buffer`,
`optics_gfx_sampler_vk_sampler`, `optics_gfx_graphics_pipeline_vk_pipeline`, …)
return raw Vulkan types. These follow Vulkan's own stability rules,
not gfx's. A Vulkan 1.3 program built against today's loader
continues to work; gfx does not abstract this away.

## Capability queries

Feature discovery is by query, not by failure.

| Query | Answers |
|-------|---------|
| `optics_gfx_device_get_limits` | Image/framebuffer maxima, alignment requirements, timestamp period and validity, the applied frames-in-flight cap. |
| `optics_gfx_device_supports_image_usage` | Whether a format supports sampled / append-only (`OPTICS_GFX_IMAGE_USAGE_APPEND_ONLY`, ADR-0193) / compute-write use — mirrors `optics_gfx_image_create (OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE)`'s acceptance policy exactly (pinned by an integration test asserting query/create agreement). |
| `optics_gfx_device_enabled_features` | Semantic features enabled on the logical device. |
| `optics_gfx_dmabuf_supported` / `optics_gfx_dmabuf_sync_supported` | dma-buf import capability. |

## Bindless descriptor heap

`set = 0` is one descriptor set, bound by every pipeline gfx creates, holding
four unbounded arrays. The binding numbers, the handle packing, and the
push-constant budget are public ABI (ADR-0182):

| Binding | Shader type | Registration | Handle accessor |
|---|---|---|---|
| `0` | `Texture2D<float4>` | `optics_gfx_bindless_register_image` | `optics_gfx_image_bindless_handle` |
| `1` | `RWTexture2D<float4>` | `optics_gfx_bindless_register_storage_image` | `optics_gfx_image_bindless_storage_handle` |
| `2` | `SamplerState` | `optics_gfx_bindless_register_sampler` | `optics_gfx_device_default_sampler_handle` |
| `3` | `ByteAddressBuffer` or `RWByteAddressBuffer` | `optics_gfx_bindless_register_storage_buffer` | returned by that call |

For binding 3, use a buffer created on the registering device with
`OPTICS_GFX_BUFFER_USAGE_STORAGE`. Align the offset to
`optics_gfx_device_limits.min_storage_buffer_offset_alignment`.
The window must be nonempty, contained in the buffer and no larger than
Vulkan's `maxStorageBufferRange`, including when using `VK_WHOLE_SIZE`.

A handle is `binding << OPTICS_GFX_BINDLESS_BINDING_SHIFT | slot`; a shader
indexes with `handle & OPTICS_GFX_SHADER_SLOT_MASK`, and on the host
`optics_gfx_bindless_handle_pack` / `..._handle_binding` / `..._handle_slot`
implement the same rule. All shader-visible binding numbers and the handle mask
live once in `<optics/gfx/shader_abi.h>`.
`OPTICS_GFX_PUSH_CONSTANT_BYTES` (160) is the push-constant budget every
accepted device provides (`OPTICS_GFX_SHADER_PUSH_CONSTANT_BYTES` in
`shader_abi.h`). Compute and graphics pipeline factories accept validated
Vulkan 1.3 SPIR-V words directly and are shader-language agnostic (ADR-0210).
The storage-image binding carries one shader-visible format per pipeline
(`rgba8` for SDR, `rgba16f` for 16F linear working space).

`optics_gfx_bindless_release` refuses a handle that was already released or that
names no binding, and logs it (ADR-0131).
Use immediate release only after all GPU access has completed. For a slot you
registered yourself, `optics_gfx_bindless_retire(device, handle)` transfers it
to the device after the last gfx submission that uses it. You may then release
the gfx buffer or image. The slot remains unavailable until that submission
completes. Handles obtained from gfx object accessors are borrowed.

Every `VkPipeline` gfx owns is accounted for from creation to destruction:
releasing a pipeline parks its object on the retire queue and the
`vk_pipeline` row is cleared only when the object is actually destroyed, so a
leaked or inline-destroyed pipeline appears in the device drain report. The row
counts objects, not bytes — a pipeline's memory belongs to the driver.
`VkPipelineLayout` is accounted for the same way (`vk_pipeline_layout`), because
it has the same lifetime shape. `tools/check_gpu_object_ledger.py` keeps both
totals honest at build time. The drain
report only speaks if the device was given an observe logger
(`optics_gfx_observe_opts.log`); `device_desc.log` is the message logger and does
not receive it. See
[Write a Custom Image Effect](../how-to/write-a-custom-effect.md).

## Queued Vulkan compute

`optics_gfx_compute_submit(dispatches, count)` submits a nonempty array of
`optics_gfx_compute_dispatch_opts` to the graphics queue. Set each `cmd` to
`nullptr`, use pipelines from one device and specify positive workgroup
counts within device limits. Push constants are copied during the call,
in multiples of four bytes within the pipeline's declared range. Complete
the outermost `optics_gfx_uploads_flush` first. An open upload batch returns
`OPTICS_GFX_ERROR_BUSY`.

The batch orders dispatches with memory dependencies between them and
against earlier and later work on the queue. Images must already be in their
descriptor layouts. Hold all referenced resources through their last
submission. After submission you can release gfx objects and retire owned
slots. For raw Vulkan resources or host access to GPU output, establish
completion first, for example with `optics_gfx_device_wait_idle`.

Success confirms submission. At eight outstanding batches the next submit
waits for the oldest fence for up to `OPTICS_GFX_DEFAULT_FRAME_TIMEOUT_NS`.
On timeout the earlier batches remain queued and the new batch is rejected.
The `optics-gfx` crate advertises both queued compute and deferred slot
retirement to dependent build scripts through `DEP_OPTICS_GFX_RS_COMPUTE_SUBMIT=1`.

## One-shot submission

`optics_gfx_oneshot_begin` / `optics_gfx_oneshot_submit_and_end` / `optics_gfx_oneshot_run`
(in `<optics/gfx/vulkan.h>`) publish the headless submission path the effect
runtime always assumed: transient pool → one-time-submit begin →
graphics-queue submit with a finite fence wait → recycle. On return from
submit-and-end, nothing recorded is pending. Required reading for
`optics_gfx_effect_promote`, which expects prior GPU quiescence.

## Pipeline release semantics

`*_release` is NOT uniform across resource kinds:

- Retire-queued (safe at any time): images, buffers, samplers,
  targets — destruction is deferred until in-flight batches complete.
- Pipelines: `optics_gfx_compute_pipeline_release` and
  `optics_gfx_graphics_pipeline_release` park the `VkPipeline` on the device's
  retire queue, so they are safe to call while work that uses it is still in
  flight (VUID-vkDestroyPipeline-00765).

## Library versioning

All five libraries ship at the same version. Each component's pkg-config
file requires that exact version of its Optics dependencies. This also applies
when linking a single component without the umbrella package.

`gfx`, `text`, `window` and `ui` expose the following version API under their
own prefixes. For `app`, use the package version or the umbrella header's
`OPTICS_VERSION_*` macros. There are no separate `optics_app_version*` functions.

| Macro / accessor                | Returns                                                     |
|---------------------------------|-------------------------------------------------------------|
| `<PREFIX>_VERSION_MAJOR/MINOR/PATCH` | Compile-time integer literals.                         |
| `<PREFIX>_VERSION_NUMBER`       | Packed at compile time: bits 16–23 major, 8–15 minor, 0–7 patch. |
| `<prefix>_version(&major, &minor, &patch)` | Writes the runtime version components. |
| `<prefix>_version_number()`     | Runtime equivalent.                                         |
| `<prefix>_version_string()`     | `"M.m.p"` string for logging.                               |
| `<prefix>_version_check(M, m, p)` | Same major and at least the requested (minor, patch).                |

`version_lockstep` compares compile-time macros and runtime accessors with
Meson's project version. With `-Ddefault_library=both`, it exercises the
shared libraries and `version_lockstep_static` exercises the archives.
`tools/check_versions.py` checks the version declarations in Meson, Cargo
and the public headers.

## Related

- [Symbol Reference](symbols.md) for a per-function lookup table of every exported symbol
- [Thread safety](thread-safety.md)
- [Glossary](glossary.md)
- [`docs/explanation/application-architecture.md`](../explanation/application-architecture.md) for the design rationale behind the object model.
