/*
 * Optics graphics devices, surfaces and rendering commands.
 *
 * A host supplies native window handles and schedules frames. Optics manages
 * the graphics surface, swapchain and GPU synchronization. Offscreen rendering
 * can run without a native window (ADR-0235).
 *
 * Individual headers expose the following capabilities.
 *
 *   <optics/gfx/core.h>     always available
 *   <optics/gfx/indexed.h>  depth-tested indexed triangles on supported backends
 *   <optics/gfx/math.h>     always available
 *   <optics/gfx/curve.h>    always available (analytic curve kernel, ADR-0115)
 *   <optics/gfx/sdf.h>      always available (analytic distance fields, ADR-0118)
 *   <optics/gfx/observe.h>  always available (allocation ledger, ADR-0129)
 *   <optics/gfx/shader_abi.h> shader-visible bindless & push-constant ABI
 *   <optics/gfx/vulkan.h>   raw Vulkan handle accessors
 *   <optics/gfx/dmabuf.h>   iff built on Linux (OPTICS_GFX_HAVE_DMABUF)
 *   <optics/gfx/canvas.h>   2D canvas (GPU and CPU backends)
 *   <optics/gfx/storage_kernel.h> synchronous storage-buffer compute
 *   <optics/gfx/compute.h>  Vulkan compute pipelines
 *   <optics/gfx/effect.h>   image effects
 *
 * The optional <optics/text.h> library shapes text and submits glyph runs
 * to optics_gfx_canvas_draw_glyph_run (ADR-0016, ADR-0106).
 */

#ifndef OPTICS_GFX_H
#define OPTICS_GFX_H

#include <optics/gfx/core.h>
#include <optics/gfx/curve.h>
#include <optics/gfx/indexed.h>
#include <optics/gfx/math.h>
#include <optics/gfx/observe.h>
#include <optics/gfx/profile.h>
#include <optics/gfx/sdf.h>
#include <optics/gfx/storage_kernel.h>

#if defined(OPTICS_GFX_HAVE_DMABUF)
#include <optics/gfx/dmabuf.h>
#endif

#include <optics/gfx/canvas.h>
#include <optics/gfx/canvas_helpers.h>
#if !defined(_WIN32) && !defined(__APPLE__) && !defined(__wasi__) && !defined(OPTICS_GFX_NATIVE)
#include <optics/gfx/compute.h>
#include <optics/gfx/effect.h>
#endif

#endif /* OPTICS_GFX_H */
