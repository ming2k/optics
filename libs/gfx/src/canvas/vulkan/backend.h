#ifndef OPTICS_GFX_CANVAS_BACKEND_VK_H
#define OPTICS_GFX_CANVAS_BACKEND_VK_H

#include "../../vulkan/memory.h"
#include "../backend.h"
#include "renderer.h"

/* ------------------------------------------------------------------ */
/*  Backend-private per-canvas state                                  */
/* ------------------------------------------------------------------ */

typedef struct canvas_owned_image {
    VkImage image;
    optics_gfx_vk_alloc alloc;
    VkImageView view;
    VkExtent2D extent;
    VkFormat format;
    VkImageLayout layout; /* UNDEFINED before first transition */
    uint32_t bindless;    /* OPTICS_GFX_BINDLESS_INVALID unless registered */
} canvas_owned_image;

typedef struct canvas_attachment_set {
    /* ADR-0069 working-space intermediate: every canvas pass renders into
     * this RGBA16F image in linear light; canvas_vk_replay transforms it into
     * the destination. Sampled by the output pass, so not transient. */
    canvas_owned_image linear;
} canvas_attachment_set;

#define OPTICS_GFX_CANVAS_TARGET_ATTACHMENT_CAP 16

typedef struct canvas_target_attachment_entry {
    canvas_attachment_set attachments;
    uint32_t width;
    uint32_t height;
    uint64_t last_used_serial;
} canvas_target_attachment_entry;

typedef struct canvas_target_slot {
    canvas_target_attachment_entry entries[OPTICS_GFX_CANVAS_TARGET_ATTACHMENT_CAP];
    uint32_t count;
    uint64_t use_counter;
} canvas_target_slot;

#define OPTICS_GFX_VK_MAX_LAYERS 4

typedef struct canvas_vk_layer {
    canvas_attachment_set attachments;
    float opacity;
    optics_gfx_recti area;
    optics_gfx_layer_clip clip;
    optics_gfx_pass_desc parent_pass;
    optics_gfx_pass_attachment parent_color_att;
} canvas_vk_layer;

typedef struct vk_tile_job {
    uint64_t segs_gpu;
    uint32_t seg_count;
    uint32_t max_indices;
    uint32_t tile_ox;
    uint32_t tile_oy;
    uint32_t tiles_x;
    uint32_t tiles_y;
    uint32_t fill_rule;
} vk_tile_job;

typedef struct optics_gfx_sdf_instance {
    float inv[4];
    float radii[4];
    float box[4];
    float param[4];  /* stroke_hw, curvature, aa, _pad */
    float shadow[4]; /* blur, spread, offset_x, offset_y */
} optics_gfx_sdf_instance;

static_assert(sizeof(optics_gfx_sdf_instance) == 80, "optics_gfx_sdf_instance must be 80 bytes");

typedef enum vk_op_kind : uint32_t {
    VK_OP_DRAW = 0,
    VK_OP_SAVE_LAYER = 1,
    VK_OP_RESTORE_LAYER = 2,
} vk_op_kind;

typedef struct vk_canvas_op {
    vk_op_kind kind;
    union {
        struct {
            VkPipeline pipeline;
            optics_gfx_recti scissor;
            optics_gfx_canvas_push push;
            uint32_t vertex_count;
            uint32_t tile_job_idx; /* UINT32_MAX for non-vector draws */
            bool is_sdf;
        } draw;
        struct {
            uint32_t depth;
            optics_gfx_recti area;
        } layer;
    };
} vk_canvas_op;

#define VK_CANVAS_BLEND_CACHE_COUNT 4

typedef struct optics_gfx_vk_canvas {
    VkPipelineLayout layout;   /* borrowed from the device canvas cache */
    VkFormat color_format;     /* active surface/target colour format */
    VkPipeline bound_pipeline; /* active recording pipeline */

    /* Direct-indexed per-canvas pipeline table for the pass-fixed linear
     * working space (ADR-0069). Replaces the 1-entry memo that thrashed the
     * device-wide mutex on alternating SDF/glyph/solid widgets. */
    VkPipeline pipeline_cache[CANVAS_PIPE_COUNT][VK_CANVAS_BLEND_CACHE_COUNT];

    /* Open draw batch. Consecutive submits whose entire draw-visible
     * state (pipeline, scissor, every push-constant byte except the
     * vertex base address) matches — and whose transient slices land
     * back-to-back in the ring — append their vertices to one run and
     * share a single vkCmdDraw, recorded at flush time into `ops`.
     * pipeline == VK_NULL_HANDLE means no batch is open. */
    struct {
        VkPipeline pipeline;
        optics_gfx_recti scissor;
        optics_gfx_canvas_push push;       /* verts_address = run base (OpticsBufRef) */
        optics_gfx_bindless_handle handle; /* transient ring storage-buffer handle    */
        uint32_t end_offset;               /* byte offset one past the run in handle  */
        uint32_t vertex_count;
        uint32_t tile_job_idx;
        bool is_sdf;
        bool full_image;
    } batch;

    /* Deferred pass recording: between canvas_vk_begin_pass and canvas_vk_replay, draws
     * and layer transitions queue here so canvas_vk_replay can batch GPU compute
     * tile binning/backdrop across the pass before opening vkCmdBeginRendering. */
    vk_canvas_op *ops;
    uint32_t ops_count;
    uint32_t ops_cap;
    optics_gfx_sdf_instance *sdf_instances;
    uint32_t sdf_instance_count;
    uint32_t sdf_instance_cap;
    vk_tile_job *tile_jobs;
    uint32_t tile_job_count;
    uint32_t tile_job_cap;
    uint32_t pending_tile_job_idx;

    /* Growable per-slot device-local tile scratch buffers and cached compute pipes. */
    optics_gfx_buffer *tile_scratch[OPTICS_GFX_MAX_FRAMES_IN_FLIGHT];
    optics_gfx_bindless_handle tile_scratch_handle[OPTICS_GFX_MAX_FRAMES_IN_FLIGHT];
    size_t tile_scratch_cap[OPTICS_GFX_MAX_FRAMES_IN_FLIGHT];
    optics_gfx_compute_pipeline *tile_pipes[CANVAS_TILE_PIPE_COUNT];

    /* Attachments are isolated by frame slot and destination class. A target
     * capture and the final surface pass can have different extents/formats in
     * one command buffer; neither may destroy resources recorded by the other.
     * Target attachments are pooled per slot by dimension to avoid recreation
     * thrashing across multi-target frames (e.g. HUD, panels, backdrop blur). */
    canvas_attachment_set surface_attachments[OPTICS_GFX_MAX_FRAMES_IN_FLIGHT];
    canvas_target_slot target_slots[OPTICS_GFX_MAX_FRAMES_IN_FLIGHT];
    canvas_attachment_set *active_attachments;

    /* Layer stack for isolated compositing (ADR-0091) */
    canvas_vk_layer layers[OPTICS_GFX_VK_MAX_LAYERS];
    uint32_t layer_top;
    optics_gfx_pass_desc current_pass;
    optics_gfx_pass_attachment current_color_att;

    /* ADR-0069 output-transform state for the active pass, filled by
     * begin_pass and consumed by end_pass (and by the LOAD seed blit). */
    optics_gfx_output_push out_encode;
    optics_gfx_output_push out_decode;
    optics_gfx_recti out_area;
    uint32_t active_slot;
    /* The active pass's damage scope, copied from the config (ADR-0149). The
     * rect array is borrowed from the caller's descriptor. `out_area` remains
     * the bounding box because the output transform's viewport/scissor is a
     * single rect; per-rect fidelity is applied by the scissor selector, by
     * per-area clear/draw replay in end_pass, and by the per-rect encode loop. */
    canvas_pass_config active_config;
    optics_gfx_recti pass_areas[OPTICS_GFX_DAMAGE_CAPACITY];
    uint32_t pass_area_count;
    bool pass_clear_per_area;
    optics_gfx_vec4 pass_clear_color;
} optics_gfx_vk_canvas;

static inline optics_gfx_vk_canvas *vkc(optics_gfx_canvas *c) {
    return (optics_gfx_vk_canvas *)c->backend_data;
}

void canvas_vk_attachments_destroy(optics_gfx_canvas *c, canvas_attachment_set *attachments);
[[nodiscard]] bool canvas_vk_linear_ensure(optics_gfx_canvas *c, canvas_attachment_set *attachments,
                                           uint32_t w, uint32_t h);

[[nodiscard]] optics_gfx_result canvas_vk_begin_pass(const optics_gfx_canvas_backend *self,
                                                     optics_gfx_canvas *c, optics_gfx_frame *f,
                                                     optics_gfx_image *target,
                                                     const canvas_pass_config *config);
void canvas_vk_replay(optics_gfx_canvas *c);
[[nodiscard]] bool canvas_vk_run_tile_compute(optics_gfx_canvas *c, optics_gfx_vk_canvas *v,
                                              VkCommandBuffer cmd);

#endif /* OPTICS_GFX_CANVAS_BACKEND_VK_H */
