# Canvas passes, display lists and caching

A canvas draws into one destination at a time. Choose how much work to
reuse according to what changes between frames.

| What changes | What to use | What persists |
|---|---|---|
| Geometry or styling on each frame | Draw directly inside a canvas pass | The canvas and resources you keep |
| Target size, scale or bound image | Record a display list with an encoder | Immutable commands and their retained resources |
| Nothing in a region, including its placement and clip | Try a canvas cache entry | Device-space triangle batches, subject to eviction |

## Drawing a frame

Call `optics_gfx_canvas_begin` with the destination and load operation. A CPU
canvas can use a null descriptor for its default framebuffer. A GPU canvas
requires an open frame on its surface. Save and restore the canvas state
around local transformations and clips. A saved layer also isolates its
contents for compositing on restore.

Pair every successful begin with `optics_gfx_canvas_end`. Check its result
even when all draws returned normally. A backend can defer work until the
pass closes, and the first pass error is sticky. The frame owner submits
GPU work separately. See [Render offscreen](../how-to/render-offscreen.md)
for a complete frame.

## Reusing commands

Create an encoder with `optics_gfx_encoder_create`, record geometry, brushes
and state changes, then call `optics_gfx_encoder_finish` once. Destroy the
encoder on success or failure. A successfully published display list owns
a separate reference until you call `optics_gfx_display_list_release`.

For a list with no dynamic inputs, submit it during an active pass.

```c
#include <optics/gfx/canvas.h>

optics_gfx_result draw_badge(optics_gfx_canvas *canvas,
                             const optics_gfx_display_list *badge) {
    return optics_gfx_canvas_submit_display_list(
        canvas, &(optics_gfx_canvas_submit_display_list_opts){.list = badge});
}
```

For dynamic images, supply exactly one binding per declared slot in the
same descriptor. Each binding supplies an image and an optional sampler.
A nonempty list begins with the target's content scale and the pass render
area. Record placement and clipping inside the list. Submission restores
the caller's state and rejects a nonempty list inside an open layer.

## Reusing a canvas cache entry

Try `optics_gfx_canvas_cache_replay` on the same canvas. If it returns
false, draw the content again. To refresh the entry, call
`optics_gfx_canvas_cache_begin` before drawing and pair it with
`optics_gfx_canvas_cache_end` only if it succeeded. Drawing still happens
on the live pass. A null slot means there is no segment to reuse.

- A change in framebuffer extent, incoming transform or scissor prevents
  replay. The application must invalidate entries when its content changes.
- A contour submission, a layer boundary or CPU glyph coverage owned by a
  display list invalidates every open recording. Keep the display list
  itself when you need to replay that content.
- A segment retains sampled images and custom samplers, including those
  replayed from a child. Host glyph coverage remains borrowed. Keep the
  storage valid and report new atlas generations when moving glyphs.
- Release unused entries with `optics_gfx_canvas_cache_release`. The canvas
  can evict entries to meet its byte budget.

## From geometry to pixels

The canvas transforms geometry into physical pixels. Pixel-aligned rectangles
can share triangle batches. Eligible solid shapes use distance fields.
General path fills and stroke outlines use contours. Flattening and stroking
can grow their scratch buffers as geometry becomes more complex.

Vulkan uses compute passes for tiled contour coverage. The CPU renderer
evaluates coverage at the destination resolution and supports host glyph
coverage. Record text with a device-less context for CPU snapshots. A
GPU-only glyph atlas cannot supply the CPU renderer with coverage.
Drawing GPU images requires a GPU canvas. Direct3D 12, Metal 4
and WebGPU use a tiled compositor with their own feature limits. See the
[browser guide](../how-to/render-in-browser.md) and the
[canvas header](../../libs/gfx/include/optics/gfx/canvas.h) for the
available destinations and resource lifetimes.
