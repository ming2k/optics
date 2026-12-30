/* Device-local pipelines and dispatch for blur, backdrop and shadow.
 * Transient leases and persistent frame-slot filters have separate lifetimes. */
#include "../compute/internal.h" /* optics_gfx_compute_pipeline_make_device_weak */
#include "../vulkan/frame.h"
#include "../vulkan/image_internal.h" /* struct optics_gfx_image layout */
#include "../vulkan/spirv.h"
#include "pool.h"
#include <optics/gfx/compute.h>
#include <optics/gfx/effect.h>
#include <optics/gfx/vulkan.h>

#include <math.h>
#include <stdalign.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <float.h>

/* Baked SPIR-V bytecode via C23 #embed. */
alignas(uint32_t) static const unsigned char effect_blur_comp_spv[] = {
#embed "effect_blur.comp.spv"
};
alignas(uint32_t) static const unsigned char effect_blur_16f_comp_spv[] = {
#embed "effect_blur_16f.comp.spv"
};
alignas(uint32_t) static const unsigned char effect_backdrop_comp_spv[] = {
#embed "effect_backdrop.comp.spv"
};
alignas(uint32_t) static const unsigned char effect_backdrop_16f_comp_spv[] = {
#embed "effect_backdrop_16f.comp.spv"
};
alignas(uint32_t) static const unsigned char effect_shadow_comp_spv[] = {
#embed "effect_shadow.comp.spv"
};
alignas(uint32_t) static const unsigned char effect_shadow_16f_comp_spv[] = {
#embed "effect_shadow_16f.comp.spv"
};

OPTICS_GFX_ASSERT_SPV_SIZE(effect_blur_comp_spv);
OPTICS_GFX_ASSERT_SPV_SIZE(effect_blur_16f_comp_spv);
OPTICS_GFX_ASSERT_SPV_SIZE(effect_backdrop_comp_spv);
OPTICS_GFX_ASSERT_SPV_SIZE(effect_backdrop_16f_comp_spv);
OPTICS_GFX_ASSERT_SPV_SIZE(effect_shadow_comp_spv);
OPTICS_GFX_ASSERT_SPV_SIZE(effect_shadow_16f_comp_spv);

typedef struct effect_blur_push {
    uint32_t in_handle;
    uint32_t sampler_handle;
    uint32_t out_handle;
    uint32_t width;
    uint32_t height;
    int32_t radius;
    float sigma;
    uint32_t axis; /* 0 = horizontal, 1 = vertical */
} effect_blur_push;
static_assert(sizeof(effect_blur_push) == 32, "effect_blur_push must match shader layout");

typedef struct effect_backdrop_push {
    uint32_t in_handle;
    uint32_t sampler_handle;
    uint32_t out_handle;
    uint32_t input_width;
    uint32_t input_height;
    uint32_t output_width;
    uint32_t output_height;
    float offset;
    uint32_t mode; /* 0 = downsample, 1 = upsample, 2 = copy */
    uint32_t origin_x;
    uint32_t origin_y;
    uint32_t region_width;
    uint32_t region_height;
} effect_backdrop_push;
static_assert(sizeof(effect_backdrop_push) == 52, "effect_backdrop_push must match shader layout");

typedef struct effect_shadow_push {
    uint32_t in_handle;
    uint32_t sampler_handle;
    uint32_t out_handle;
    uint32_t width;
    uint32_t height;
    int32_t radius;
    float sigma;
    uint32_t mode; /* 0 = horizontal, 1 = vertical, 2 = combine */
    float offset_x;
    float offset_y;
    float tint_r;
    float tint_g;
    float tint_b;
    float alpha;
} effect_shadow_push;
static_assert(sizeof(effect_shadow_push) == 56, "effect_shadow_push must match shader layout");

typedef struct effect_shader_variant {
    const unsigned char *bytes;
    size_t size;
    uint32_t push_bytes;
} effect_shader_variant;

#define EFFECT_SHADER_VARIANTS 2u

static const effect_shader_variant effect_blur_variants[EFFECT_SHADER_VARIANTS] = {
    [0] = {effect_blur_comp_spv, sizeof(effect_blur_comp_spv), sizeof(effect_blur_push)},
    [1] = {effect_blur_16f_comp_spv, sizeof(effect_blur_16f_comp_spv), sizeof(effect_blur_push)},
};
static const effect_shader_variant effect_backdrop_variants[EFFECT_SHADER_VARIANTS] = {
    [0] = {effect_backdrop_comp_spv, sizeof(effect_backdrop_comp_spv),
           sizeof(effect_backdrop_push)},
    [1] = {effect_backdrop_16f_comp_spv, sizeof(effect_backdrop_16f_comp_spv),
           sizeof(effect_backdrop_push)},
};
static const effect_shader_variant effect_shadow_variants[EFFECT_SHADER_VARIANTS] = {
    [0] = {effect_shadow_comp_spv, sizeof(effect_shadow_comp_spv), sizeof(effect_shadow_push)},
    [1] = {effect_shadow_16f_comp_spv, sizeof(effect_shadow_16f_comp_spv),
           sizeof(effect_shadow_push)},
};

static_assert(sizeof(optics_gfx_effect_blur_desc) == 32,
              "optics_gfx_effect_blur_desc ABI size changed; use its next chain instead");
static_assert(sizeof(optics_gfx_effect_blur_regions_desc) == 32,
              "optics_gfx_effect_blur_regions_desc ABI layout changed unexpectedly");
static_assert(sizeof(optics_gfx_effect_shadow_desc) == 56,
              "optics_gfx_effect_shadow_desc ABI size changed; use its next chain instead");

#define EFFECT_BLUR_WG 16u
#define EFFECT_BLUR_RADIUS_MAX 64

/* ------------------------------------------------------------------ */
/*  Module state                                                      */
/* ------------------------------------------------------------------ */

typedef struct effect_state {
    optics_gfx_platform_mutex lock;
    /* Pipeline slots, indexed by storage class: [0] rgba8, [1] rgba16f
     * (ADR-0069: 16F for working-space content when the device
     * advertises rgba16f storage). Lazily built; shared across calls. */
    optics_gfx_compute_pipeline *blur_pipelines[2];
    optics_gfx_compute_pipeline *backdrop_pipelines[2]; /* fixed-cost live-compositor filter */
    optics_gfx_compute_pipeline *shadow_pipelines[2];   /* ADR-0074 drop-shadow operator */
    bool storage_16f_supported; /* VK_FORMAT_R16G16B16A16_SFLOAT STORAGE_IMAGE */
    effect_pools pools;
} effect_state;

typedef struct blur_filter_slot {
    uint32_t width;
    uint32_t height;
    optics_gfx_format format;
    optics_gfx_image *output;
    bool valid;
} blur_filter_slot;

struct optics_gfx_blur_filter {
    atomic_uint ref_count;
    optics_gfx_device *device; /* retained */
    optics_gfx_image *half;
    optics_gfx_image *quarter;
    uint32_t scratch_width;
    uint32_t scratch_height;
    optics_gfx_format scratch_format;
    blur_filter_slot slots[OPTICS_GFX_MAX_FRAMES_IN_FLIGHT];
};

/* Parameters a deferred blur pass replays (ADR-0147). Copied into the
 * frame's plan arena, so the descriptor and region list may live on the
 * caller's stack. */
typedef struct blur_plan_params {
    effect_state *st;
    optics_gfx_device *device;
    optics_gfx_image *input;
    optics_gfx_image *half;
    optics_gfx_image *quarter;
    optics_gfx_image *output;
    float sigma;
    bool is16f;
    uint32_t region_count;
    optics_gfx_effect_region regions[];
} blur_plan_params;

static void record_backdrop_filter(effect_state *st, optics_gfx_device *device, VkCommandBuffer cmd,
                                   optics_gfx_image *input, optics_gfx_image *half,
                                   optics_gfx_image *quarter, optics_gfx_image *output,
                                   float requested_sigma, const optics_gfx_effect_region *regions,
                                   uint32_t region_count, bool is16f);

static void blur_pass_record(void *raw, VkCommandBuffer cmd) {
    blur_plan_params *p = raw;
    if (!p || cmd == VK_NULL_HANDLE)
        return;
    record_backdrop_filter(p->st, p->device, cmd, p->input, p->half, p->quarter, p->output,
                           p->sigma, p->region_count ? p->regions : nullptr, p->region_count,
                           p->is16f);
}

typedef struct shadow_filter_slot {
    uint32_t width;
    uint32_t height;
    optics_gfx_format format;
    optics_gfx_image *output;
} shadow_filter_slot;

/* Parameters a deferred shadow pass replays (ADR-0147). The descriptor's
 * scalar policy is copied by value, so the caller's stack copy may die. */
typedef struct shadow_plan_params {
    effect_state *st;
    optics_gfx_device *device;
    optics_gfx_image *mask;
    optics_gfx_image *ping;
    optics_gfx_image *pong;
    optics_gfx_image *output;
    optics_gfx_effect_shadow_desc desc;
} shadow_plan_params;

static optics_gfx_result record_shadow_dispatch(effect_state *st, optics_gfx_device *d,
                                                VkCommandBuffer cmd, optics_gfx_image *mask,
                                                optics_gfx_image *ping, optics_gfx_image *pong,
                                                optics_gfx_image *output,
                                                const optics_gfx_effect_shadow_desc *desc,
                                                bool is16f);

static void shadow_pass_record(void *raw, VkCommandBuffer cmd) {
    shadow_plan_params *p = raw;
    if (!p || cmd == VK_NULL_HANDLE)
        return;
    (void)record_shadow_dispatch(
        p->st, p->device, cmd, p->mask, p->ping, p->pong, p->output, &p->desc,
        optics_gfx_image_format(p->mask) == OPTICS_GFX_FORMAT_RGBA16_SFLOAT);
}

struct optics_gfx_shadow_filter {
    atomic_uint ref_count;
    optics_gfx_device *device; /* retained */
    optics_gfx_image *ping;
    optics_gfx_image *pong;
    uint32_t scratch_width;
    uint32_t scratch_height;
    optics_gfx_format scratch_format;
    shadow_filter_slot slots[OPTICS_GFX_MAX_FRAMES_IN_FLIGHT];
};

static void effect_state_destroy(optics_gfx_device *d) {
    effect_state *st = d->effect_state;
    if (!st)
        return;

    effect_pools_destroy(d, &st->pools);
    if (st->blur_pipelines[0])
        optics_gfx_compute_pipeline_release(st->blur_pipelines[0]);
    if (st->blur_pipelines[1])
        optics_gfx_compute_pipeline_release(st->blur_pipelines[1]);
    if (st->backdrop_pipelines[0])
        optics_gfx_compute_pipeline_release(st->backdrop_pipelines[0]);
    if (st->backdrop_pipelines[1])
        optics_gfx_compute_pipeline_release(st->backdrop_pipelines[1]);
    if (st->shadow_pipelines[0])
        optics_gfx_compute_pipeline_release(st->shadow_pipelines[0]);
    if (st->shadow_pipelines[1])
        optics_gfx_compute_pipeline_release(st->shadow_pipelines[1]);
    optics_gfx_platform_mutex_destroy(&st->lock);
    optics_gfx_internal_free(d, st);
    d->effect_state = nullptr;
    d->effect_state_destroy = nullptr;
}

static effect_state *effect_state_get_or_init(optics_gfx_device *d) {
    optics_gfx_platform_mutex_lock(&d->module_state_lock);
    effect_state *published = d->effect_state;
    optics_gfx_platform_mutex_unlock(&d->module_state_lock);
    if (published)
        return published;

    effect_state *candidate = optics_gfx_internal_alloc(d, sizeof(*candidate));
    if (!candidate)
        return nullptr;
    if (!optics_gfx_platform_mutex_init(&candidate->lock)) {
        optics_gfx_internal_free(d, candidate);
        return nullptr;
    }
    /* rgba16f storage is an optional format feature; resolve once per
     * device (ADR-0069's "effects accept 16F when the device advertises
     * the format features"). */
    {
        VkFormatProperties props;
        vkGetPhysicalDeviceFormatProperties(d->physical_device, VK_FORMAT_R16G16B16A16_SFLOAT,
                                            &props);
        candidate->storage_16f_supported =
            (props.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0;
    }

    optics_gfx_platform_mutex_lock(&d->module_state_lock);
    if (!d->effect_state) {
        d->effect_state = candidate;
        d->effect_state_destroy = effect_state_destroy;
        published = candidate;
        candidate = nullptr;
    } else {
        published = d->effect_state;
    }
    optics_gfx_platform_mutex_unlock(&d->module_state_lock);

    if (candidate) {
        optics_gfx_platform_mutex_destroy(&candidate->lock);
        optics_gfx_internal_free(d, candidate);
    }
    return published;
}

/* ------------------------------------------------------------------ */
/*  Pipeline build                                                    */
/* ------------------------------------------------------------------ */

static optics_gfx_result ensure_pipeline(optics_gfx_device *d, optics_gfx_compute_pipeline **slot,
                                         const effect_shader_variant *variant) {
    if (*slot)
        return OPTICS_GFX_OK;
    optics_gfx_compute_pipeline_desc pdesc = {
        .type = OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC,
        .spirv = (const uint32_t *)variant->bytes,
        .spirv_word_count = variant->size / sizeof(uint32_t),
        .push_constant_bytes = variant->push_bytes,
    };
    optics_gfx_result r = optics_gfx_compute_pipeline_create(d, &pdesc, slot);
    if (r != OPTICS_GFX_OK)
        return r;
    /* The pipeline lives in per-device module state and is released
     * by effect_state_destroy inside optics_gfx_device_release; a strong
     * device ref would cycle and leak the whole device. */
    optics_gfx_compute_pipeline_make_device_weak(*slot);
    return OPTICS_GFX_OK;
}

static optics_gfx_result ensure_blur_pipeline(optics_gfx_device *d, effect_state *st, bool is16f,
                                              optics_gfx_format storage_format) {
    (void)storage_format;
    uint32_t variant = is16f ? 1u : 0u;
    return ensure_pipeline(d, &st->blur_pipelines[variant], &effect_blur_variants[variant]);
}

static optics_gfx_result ensure_backdrop_pipeline(optics_gfx_device *d, effect_state *st,
                                                  bool is16f, optics_gfx_format storage_format) {
    (void)storage_format;
    uint32_t variant = is16f ? 1u : 0u;
    return ensure_pipeline(d, &st->backdrop_pipelines[variant], &effect_backdrop_variants[variant]);
}

static optics_gfx_result ensure_shadow_pipeline(optics_gfx_device *d, effect_state *st, bool is16f,
                                                optics_gfx_format storage_format) {
    (void)storage_format;
    uint32_t variant = is16f ? 1u : 0u;
    return ensure_pipeline(d, &st->shadow_pipelines[variant], &effect_shadow_variants[variant]);
}

/* Storage/intermediate format for an effect input (ADR-0069): 8-bit
 * SDR content keeps the historic RGBA8 path; 16F working-space content
 * stays 16F so blurring runs in linear light — when the device
 * advertises rgba16f storage. */
static optics_gfx_result effect_resolve_storage(effect_state *st, const optics_gfx_image *in,
                                                optics_gfx_format *out, bool *out_16f) {
    if (in->format == OPTICS_GFX_FORMAT_RGBA8_UNORM ||
        in->format == OPTICS_GFX_FORMAT_BGRA8_UNORM) {
        *out = OPTICS_GFX_FORMAT_RGBA8_UNORM;
        *out_16f = false;
        return OPTICS_GFX_OK;
    }
    if (in->format == OPTICS_GFX_FORMAT_RGBA16_SFLOAT) {
        if (!st->storage_16f_supported) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                            "16F effect input needs rgba16f storage support on this device");
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        }
        *out = OPTICS_GFX_FORMAT_RGBA16_SFLOAT;
        *out_16f = true;
        return OPTICS_GFX_OK;
    }
    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                    "effect input format not supported (use RGBA8/BGRA8_UNORM or RGBA16_SFLOAT)");
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}

/* ------------------------------------------------------------------ */
/*  Barrier helpers                                                   */
/* ------------------------------------------------------------------ */

/* Emit a compute-write → compute-read barrier on `image`, no layout
 * transition (image stays in GENERAL). Used between the two passes
 * and after the final pass. */
static void barrier_compute_write_to_read(VkCommandBuffer cmd, VkImage image) {
    VkImageMemoryBarrier2 b = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
        .dstStageMask =
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
        .dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
        .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .image = image,
        .subresourceRange =
            {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .levelCount = 1,
                .layerCount = 1,
            },
    };
    VkDependencyInfo di = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &b,
    };
    vkCmdPipelineBarrier2(cmd, &di);
}

/* A reusable frame-slot image may have been sampled by the slot's previous
 * submission. begin_frame waited that slot's fence; this barrier expresses
 * the device-side read/write dependency before the next compute overwrite. */
static void barrier_reuse_to_compute_write(VkCommandBuffer cmd, VkImage image) {
    VkImageMemoryBarrier2 b = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask =
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
        .srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
        .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .image = image,
        .subresourceRange =
            {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .levelCount = 1,
                .layerCount = 1,
            },
    };
    VkDependencyInfo di = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &b,
    };
    vkCmdPipelineBarrier2(cmd, &di);
}

static void barrier_compute_write_to_write(VkCommandBuffer cmd, VkImage image) {
    VkImageMemoryBarrier2 barrier = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        .dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
        .newLayout = VK_IMAGE_LAYOUT_GENERAL,
        .image = image,
        .subresourceRange =
            {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .levelCount = 1,
                .layerCount = 1,
            },
    };
    VkDependencyInfo info = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &barrier,
    };
    vkCmdPipelineBarrier2(cmd, &info);
}

static optics_gfx_result record_blur_dispatch(effect_state *st, optics_gfx_device *d,
                                              VkCommandBuffer cmd, optics_gfx_image *in,
                                              optics_gfx_image *intermediate,
                                              optics_gfx_image *output, float requested_sigma,
                                              bool is16f) {
    float sigma = requested_sigma;
    if (!(sigma == sigma) || sigma < 0.0f)
        sigma = 0.0f;
    if (sigma > OPTICS_GFX_EFFECT_BLUR_SIGMA_MAX)
        sigma = OPTICS_GFX_EFFECT_BLUR_SIGMA_MAX;
    int32_t radius = (int32_t)ceilf(3.0f * sigma);
    if (radius > EFFECT_BLUR_RADIUS_MAX)
        radius = EFFECT_BLUR_RADIUS_MAX;

    barrier_reuse_to_compute_write(cmd, intermediate->image);
    barrier_reuse_to_compute_write(cmd, output->image);

    optics_gfx_bindless_handle sampler_h = optics_gfx_device_default_sampler_handle(d);
    effect_blur_push pc = {
        .in_handle = in->bindless,
        .sampler_handle = sampler_h,
        .out_handle = intermediate->bindless_storage,
        .width = in->width,
        .height = in->height,
        .radius = radius,
        .sigma = (sigma <= 0.0f) ? 1.0f : sigma,
        .axis = 0u,
    };
    uint32_t gx = (in->width + EFFECT_BLUR_WG - 1) / EFFECT_BLUR_WG;
    uint32_t gy = (in->height + EFFECT_BLUR_WG - 1) / EFFECT_BLUR_WG;
    optics_gfx_compute_dispatch(
        &(optics_gfx_compute_dispatch_opts){.cmd = cmd,
                                            .pipeline = st->blur_pipelines[is16f ? 1 : 0],
                                            .push_constants = &pc,
                                            .push_bytes = sizeof(pc),
                                            .group_x = gx,
                                            .group_y = gy,
                                            .group_z = 1});

    barrier_compute_write_to_read(cmd, intermediate->image);

    pc.in_handle = intermediate->bindless;
    pc.out_handle = output->bindless_storage;
    pc.axis = 1u;
    optics_gfx_compute_dispatch(
        &(optics_gfx_compute_dispatch_opts){.cmd = cmd,
                                            .pipeline = st->blur_pipelines[is16f ? 1 : 0],
                                            .push_constants = &pc,
                                            .push_bytes = sizeof(pc),
                                            .group_x = gx,
                                            .group_y = gy,
                                            .group_z = 1});

    barrier_compute_write_to_read(cmd, output->image);
    return OPTICS_GFX_OK;
}

/* ------------------------------------------------------------------ */
/*  Public: optics_gfx_effect_blur                                          */
/* ------------------------------------------------------------------ */

optics_gfx_result optics_gfx_effect_blur(const optics_gfx_effect_blur_opts *opts) {
    if (!opts || !opts->cmd || !opts->desc || !opts->out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    VkCommandBuffer cmd = opts->cmd;
    const optics_gfx_effect_blur_desc *desc = opts->desc;
    optics_gfx_image **out = opts->out;
    if (desc->type != OPTICS_GFX_TYPE_EFFECT_BLUR_DESC) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "desc->type != OPTICS_GFX_TYPE_EFFECT_BLUR_DESC");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->next) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "exact blur does not accept reusable-blur extensions");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (!desc->input) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "blur input is null");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    optics_gfx_image *in = desc->input;
    /* This primitive records straight into `cmd` and does not participate in the
     * plan, so it can neither require producers nor be pruned. What it MUST not do
     * is sample an output whose pass has not run: that reads last frame's pixels
     * under this frame's handle (ADR-0147). Checked here — after every descriptor
     * field has been validated and before the image is dereferenced, so a garbage
     * pointer in a validation test still gets the argument error it expects. */
    if (optics_gfx_image_is_deferred_pending(in)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE,
                        "exact blur input is a deferred pass output that has not executed; "
                        "materialize it or use optics_gfx_blur_filter_apply instead");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    optics_gfx_device *d = in->device;
    if (in->bindless == OPTICS_GFX_BINDLESS_INVALID) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "blur input lacks sampled bindless handle");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    *out = nullptr;

    effect_state *st = effect_state_get_or_init(d);
    if (!st)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;

    /* 8-bit SDR content takes the historic RGBA8 path; 16F working-space
     * content stays 16F so the blur runs in linear light (ADR-0069). */
    optics_gfx_format storage_format;
    bool is16f;
    optics_gfx_result rr = effect_resolve_storage(st, in, &storage_format, &is16f);
    if (rr != OPTICS_GFX_OK)
        return rr;

    optics_gfx_platform_mutex_lock(&st->lock);

    optics_gfx_result r = ensure_blur_pipeline(d, st, is16f, storage_format);

    effect_images images = {};
    if (r == OPTICS_GFX_OK)
        r = effect_pools_acquire(d, &st->pools,
                                 &(effect_request){.width = in->width,
                                                   .height = in->height,
                                                   .format = storage_format,
                                                   .needs_pong = false},
                                 &images);
    optics_gfx_platform_mutex_unlock(&st->lock);
    if (r != OPTICS_GFX_OK)
        return r;

    r = record_blur_dispatch(st, d, cmd, in, images.ping, images.output, desc->sigma, is16f);
    if (r != OPTICS_GFX_OK)
        return r;
    *out = images.output;
    return OPTICS_GFX_OK;
}

/* ------------------------------------------------------------------ */
/*  Public: optics_gfx_effect_shadow                                        */
/* ------------------------------------------------------------------ */

#define EFFECT_SHADOW_WG 16u
#define EFFECT_SHADOW_RADIUS_MAX 64

static bool effect_finite(float v) {
    return v == v && v > -FLT_MAX && v < FLT_MAX;
}

static optics_gfx_result record_shadow_dispatch(effect_state *st, optics_gfx_device *d,
                                                VkCommandBuffer cmd, optics_gfx_image *mask,
                                                optics_gfx_image *ping, optics_gfx_image *pong,
                                                optics_gfx_image *output,
                                                const optics_gfx_effect_shadow_desc *desc,
                                                bool is16f) {
    float sigma = desc->blur;
    if (!(sigma == sigma) || sigma < 0.0f)
        sigma = 0.0f;
    if (sigma > OPTICS_GFX_EFFECT_SHADOW_BLUR_MAX)
        sigma = OPTICS_GFX_EFFECT_SHADOW_BLUR_MAX;
    int32_t radius = (int32_t)ceilf(3.0f * sigma);
    if (radius > EFFECT_SHADOW_RADIUS_MAX)
        radius = EFFECT_SHADOW_RADIUS_MAX;

    barrier_reuse_to_compute_write(cmd, ping->image);
    barrier_reuse_to_compute_write(cmd, pong->image);
    barrier_reuse_to_compute_write(cmd, output->image);

    optics_gfx_bindless_handle sampler_h = optics_gfx_device_default_sampler_handle(d);
    uint32_t gx = (mask->width + EFFECT_SHADOW_WG - 1) / EFFECT_SHADOW_WG;
    uint32_t gy = (mask->height + EFFECT_SHADOW_WG - 1) / EFFECT_SHADOW_WG;

    float alpha = desc->alpha;
    if (!(alpha == alpha) || alpha < 0.0f)
        alpha = 0.0f;
    if (alpha > 1.0f)
        alpha = 1.0f;

    effect_shadow_push pc = {
        .in_handle = mask->bindless,
        .sampler_handle = sampler_h,
        .out_handle = ping->bindless_storage,
        .width = mask->width,
        .height = mask->height,
        .radius = radius,
        .sigma = (sigma <= 0.0f) ? 1.0f : sigma,
        .mode = 0u,
        .offset_x = desc->offset_x,
        .offset_y = desc->offset_y,
        .tint_r = desc->tint_red,
        .tint_g = desc->tint_green,
        .tint_b = desc->tint_blue,
        .alpha = alpha,
    };
    optics_gfx_compute_pipeline *pipeline = st->shadow_pipelines[is16f ? 1 : 0];

    /* Pass 0: horizontal Gaussian over the mask alpha → ping. */
    optics_gfx_compute_dispatch(&(optics_gfx_compute_dispatch_opts){.cmd = cmd,
                                                                    .pipeline = pipeline,
                                                                    .push_constants = &pc,
                                                                    .push_bytes = sizeof(pc),
                                                                    .group_x = gx,
                                                                    .group_y = gy,
                                                                    .group_z = 1});
    barrier_compute_write_to_read(cmd, ping->image);

    /* Pass 1: vertical Gaussian over ping → pong. */
    pc.in_handle = ping->bindless;
    pc.out_handle = pong->bindless_storage;
    pc.mode = 1u;
    optics_gfx_compute_dispatch(&(optics_gfx_compute_dispatch_opts){.cmd = cmd,
                                                                    .pipeline = pipeline,
                                                                    .push_constants = &pc,
                                                                    .push_bytes = sizeof(pc),
                                                                    .group_x = gx,
                                                                    .group_y = gy,
                                                                    .group_z = 1});
    barrier_compute_write_to_read(cmd, pong->image);

    /* Pass 2: combine — sample pong at (p - offset), tint, premultiply. */
    pc.in_handle = pong->bindless;
    pc.out_handle = output->bindless_storage;
    pc.mode = 2u;
    optics_gfx_compute_dispatch(&(optics_gfx_compute_dispatch_opts){.cmd = cmd,
                                                                    .pipeline = pipeline,
                                                                    .push_constants = &pc,
                                                                    .push_bytes = sizeof(pc),
                                                                    .group_x = gx,
                                                                    .group_y = gy,
                                                                    .group_z = 1});
    barrier_compute_write_to_read(cmd, output->image);
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_effect_shadow(const optics_gfx_effect_shadow_opts *opts) {
    if (!opts || !opts->cmd || !opts->desc || !opts->out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    VkCommandBuffer cmd = opts->cmd;
    const optics_gfx_effect_shadow_desc *desc = opts->desc;
    optics_gfx_image **out = opts->out;
    if (desc->type != OPTICS_GFX_TYPE_EFFECT_SHADOW_DESC) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "desc->type != OPTICS_GFX_TYPE_EFFECT_SHADOW_DESC");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->next) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "shadow does not accept extensions yet");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (!desc->input) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "shadow input is null");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (!effect_finite(desc->offset_x) || !effect_finite(desc->offset_y) ||
        !effect_finite(desc->tint_red) || !effect_finite(desc->tint_green) ||
        !effect_finite(desc->tint_blue) || !effect_finite(desc->alpha) ||
        !effect_finite(desc->blur)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "shadow parameters must be finite");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    optics_gfx_image *in = desc->input;
    /* Same rule as the exact blur, and the same placement: after descriptor
     * validation, before the image is dereferenced. */
    if (optics_gfx_image_is_deferred_pending(in)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE,
                        "exact shadow input is a deferred pass output that has not executed; "
                        "materialize it or use optics_gfx_shadow_filter_apply instead");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    optics_gfx_device *d = in->device;
    if (in->bindless == OPTICS_GFX_BINDLESS_INVALID) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "shadow input lacks sampled bindless handle");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    *out = nullptr;

    effect_state *st = effect_state_get_or_init(d);
    if (!st)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;

    optics_gfx_format storage_format;
    bool is16f;
    optics_gfx_result rr = effect_resolve_storage(st, in, &storage_format, &is16f);
    if (rr != OPTICS_GFX_OK)
        return rr;

    optics_gfx_platform_mutex_lock(&st->lock);

    optics_gfx_result r = ensure_shadow_pipeline(d, st, is16f, storage_format);

    effect_images images = {};
    if (r == OPTICS_GFX_OK)
        r = effect_pools_acquire(d, &st->pools,
                                 &(effect_request){.width = in->width,
                                                   .height = in->height,
                                                   .format = storage_format,
                                                   .needs_pong = true},
                                 &images);
    optics_gfx_platform_mutex_unlock(&st->lock);
    if (r != OPTICS_GFX_OK)
        return r;

    r = record_shadow_dispatch(st, d, cmd, in, images.ping, images.pong, images.output, desc,
                               is16f);
    if (r != OPTICS_GFX_OK)
        return r;
    *out = images.output;
    return OPTICS_GFX_OK;
}

/* ------------------------------------------------------------------ */
/*  Reusable frame-slot realtime blur                                 */
/* ------------------------------------------------------------------ */

optics_gfx_result optics_gfx_blur_filter_create(optics_gfx_device *device,
                                                optics_gfx_blur_filter **out) {
    if (!device || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    optics_gfx_blur_filter *filter = optics_gfx_internal_alloc(device, sizeof(*filter));
    if (!filter)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    atomic_init(&filter->ref_count, 1u);
    filter->device = optics_gfx_device_retain(device);
    *out = filter;
    return OPTICS_GFX_OK;
}

optics_gfx_blur_filter *optics_gfx_blur_filter_retain(optics_gfx_blur_filter *filter) {
    if (filter)
        atomic_fetch_add_explicit(&filter->ref_count, 1u, memory_order_relaxed);
    return filter;
}

void optics_gfx_blur_filter_release(optics_gfx_blur_filter *filter) {
    if (!filter)
        return;
    if (atomic_fetch_sub_explicit(&filter->ref_count, 1u, memory_order_acq_rel) != 1u)
        return;
    optics_gfx_device *device = filter->device;
    if (filter->quarter)
        optics_gfx_image_release(filter->quarter);
    if (filter->half)
        optics_gfx_image_release(filter->half);
    for (uint32_t i = 0; i < OPTICS_GFX_MAX_FRAMES_IN_FLIGHT; ++i) {
        if (filter->slots[i].output)
            optics_gfx_image_release(filter->slots[i].output);
    }
    optics_gfx_internal_free(device, filter);
    optics_gfx_device_release(device);
}

static optics_gfx_result blur_filter_ensure_scratch(optics_gfx_blur_filter *filter, uint32_t in_w,
                                                    uint32_t in_h,
                                                    optics_gfx_format storage_format) {
    if (filter->half && filter->quarter && filter->scratch_width == in_w &&
        filter->scratch_height == in_h && filter->scratch_format == storage_format)
        return OPTICS_GFX_OK;

    if (filter->quarter)
        optics_gfx_image_release(filter->quarter);
    if (filter->half)
        optics_gfx_image_release(filter->half);
    filter->half = nullptr;
    filter->quarter = nullptr;

    uint32_t half_width = (in_w + 1u) / 2u;
    uint32_t half_height = (in_h + 1u) / 2u;
    uint32_t quarter_width = (half_width + 1u) / 2u;
    uint32_t quarter_height = (half_height + 1u) / 2u;
    optics_gfx_result r = optics_gfx_image_create(
        filter->device,
        &(optics_gfx_image_desc){.type = OPTICS_GFX_TYPE_IMAGE_DESC,
                                 .width = half_width,
                                 .height = half_height,
                                 .format = storage_format,
                                 .usage = OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE},
        &filter->half);
    if (r != OPTICS_GFX_OK)
        return r;
    r = optics_gfx_image_create(
        filter->device,
        &(optics_gfx_image_desc){.type = OPTICS_GFX_TYPE_IMAGE_DESC,
                                 .width = quarter_width,
                                 .height = quarter_height,
                                 .format = storage_format,
                                 .usage = OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE},
        &filter->quarter);
    if (r != OPTICS_GFX_OK) {
        optics_gfx_image_release(filter->half);
        filter->half = nullptr;
        return r;
    }
    filter->scratch_width = in_w;
    filter->scratch_height = in_h;
    filter->scratch_format = storage_format;
    return OPTICS_GFX_OK;
}

static optics_gfx_result blur_filter_ensure_slot(optics_gfx_blur_filter *filter, uint32_t index,
                                                 const optics_gfx_image *input,
                                                 optics_gfx_format storage_format) {
    blur_filter_slot *slot = &filter->slots[index];
    if (slot->output && slot->width == input->width && slot->height == input->height &&
        slot->format == storage_format)
        return OPTICS_GFX_OK;

    if (slot->output)
        optics_gfx_image_release(slot->output);
    *slot = (blur_filter_slot){};

    optics_gfx_result r = optics_gfx_image_create(
        filter->device,
        &(optics_gfx_image_desc){.type = OPTICS_GFX_TYPE_IMAGE_DESC,
                                 .width = input->width,
                                 .height = input->height,
                                 .format = storage_format,
                                 .usage = OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE},
        &slot->output);
    if (r != OPTICS_GFX_OK)
        return r;
    slot->width = input->width;
    slot->height = input->height;
    slot->format = storage_format;
    return OPTICS_GFX_OK;
}

static bool map_effect_region(const optics_gfx_effect_region *region, uint32_t root_width,
                              uint32_t root_height, uint32_t output_width, uint32_t output_height,
                              uint32_t *out_x, uint32_t *out_y, uint32_t *out_width,
                              uint32_t *out_height) {
    uint64_t x0 = region->x < root_width ? region->x : root_width;
    uint64_t y0 = region->y < root_height ? region->y : root_height;
    uint64_t x1 = (uint64_t)region->x + region->width;
    uint64_t y1 = (uint64_t)region->y + region->height;
    if (x1 > root_width)
        x1 = root_width;
    if (y1 > root_height)
        y1 = root_height;
    if (x1 <= x0 || y1 <= y0)
        return false;

    /* Map outward so a fractional pyramid edge can never discard a source
     * pixel requested by the caller. */
    uint64_t ox0 = x0 * output_width / root_width;
    uint64_t oy0 = y0 * output_height / root_height;
    uint64_t ox1 = (x1 * output_width + root_width - 1u) / root_width;
    uint64_t oy1 = (y1 * output_height + root_height - 1u) / root_height;
    if (ox1 > output_width)
        ox1 = output_width;
    if (oy1 > output_height)
        oy1 = output_height;
    if (ox1 <= ox0 || oy1 <= oy0)
        return false;
    *out_x = (uint32_t)ox0;
    *out_y = (uint32_t)oy0;
    *out_width = (uint32_t)(ox1 - ox0);
    *out_height = (uint32_t)(oy1 - oy0);
    return true;
}

static void record_backdrop_pass(effect_state *st, optics_gfx_device *device, VkCommandBuffer cmd,
                                 optics_gfx_image *input, optics_gfx_image *output, float offset,
                                 uint32_t mode, uint32_t root_width, uint32_t root_height,
                                 const optics_gfx_effect_region *regions, uint32_t region_count,
                                 bool is16f) {
    barrier_reuse_to_compute_write(cmd, output->image);
    optics_gfx_compute_pipeline *pipeline = st->backdrop_pipelines[is16f ? 1 : 0];
    effect_backdrop_push pc = {
        .in_handle = input->bindless,
        .sampler_handle = optics_gfx_device_default_sampler_handle(device),
        .out_handle = output->bindless_storage,
        .input_width = input->width,
        .input_height = input->height,
        .output_width = output->width,
        .output_height = output->height,
        .offset = offset,
        .mode = mode,
    };
    if (!regions || region_count == 0) {
        pc.region_width = output->width;
        pc.region_height = output->height;
        uint32_t gx = (output->width + EFFECT_BLUR_WG - 1u) / EFFECT_BLUR_WG;
        uint32_t gy = (output->height + EFFECT_BLUR_WG - 1u) / EFFECT_BLUR_WG;
        optics_gfx_compute_dispatch(&(optics_gfx_compute_dispatch_opts){.cmd = cmd,
                                                                        .pipeline = pipeline,
                                                                        .push_constants = &pc,
                                                                        .push_bytes = sizeof(pc),
                                                                        .group_x = gx,
                                                                        .group_y = gy,
                                                                        .group_z = 1u});
    } else {
        bool dispatched = false;
        for (uint32_t i = 0; i < region_count; ++i) {
            if (!map_effect_region(&regions[i], root_width, root_height, output->width,
                                   output->height, &pc.origin_x, &pc.origin_y, &pc.region_width,
                                   &pc.region_height))
                continue;
            if (dispatched)
                barrier_compute_write_to_write(cmd, output->image);
            uint32_t gx = (pc.region_width + EFFECT_BLUR_WG - 1u) / EFFECT_BLUR_WG;
            uint32_t gy = (pc.region_height + EFFECT_BLUR_WG - 1u) / EFFECT_BLUR_WG;
            optics_gfx_compute_dispatch(
                &(optics_gfx_compute_dispatch_opts){.cmd = cmd,
                                                    .pipeline = pipeline,
                                                    .push_constants = &pc,
                                                    .push_bytes = sizeof(pc),
                                                    .group_x = gx,
                                                    .group_y = gy,
                                                    .group_z = 1u});
            dispatched = true;
        }
    }
    barrier_compute_write_to_read(cmd, output->image);
}

static void record_backdrop_filter(effect_state *st, optics_gfx_device *device, VkCommandBuffer cmd,
                                   optics_gfx_image *input, optics_gfx_image *half,
                                   optics_gfx_image *quarter, optics_gfx_image *output,
                                   float requested_sigma, const optics_gfx_effect_region *regions,
                                   uint32_t region_count, bool is16f) {
    float sigma = requested_sigma;
    if (!(sigma == sigma) || sigma < 0.0f)
        sigma = 0.0f;
    if (sigma > OPTICS_GFX_EFFECT_BLUR_SIGMA_MAX)
        sigma = OPTICS_GFX_EFFECT_BLUR_SIGMA_MAX;

    if (sigma == 0.0f) {
        record_backdrop_pass(st, device, cmd, input, output, 0.0f, 2u, input->width, input->height,
                             regions, region_count, is16f);
        return;
    }

    /* Two pyramid levels provide a wide UI blur with fixed work. Sigma tunes
     * the sub-texel offsets rather than growing a per-pixel kernel loop. */
    float offset = fminf(fmaxf(sigma * 0.25f, 0.5f), 2.5f);
    record_backdrop_pass(st, device, cmd, input, half, offset, 0u, input->width, input->height,
                         regions, region_count, is16f);
    record_backdrop_pass(st, device, cmd, half, quarter, offset, 0u, input->width, input->height,
                         regions, region_count, is16f);
    record_backdrop_pass(st, device, cmd, quarter, half, offset, 1u, input->width, input->height,
                         regions, region_count, is16f);
    record_backdrop_pass(st, device, cmd, half, output, offset, 1u, input->width, input->height,
                         regions, region_count, is16f);
}

/* Keep the actual images, not the filter. A subsequent apply can replace
 * any of them before the deferred pass is built or the slot retires. */
static optics_gfx_result track_filter_images(optics_gfx_frame *frame, optics_gfx_image *input,
                                             optics_gfx_image *first, optics_gfx_image *second,
                                             optics_gfx_image *output) {
    optics_gfx_image *images[] = {input, first, second, output};
    for (size_t i = 0; i < sizeof images / sizeof images[0]; i++) {
        optics_gfx_result result = optics_gfx_frame_track_image(frame, images[i]);
        if (result != OPTICS_GFX_OK)
            return result;
    }
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_blur_filter_apply(optics_gfx_blur_filter *filter,
                                               const optics_gfx_blur_filter_apply_opts *opts) {
    if (!filter || !opts || !opts->frame || !opts->desc || !opts->out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_frame *frame = opts->frame;
    const optics_gfx_effect_blur_desc *desc = opts->desc;
    optics_gfx_image **out = opts->out;
    *out = nullptr;
    if (desc->type != OPTICS_GFX_TYPE_EFFECT_BLUR_DESC || !desc->input) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "invalid reusable blur descriptor");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    const optics_gfx_effect_blur_regions_desc *region_desc = desc->next;
    if (region_desc &&
        (region_desc->type != OPTICS_GFX_TYPE_EFFECT_BLUR_REGIONS_DESC || region_desc->next ||
         (region_desc->region_count > 0 && !region_desc->regions))) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "invalid reusable blur regions extension");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (!frame->surface || frame->state != OPTICS_GFX_FRAME_STATE_RECORDING ||
        optics_gfx_frame_has_active_pass(frame)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE,
                        "reusable blur requires a recording frame pass boundary");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    optics_gfx_image *input = desc->input;
    if (frame->surface->device != filter->device || input->device != filter->device) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "blur filter, frame, and input use different devices");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (input->bindless == OPTICS_GFX_BINDLESS_INVALID) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "reusable blur input lacks a sampled handle");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    effect_state *st = effect_state_get_or_init(filter->device);
    if (!st)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    /* 8-bit SDR content takes the historic RGBA8 path; 16F working-space
     * content stays 16F so the pyramid runs in linear light (ADR-0069). */
    optics_gfx_format storage_format;
    bool is16f;
    optics_gfx_result rr = effect_resolve_storage(st, input, &storage_format, &is16f);
    if (rr != OPTICS_GFX_OK)
        return rr;
    const optics_gfx_effect_region *regions = region_desc ? region_desc->regions : nullptr;
    uint32_t region_count = region_desc ? region_desc->region_count : 0u;
    if (region_count > 0) {
        bool any_valid = false;
        for (uint32_t i = 0; i < region_count; ++i) {
            uint32_t x, y, width, height;
            if (map_effect_region(&regions[i], input->width, input->height, input->width,
                                  input->height, &x, &y, &width, &height)) {
                any_valid = true;
                break;
            }
        }
        if (!any_valid) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                            "reusable blur region list has no pixels inside the input");
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        }
    }
    uint32_t index = optics_gfx_frame_index(frame);
    if (index >= OPTICS_GFX_MAX_FRAMES_IN_FLIGHT)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;

    optics_gfx_result r = blur_filter_ensure_slot(filter, index, input, storage_format);
    if (r != OPTICS_GFX_OK)
        return r;
    r = blur_filter_ensure_scratch(filter, input->width, input->height, storage_format);
    if (r != OPTICS_GFX_OK)
        return r;

    optics_gfx_platform_mutex_lock(&st->lock);
    r = ensure_backdrop_pipeline(filter->device, st, is16f, storage_format);
    optics_gfx_platform_mutex_unlock(&st->lock);
    if (r != OPTICS_GFX_OK)
        return r;

    blur_filter_slot *slot = &filter->slots[index];
    r = track_filter_images(frame, input, filter->half, filter->quarter, slot->output);
    if (r != OPTICS_GFX_OK)
        return r;

    /* Register the blur as a deferred pass instead of recording it
     * (ADR-0147). The output handle is valid immediately; the four
     * dispatches are built the first time something requires this image and
     * never built if nothing does. A plan that cannot take the pass (full,
     * arena exhausted, or no command pool) falls back to recording here,
     * which is always correct — pruning is an optimisation, never a
     * correctness dependency. */
    size_t params_bytes =
        sizeof(blur_plan_params) + (size_t)region_count * sizeof(optics_gfx_effect_region);
    blur_plan_params *params =
        optics_gfx_plan_alloc_params(&frame->plan, params_bytes, alignof(blur_plan_params));
    uint32_t pass_index = UINT32_MAX;
    if (params) {
        params->st = st;
        params->device = filter->device;
        params->input = input;
        params->half = filter->half;
        params->quarter = filter->quarter;
        params->output = slot->output;
        params->sigma = desc->sigma;
        params->is16f = is16f;
        params->region_count = region_count;
        if (region_count > 0)
            memcpy(params->regions, regions,
                   (size_t)region_count * sizeof(optics_gfx_effect_region));

        optics_gfx_plan_pass_desc pass = {
            .record = blur_pass_record,
            .params = params,
            .label = "gfx.effect.blur",
            .inputs = {input},
            .input_count = 1,
            .outputs = {slot->output},
            .output_count = 1,
        };
        pass_index = optics_gfx_plan_register(&frame->plan, &pass);
    }
    if (pass_index == UINT32_MAX) {
        frame->plan.fallback_total++;
        r = optics_gfx_frame_materialize_image(frame, input);
        if (r != OPTICS_GFX_OK)
            return r;
        record_backdrop_filter(st, filter->device, optics_gfx_frame_vk_command_buffer(frame), input,
                               filter->half, filter->quarter, slot->output, desc->sigma, regions,
                               region_count, is16f);
    }
    slot->valid = true;
    *out = slot->output;
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_blur_filter_current(optics_gfx_blur_filter *filter,
                                                 const optics_gfx_blur_filter_current_opts *opts) {
    if (!filter || !opts || !opts->frame || !opts->out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_frame *frame = opts->frame;
    optics_gfx_image **out = opts->out;
    *out = nullptr;
    if (!frame->surface || frame->state != OPTICS_GFX_FRAME_STATE_RECORDING ||
        optics_gfx_frame_has_active_pass(frame)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE,
                        "reusable blur query requires a recording frame pass boundary");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    uint32_t index = optics_gfx_frame_index(frame);
    if (index >= OPTICS_GFX_MAX_FRAMES_IN_FLIGHT)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    blur_filter_slot *slot = &filter->slots[index];
    if (!slot->valid || !slot->output) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE,
                        "blur filter slot has no output for this frame; apply it first");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    /* ADR-0147: `valid` only says this slot's output belongs to the current
     * recording; the pass that writes it may still be deferred. Handing back
     * a pending image would let the caller sample last frame's pixels, so the
     * query refuses until the work has actually run. */
    if (optics_gfx_plan_image_pending(&frame->plan, slot->output)) {
        OPTICS_GFX_FAIL(
            OPTICS_GFX_ERROR_INVALID_STATE,
            "reusable blur output is deferred and not executed yet; materialize it first");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    *out = slot->output;
    return OPTICS_GFX_OK;
}

/* ------------------------------------------------------------------ */
/*  Reusable frame-slot realtime shadow                               */
/* ------------------------------------------------------------------ */

optics_gfx_result optics_gfx_shadow_filter_create(optics_gfx_device *device,
                                                  optics_gfx_shadow_filter **out) {
    if (!device || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    optics_gfx_shadow_filter *filter = optics_gfx_internal_alloc(device, sizeof(*filter));
    if (!filter)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    atomic_init(&filter->ref_count, 1u);
    filter->device = optics_gfx_device_retain(device);
    *out = filter;
    return OPTICS_GFX_OK;
}

optics_gfx_shadow_filter *optics_gfx_shadow_filter_retain(optics_gfx_shadow_filter *filter) {
    if (filter)
        atomic_fetch_add_explicit(&filter->ref_count, 1u, memory_order_relaxed);
    return filter;
}

void optics_gfx_shadow_filter_release(optics_gfx_shadow_filter *filter) {
    if (!filter)
        return;
    if (atomic_fetch_sub_explicit(&filter->ref_count, 1u, memory_order_acq_rel) != 1u)
        return;
    optics_gfx_device *device = filter->device;
    if (filter->pong)
        optics_gfx_image_release(filter->pong);
    if (filter->ping)
        optics_gfx_image_release(filter->ping);
    for (uint32_t i = 0; i < OPTICS_GFX_MAX_FRAMES_IN_FLIGHT; ++i) {
        if (filter->slots[i].output)
            optics_gfx_image_release(filter->slots[i].output);
    }
    optics_gfx_internal_free(device, filter);
    optics_gfx_device_release(device);
}

static optics_gfx_result shadow_filter_ensure_scratch(optics_gfx_shadow_filter *filter,
                                                      uint32_t in_w, uint32_t in_h,
                                                      optics_gfx_format storage_format) {
    if (filter->ping && filter->pong && filter->scratch_width == in_w &&
        filter->scratch_height == in_h && filter->scratch_format == storage_format)
        return OPTICS_GFX_OK;

    if (filter->pong)
        optics_gfx_image_release(filter->pong);
    if (filter->ping)
        optics_gfx_image_release(filter->ping);
    filter->ping = nullptr;
    filter->pong = nullptr;

    optics_gfx_result r = optics_gfx_image_create(
        filter->device,
        &(optics_gfx_image_desc){.type = OPTICS_GFX_TYPE_IMAGE_DESC,
                                 .width = in_w,
                                 .height = in_h,
                                 .format = storage_format,
                                 .usage = OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE},
        &filter->ping);
    if (r != OPTICS_GFX_OK)
        return r;
    r = optics_gfx_image_create(
        filter->device,
        &(optics_gfx_image_desc){.type = OPTICS_GFX_TYPE_IMAGE_DESC,
                                 .width = in_w,
                                 .height = in_h,
                                 .format = storage_format,
                                 .usage = OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE},
        &filter->pong);
    if (r != OPTICS_GFX_OK) {
        optics_gfx_image_release(filter->ping);
        filter->ping = nullptr;
        return r;
    }
    filter->scratch_width = in_w;
    filter->scratch_height = in_h;
    filter->scratch_format = storage_format;
    return OPTICS_GFX_OK;
}

static optics_gfx_result shadow_filter_ensure_slot(optics_gfx_shadow_filter *filter, uint32_t index,
                                                   const optics_gfx_image *input,
                                                   optics_gfx_format storage_format) {
    shadow_filter_slot *slot = &filter->slots[index];
    if (slot->output && slot->width == input->width && slot->height == input->height &&
        slot->format == storage_format)
        return OPTICS_GFX_OK;

    if (slot->output)
        optics_gfx_image_release(slot->output);
    *slot = (shadow_filter_slot){};

    optics_gfx_result r = optics_gfx_image_create(
        filter->device,
        &(optics_gfx_image_desc){.type = OPTICS_GFX_TYPE_IMAGE_DESC,
                                 .width = input->width,
                                 .height = input->height,
                                 .format = storage_format,
                                 .usage = OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE},
        &slot->output);
    if (r != OPTICS_GFX_OK)
        return r;
    slot->width = input->width;
    slot->height = input->height;
    slot->format = storage_format;
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_shadow_filter_apply(optics_gfx_shadow_filter *filter,
                                                 const optics_gfx_shadow_filter_apply_opts *opts) {
    if (!filter || !opts || !opts->frame || !opts->desc || !opts->out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_frame *frame = opts->frame;
    const optics_gfx_effect_shadow_desc *desc = opts->desc;
    optics_gfx_image **out = opts->out;
    *out = nullptr;
    if (desc->type != OPTICS_GFX_TYPE_EFFECT_SHADOW_DESC || !desc->input) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "invalid reusable shadow descriptor");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->next) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "reusable shadow does not accept extensions");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    /* Finite check before the frame dereference: callers validating against
     * a not-yet-started frame (null or placeholder) must fail cleanly, not
     * crash. Mirrors the exact operator's ordering. */
    if (!effect_finite(desc->offset_x) || !effect_finite(desc->offset_y) ||
        !effect_finite(desc->tint_red) || !effect_finite(desc->tint_green) ||
        !effect_finite(desc->tint_blue) || !effect_finite(desc->alpha) ||
        !effect_finite(desc->blur)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "shadow parameters must be finite");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (!frame->surface || frame->state != OPTICS_GFX_FRAME_STATE_RECORDING ||
        optics_gfx_frame_has_active_pass(frame)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE,
                        "reusable shadow requires a recording frame pass boundary");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    optics_gfx_image *input = desc->input;
    if (frame->surface->device != filter->device || input->device != filter->device) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "shadow filter, frame, and input use different devices");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (input->bindless == OPTICS_GFX_BINDLESS_INVALID) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "reusable shadow input lacks a sampled handle");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    effect_state *st = effect_state_get_or_init(filter->device);
    if (!st)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    optics_gfx_format storage_format;
    bool is16f;
    optics_gfx_result rr = effect_resolve_storage(st, input, &storage_format, &is16f);
    if (rr != OPTICS_GFX_OK)
        return rr;
    uint32_t index = optics_gfx_frame_index(frame);
    if (index >= OPTICS_GFX_MAX_FRAMES_IN_FLIGHT)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;

    optics_gfx_result r = shadow_filter_ensure_slot(filter, index, input, storage_format);
    if (r != OPTICS_GFX_OK)
        return r;
    r = shadow_filter_ensure_scratch(filter, input->width, input->height, storage_format);
    if (r != OPTICS_GFX_OK)
        return r;

    optics_gfx_platform_mutex_lock(&st->lock);
    r = ensure_shadow_pipeline(filter->device, st, is16f, storage_format);
    optics_gfx_platform_mutex_unlock(&st->lock);
    if (r != OPTICS_GFX_OK)
        return r;

    shadow_filter_slot *slot = &filter->slots[index];
    r = track_filter_images(frame, input, filter->ping, filter->pong, slot->output);
    if (r != OPTICS_GFX_OK)
        return r;

    /* Register the shadow as a deferred pass, exactly as the blur does
     * (ADR-0147). A shadow whose output nothing samples costs nothing; the
     * eager dispatch below is the fallback when the plan cannot take it. */
    shadow_plan_params *params =
        optics_gfx_plan_alloc_params(&frame->plan, sizeof(*params), alignof(shadow_plan_params));
    uint32_t pass_index = UINT32_MAX;
    if (params) {
        params->st = st;
        params->device = filter->device;
        params->mask = input;
        params->ping = filter->ping;
        params->pong = filter->pong;
        params->output = slot->output;
        params->desc = *desc;
        optics_gfx_plan_pass_desc pass = {
            .record = shadow_pass_record,
            .params = params,
            .label = "gfx.effect.shadow",
            .inputs = {input},
            .input_count = 1,
            .outputs = {slot->output},
            .output_count = 1,
        };
        pass_index = optics_gfx_plan_register(&frame->plan, &pass);
    }
    if (pass_index == UINT32_MAX) {
        frame->plan.fallback_total++;
        r = optics_gfx_frame_materialize_image(frame, input);
        if (r != OPTICS_GFX_OK)
            return r;
        r = record_shadow_dispatch(st, filter->device, optics_gfx_frame_vk_command_buffer(frame),
                                   input, filter->ping, filter->pong, slot->output, desc, is16f);
        if (r != OPTICS_GFX_OK)
            return r;
    }
    *out = slot->output;
    return OPTICS_GFX_OK;
}

void optics_gfx_effect_reset(optics_gfx_device *d) {
    if (!d)
        return;
    optics_gfx_platform_mutex_lock(&d->module_state_lock);
    effect_state *st = d->effect_state;
    optics_gfx_platform_mutex_unlock(&d->module_state_lock);
    if (!st)
        return;
    optics_gfx_platform_mutex_lock(&st->lock);
    effect_pools_reset(&st->pools);
    optics_gfx_platform_mutex_unlock(&st->lock);
}
