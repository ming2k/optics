/*
 * gfx/canvas_cpu.h — headless software (CPU) canvas.
 *
 * An optics_gfx_canvas that renders on the host into a premultiplied-RGBA framebuffer,
 * with no Vulkan device, surface, or GPU required. It shares the entire
 * optics_gfx_canvas drawing API (<optics/gfx/canvas.h>): once created, record with the same
 * optics_gfx_canvas_fill_rect / fill_rrect / fill_path / clip_rect / save / restore
 * verbs, bracketed by optics_gfx_canvas_begin / optics_gfx_canvas_end.
 * Leave the frame field of the pass descriptor empty.
 *
 * Supported: solid fills, linear/radial gradients, rounded-rect fills and
 * strokes (SDF), arbitrary path fills and strokes, clipping, and glyph runs.
 * Vector geometry renders at 1x resolution with continuous analytic coverage
 * across all four blend modes (ADR-0119/0120). Glyph runs use a host-resident
 * R8 coverage atlas (ADR-0019): pass optics_gfx_glyph_run_desc::host_coverage on a
 * CPU canvas. NOT supported: image draws (need a GPU-resident texture).
 *
 * Example:
 *   optics_gfx_canvas *c;
 *   optics_gfx_canvas_desc desc = OPTICS_GFX_CANVAS_DESC_INIT;
 *   desc.backend = OPTICS_GFX_CANVAS_BACKEND_CPU;
 *   desc.width = desc.height = 256;
 *   if (optics_gfx_canvas_create(&desc, &c) != OPTICS_GFX_OK)
 *       return;
 *   optics_gfx_color bg = optics_gfx_color_rgba(0, 0, 0, 255);
 *   optics_gfx_canvas_pass_desc pass = {.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
 *                                       .clear_color = &bg};
 *   if (optics_gfx_canvas_begin(c, &pass) == OPTICS_GFX_OK) {
 *       // Record drawing commands here.
 *       if (optics_gfx_canvas_end(c) == OPTICS_GFX_OK) {
 *           uint32_t w, h, stride;
 *           const uint8_t *px = optics_gfx_canvas_cpu_pixels(c, &w, &h, &stride);
 *           // Consume px before releasing or modifying the canvas.
 *       }
 *   }
 *   optics_gfx_canvas_release(c);
 */
#ifndef OPTICS_GFX_CANVAS_CPU_H
#define OPTICS_GFX_CANVAS_CPU_H

#include <optics/gfx/canvas.h>
#include <optics/gfx/core.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Return the premultiplied-RGBA8 framebuffer (row-major, tightly packed:
 * *stride == width*4). The first snapshot covers the full canvas. Subsequent
 * reads refresh the union of intervening pass areas. The canvas owns the buffer. Returns nullptr if
 * `c` is not a CPU canvas. `width`/`height`/`stride` are optional out-params. */
OPTICS_GFX_API const uint8_t *optics_gfx_canvas_cpu_pixels(const optics_gfx_canvas *c,
                                                           uint32_t *width, uint32_t *height,
                                                           uint32_t *stride);

/* Return a single-channel alpha-coverage plane of the software framebuffer:
 * width*height bytes, one 8-bit coverage value per output pixel, row-major,
 * tightly packed. This is the mask readback that coverage caches are baked
 * from — clear to transparent, render the geometry once, read this plane, and
 * the bytes are an exact resolution-specific coverage mask for that geometry
 * at that size.
 *
 * The value is the 1x continuous analytic coverage alpha quantised to 8 bits
 * (up to 256 distinct coverage levels, matching optics_gfx_canvas_cpu_pixels' alpha
 * channel).
 *
 * The buffer is refreshed on each call and owned by the canvas; a later draw
 * into the canvas invalidates it. Returns nullptr if `c` is not a CPU canvas.
 * `width`/`height`/`stride` are optional out-params (stride == width). */
OPTICS_GFX_API const uint8_t *optics_gfx_canvas_cpu_coverage(const optics_gfx_canvas *c,
                                                             uint32_t *width, uint32_t *height,
                                                             uint32_t *stride);

#ifdef __cplusplus
}
#endif

#endif /* OPTICS_GFX_CANVAS_CPU_H */
