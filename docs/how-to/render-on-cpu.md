# How to render on the CPU (no GPU)

Render 2D canvas content entirely on the host — no Vulkan device, no
`VkSurfaceKHR`, no ICD — and read the pixels back. For CI image diffing,
golden tests, thumbnailing, or any environment without a GPU.

This differs from [render offscreen](render-offscreen.md), which is still a
GPU path (it needs a headless `optics_gfx_device`). The CPU backend needs neither
a device nor a surface. See [ADR-0019](../adr/0019-canvas-backend-seam-and-cpu-backend.md).

## Draw and read a CPU framebuffer

Choose the framebuffer extent in physical pixels. Leave the pass frame
unset and check both pass boundaries. The example reads a pixel before
releasing the canvas.

```c
#include <optics/gfx/canvas_cpu.h>
#include <optics/gfx/canvas_helpers.h>

int main(void) {
    optics_gfx_canvas *canvas = nullptr;
    optics_gfx_canvas_desc desc = OPTICS_GFX_CANVAS_DESC_INIT;
    desc.backend = OPTICS_GFX_CANVAS_BACKEND_CPU;
    desc.width = desc.height = 256;
    desc.scale = 1.0f;
    if (optics_gfx_canvas_create(&desc, &canvas) != OPTICS_GFX_OK)
        return 1;

    optics_gfx_color clear = {};
    optics_gfx_canvas_pass_desc pass = OPTICS_GFX_CANVAS_PASS_DESC_INIT;
    pass.clear_color = &clear;
    int status = 1;
    if (optics_gfx_canvas_begin(canvas, &pass) == OPTICS_GFX_OK) {
        optics_gfx_canvas_fill_rrect(canvas, (optics_gfx_rect){16, 16, 224, 224},
                                     optics_gfx_corner_radii_uniform(24.0f), 0.0f,
                                     optics_gfx_color_rgba(255, 90, 40, 255));
        if (optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK) {
            uint32_t w, h, stride;
            const uint8_t *rgba = optics_gfx_canvas_read_pixels(canvas, &w, &h, &stride);
            if (rgba && w == 256 && h == 256 && rgba[128 * stride + 128 * 4 + 3] == 255)
                status = 0;
        }
    }
    optics_gfx_canvas_release(canvas);
    return status;
}
```

The default framebuffer stores premultiplied RGBA8 pixels in rows. The
returned pointer is borrowed until the next canvas operation. Copy the
bytes if you need to keep them. For an owned offscreen destination,
select `OPTICS_GFX_CANVAS_ATTACHMENT_TARGET` with a CPU target.

The CPU backend supports path fills and strokes, solid colours, gradients,
rounded shapes, clipping, transforms and host R8 glyph coverage. Create
the text or UI context without a device for CPU replay. A GPU atlas alone
cannot supply host coverage. Sampled GPU images require a GPU canvas.

## Bake a coverage mask

After a pass with a transparent clear, call
`optics_gfx_canvas_cpu_coverage` to read the alpha plane. Use this in
place of the RGBA readback above while the canvas is alive.

```c
uint32_t w, h, stride;
const uint8_t *coverage = optics_gfx_canvas_cpu_coverage(canvas, &w, &h, &stride);
```

Each pixel uses one byte and the stride equals the framebuffer width.
For a device-resolution mask, blit at 1:1 with nearest sampling
([ADR-0112](../adr/0112-device-resolution-icon-coverage-masks.md)).

## Rust

The `optics-gfx` crate mirrors this using a scoped [`Canvas::begin_session`](../../crates/optics-gfx/src/canvas.rs):

```rust
let mut canvas = optics_gfx::Canvas::new_cpu(256, 256, 1.0)?;
let session = canvas.begin_session(
    (),
    optics_gfx::CanvasPassOptions {
        clear: Some(optics_gfx::rgba(20, 20, 30, 255)),
        ..Default::default()
    },
)?;
session.fill_rrect(16.0, 16.0, 224.0, 224.0, 24.0, 0.0, optics_gfx::rgba(255, 90, 40, 255));
session.end()?;
let (_w, _h, _stride, px) = canvas.read_pixels().expect("CPU canvas outside a pass");
```
