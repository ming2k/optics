/*
 * Internal optics_gfx_image layout. Images are core GPU resources shared by
 * canvas, scene, and effect. Never installed.
 */
#ifndef OPTICS_GFX_IMAGE_INTERNAL_H
#define OPTICS_GFX_IMAGE_INTERNAL_H

#include "internal.h"
#include <optics/gfx/vulkan.h>

/* Immutable color interpretation shared by an image and every pixel version
 * derived from it. ICC profiles, the params buffer, and the baked LUT are
 * content-independent, so copy-on-write never duplicates them. */
typedef struct optics_gfx_image_color {
    atomic_uint refs;
    optics_gfx_icc_profile *icc;
    optics_gfx_buffer *color_params;
    optics_gfx_bindless_handle color_params_bindless;
    uint64_t color_params_address;
    VkImage lut_image;
    optics_gfx_vk_alloc lut_alloc;
    VkImageView lut_view;
    optics_gfx_bindless_handle lut_bindless;
} optics_gfx_image_color;

/* Pixel-version bookkeeping shared by an image handle and its immutable
 * snapshots. The handle owns one reference; an update that would mutate a
 * pinned version copies the pixels into a fresh image and detaches the handle.
 * The Vulkan objects themselves are not mirrored here: every handle carries its
 * own copy (a snapshot is a memcpy of the image), and the last reference
 * retires them from that copy. */
typedef struct optics_gfx_image_shared {
    atomic_uint refs;
    _Atomic(const void *) canonical;
    atomic_bool deferred_pending;
} optics_gfx_image_shared;

/* How a sampled image's texels become colour. Every image except a 2-plane
 * YCbCr dma-buf import is NONE; an import picks the matrix from the primaries
 * of its content colour space (optics_gfx_image_init_color), because a video
 * producer encodes with the matrix of the gamut it targets. */
typedef enum optics_gfx_ycbcr_matrix : uint32_t {
    OPTICS_GFX_YCBCR_NONE = 0,
    OPTICS_GFX_YCBCR_BT709 = 1,  /* limited range, BT.709 */
    OPTICS_GFX_YCBCR_BT2020 = 2, /* limited range, BT.2020 non-constant luminance */
} optics_gfx_ycbcr_matrix;

/* The planar YCbCr formats. They are sampleable only as dma-buf imports and
 * deliberately absent from optics_gfx_format_to_vk, so every other path
 * (upload, render target, storage, pipeline attachment) rejects them as an
 * unsupported format instead of creating an unusable Vulkan object. */
static inline bool optics_gfx_format_is_ycbcr(optics_gfx_format f) {
    return f == OPTICS_GFX_FORMAT_NV12 || f == OPTICS_GFX_FORMAT_P010;
}

struct optics_gfx_image {
    atomic_uint ref_count;
    optics_gfx_device *device;       /* retained unless device_weak */
    bool device_weak;                /* true for effect-pool transients owned by device state */
    optics_gfx_image_shared *shared; /* non-NULL once a snapshot exists */
    bool mutable;                    /* false for immutable snapshot handles */
    bool append_only;                /* ADR-0193: disjoint region updates skip whole-image COW */
    bool imported;                   /* external dma-buf memory, never written */
    bool snapshot_allowed;           /* false for borrowed imports */
    uint32_t width;
    uint32_t height;
    optics_gfx_format format;
    VkImage image;
    optics_gfx_vk_alloc alloc;
    /* dma-buf memory: [0] alone for a single allocation, one per memory plane
     * for a disjoint import; VK_NULL_HANDLE elsewhere. */
    VkDeviceMemory imported_memory[OPTICS_GFX_VK_MAX_MEMORY_PLANES];
    VkDeviceSize imported_size;
    bool foreign_owned;
    VkImageView view;        /* the sampled view; plane 0 (luma) of a YCbCr import */
    VkImageView view_chroma; /* plane 1 (CbCr) of a YCbCr import; VK_NULL_HANDLE otherwise */
    optics_gfx_bindless_handle bindless;
    optics_gfx_bindless_handle bindless_chroma; /* INVALID unless view_chroma is set */
    optics_gfx_bindless_handle bindless_storage;
    optics_gfx_ycbcr_matrix ycbcr; /* NONE unless view_chroma is set */
    VkImageLayout current_layout;
    bool render_target;

    /* True while this image is the output of a registered pass that has not
     * executed (ADR-0147). The plan is the only writer: registration sets it,
     * execution and pruning clear it. It lives on the image rather than only in
     * the plan because a raw recording path (`optics_gfx_effect_*`, a custom compute
     * pass driven by a bare VkCommandBuffer) has no frame to ask. */
    bool deferred_pending;

    /* ADR-0069/0070 content color space (optics_gfx_image_color_space_desc).
     * NULL selects the format-derived fast path (sRGB for 8-bit, linear for
     * 16F). Shared with every pixel version derived from this image. */
    optics_gfx_image_color *color;
};

/* Resolve an image's content color space from a creation desc's `next`
 * chain (ADR-0069/0070 optics_gfx_image_color_space_desc) and build the
 * GPU-side params block / baked 3D LUT when tagged. Shared by the
 * upload path (optics_gfx_image_create) and the dma-buf import path. */
optics_gfx_result optics_gfx_image_init_color(optics_gfx_device *d, optics_gfx_image *im,
                                              const void *next_chain);
void optics_gfx_image_release_color(optics_gfx_device *d, optics_gfx_image_color *color);

/* Set or query ADR-0147 deferred-pass pending state across an image and any
 * immutable snapshots sharing its current pixel version (`im->shared`). An
 * encoder display list recorded before `optics_gfx_canvas_begin` flushes the
 * frame plan holds a snapshot handle; updating `im->shared` ensures the flush
 * clears the pending state observed when the display list is replayed. */
static inline void optics_gfx_image_set_deferred_pending(optics_gfx_image *im, bool pending) {
    if (!im)
        return;
    im->deferred_pending = pending;
    if (im->shared)
        atomic_store_explicit(&im->shared->deferred_pending, pending, memory_order_release);
}

static inline bool optics_gfx_image_is_deferred_pending(const optics_gfx_image *im) {
    if (!im)
        return false;
    if (im->shared)
        return atomic_load_explicit(&im->shared->deferred_pending, memory_order_acquire);
    return im->deferred_pending;
}

/* Canonical RenderPlan resource handle for an image version. While an immutable
 * snapshot shares its original handle's pixel version (no copy-on-write split),
 * both resolve to the original `optics_gfx_image *` so plan producer/consumer
 * edges match across DisplayList capture and replay. */
static inline const void *optics_gfx_image_plan_handle(const optics_gfx_image *im) {
    if (!im)
        return nullptr;
    if (im->shared) {
        const void *canonical = atomic_load_explicit(&im->shared->canonical, memory_order_acquire);
        if (canonical)
            return canonical;
    }
    return (const void *)im;
}

#endif /* OPTICS_GFX_IMAGE_INTERNAL_H */
