/*
 * gfx/dmabuf_stub.c - non-Linux stand-in for dmabuf.c.
 *
 * dma-buf import/export is a Linux-only facility (file-descriptor based
 * external memory + sync_file fences). meson swaps this file in for
 * dmabuf.c when the host is not Linux: every public entry point from
 * <optics/gfx/dmabuf.h> keeps its signature and fails with
 * OPTICS_GFX_ERROR_UNSUPPORTED (capability queries report false), so portable
 * callers compile and degrade cleanly.
 */

#include "internal.h"
#include <optics/gfx/dmabuf.h>

bool optics_gfx_dmabuf_supported(const optics_gfx_device *d) {
    (void)d;
    return false;
}

bool optics_gfx_dmabuf_sync_supported(const optics_gfx_device *d) {
    (void)d;
    return false;
}

optics_gfx_result
optics_gfx_canvas_wait_dmabuf_acquire(optics_gfx_canvas *canvas,
                                      const optics_gfx_canvas_wait_dmabuf_acquire_opts *opts) {
    if (!canvas || !opts || !opts->image || opts->acquire_sync_fd < 0)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}

optics_gfx_result
optics_gfx_dmabuf_format_modifiers(optics_gfx_device *d,
                                   const optics_gfx_dmabuf_format_modifiers_opts *opts) {
    if (!d || !opts || !opts->inout_count)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "dma-buf is only available on Linux");
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}

optics_gfx_result optics_gfx_image_import_dmabuf(optics_gfx_device *d,
                                                 const optics_gfx_dmabuf_image_desc *desc,
                                                 optics_gfx_image **out) {
    /* Mirror the Linux implementation's validation order so callers and
     * tests observe the same argument errors on every platform; the
     * capability gap is reported only for a fully-formed desc. */
    if (!d || !desc || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (desc->type != OPTICS_GFX_TYPE_DMABUF_IMAGE_DESC) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "desc->type != OPTICS_GFX_TYPE_DMABUF_IMAGE_DESC");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->width == 0 || desc->height == 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "dmabuf image zero-extent");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->plane_count != 1) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "only single-plane dma-buf import supported");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    if (desc->has_acquire_sync_fd && desc->acquire_sync_fd < 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "dma-buf acquire_sync_fd is invalid");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    const optics_gfx_dmabuf_plane *plane = &desc->planes[0];
    if (plane->fd < 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "dma-buf plane fd is invalid");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (plane->stride == 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "dma-buf plane stride is zero");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "dma-buf import is only available on Linux");
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}

bool optics_gfx_surface_exportable(const optics_gfx_surface *s) {
    return false;
}
uint64_t optics_gfx_surface_dmabuf_modifier(const optics_gfx_surface *s) {
    return UINT64_MAX;
}
uint32_t optics_gfx_surface_dmabuf_stride(const optics_gfx_surface *s) {
    return 0;
}
void optics_gfx_surface_dmabuf_lease_release(optics_gfx_surface_dmabuf_lease *l) {}
#ifdef OPTICS_GFX_NATIVE
/* Vulkan supports completion fences independently of dma-buf imports. */
optics_gfx_result optics_gfx_frame_request_completion_fd(optics_gfx_frame *f) {
    return f ? OPTICS_GFX_ERROR_UNSUPPORTED : OPTICS_GFX_ERROR_INVALID_ARGUMENT;
}
optics_gfx_result optics_gfx_frame_take_completion_fd(optics_gfx_frame *f, int *out) {
    if (!f || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = -1;
    return OPTICS_GFX_ERROR_INVALID_STATE;
}
#endif
optics_gfx_result optics_gfx_surface_export_dmabuf(optics_gfx_surface *s, int *out_fd,
                                                   optics_gfx_surface_dmabuf_lease **out_lease) {
    if (!s || !out_fd || !out_lease)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_fd = -1;
    *out_lease = nullptr;
    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "dma-buf export is only available on Linux");
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}

optics_gfx_result
optics_gfx_surface_export_dmabuf_explicit(optics_gfx_surface *s, int *out_fd, int *out_sync_fd,
                                          optics_gfx_surface_dmabuf_lease **out_lease) {
    if (!s || !out_fd || !out_sync_fd || !out_lease)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_fd = -1;
    *out_sync_fd = -1;
    *out_lease = nullptr;
    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "dma-buf export is only available on Linux");
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}

optics_gfx_result optics_gfx_surface_export_dmabuf_pooled(optics_gfx_surface *s, int *out_fd) {
    if (!s || !out_fd)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_fd = -1;
    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "dma-buf export is only available on Linux");
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}

optics_gfx_result optics_gfx_surface_export_dmabuf_pooled_explicit(optics_gfx_surface *s,
                                                                   int *out_fd, int *out_sync_fd) {
    if (!s || !out_fd || !out_sync_fd)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_fd = -1;
    *out_sync_fd = -1;
    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "dma-buf export is only available on Linux");
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}
