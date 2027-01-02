/*
 * gfx/compute.h — compute pipelines and dispatch.
 *
 * Pipelines bind the device-wide bindless descriptor set at set=0
 * automatically; per-dispatch state rides
 * push constants or a buffer slice referenced by 64-bit device
 * address.
 *
 * Dispatch takes a raw VkCommandBuffer rather than a optics_gfx_frame:
 * compute is useful both inside the frame loop (recorded into the
 * frame's command buffer) and outside it (one-shot transfers,
 * headless workloads). Pull the frame's command buffer via
 * optics_gfx_frame_vk_command_buffer() when calling from a frame.
 */

#ifndef OPTICS_GFX_COMPUTE_H
#define OPTICS_GFX_COMPUTE_H

#include <optics/gfx/core.h>
#include <optics/gfx/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

/* optics_gfx_compute_pipeline, retain, release, and cross-backend bindless
 * compute submission are declared in <optics/gfx/core.h> (ADR-0243). */

typedef struct optics_gfx_compute_pipeline_desc {
    optics_gfx_struct_type type; /* OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC */
    const void *next;
    /* Validated Vulkan 1.3 SPIR-V bytecode (4-byte aligned uint32 words). */
    const uint32_t *spirv;
    size_t spirv_word_count;
    const char *entry_point;      /* nullptr => "main" */
    uint32_t push_constant_bytes; /* Multiple of 4, up to OPTICS_GFX_PUSH_CONSTANT_BYTES. */
} optics_gfx_compute_pipeline_desc;

#define OPTICS_GFX_COMPUTE_PIPELINE_DESC_INIT {.type = OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC}

OPTICS_GFX_NODISCARD OPTICS_GFX_API optics_gfx_result optics_gfx_compute_pipeline_create(
    optics_gfx_device *d, const optics_gfx_compute_pipeline_desc *desc,
    optics_gfx_compute_pipeline **out);

OPTICS_GFX_NODISCARD OPTICS_GFX_API optics_gfx_compute_pipeline *
optics_gfx_compute_pipeline_retain(optics_gfx_compute_pipeline *p);
/* Drop one owned reference. GPU objects retire after submitted use completes.
 * Keep resources alive through submission; raw command buffers follow the
 * same rule. No caller-side device-idle wait is required after submission. */
OPTICS_GFX_API void optics_gfx_compute_pipeline_release(optics_gfx_compute_pipeline *p);

OPTICS_GFX_API VkPipeline optics_gfx_compute_pipeline_vk_pipeline(optics_gfx_compute_pipeline *p);
OPTICS_GFX_API VkPipelineLayout
optics_gfx_compute_pipeline_vk_layout(optics_gfx_compute_pipeline *p);

/* Record a compute dispatch into `cmd`. Binds the pipeline, pushes
 * `push_bytes` from `push_constants` to the compute stage at offset 0
 * (the module's reflected push block), binds the device bindless descriptor set
 * at set=0, and issues vkCmdDispatch.
 *
 * Nonzero `push_bytes` requires data and must be a multiple of four within
 * the pipeline's range. Invalid push data or group counts above device
 * limits record no commands and set OPTICS_GFX_ERROR_INVALID_ARGUMENT. */
typedef struct optics_gfx_compute_dispatch_opts {
    VkCommandBuffer cmd;
    optics_gfx_compute_pipeline *pipeline;
    const void *push_constants;
    uint32_t push_bytes;
    uint32_t group_x;
    uint32_t group_y;
    uint32_t group_z;
} optics_gfx_compute_dispatch_opts;

OPTICS_GFX_API void optics_gfx_compute_dispatch(const optics_gfx_compute_dispatch_opts *opts);

/* Submit a nonempty batch on one device's graphics queue. Set cmd to
 * nullptr in every entry and provide positive group counts within device
 * limits. Push data is copied during the call and must be a multiple of
 * four bytes within the pipeline's declared range. Dispatches
 * execute in order, with memory barriers to earlier and later queue work.
 * The caller supplies images already in their descriptor layouts.
 *
 * Finish any outer uploads_flush before submission (an open batch returns
 * OPTICS_GFX_ERROR_BUSY). Keep all resources alive until submit returns.
 * After the final submit, release gfx references normally and give owned
 * descriptor slots to optics_gfx_bindless_retire. Keep raw Vulkan objects
 * alive and avoid host access to GPU-written memory until completion.
 *
 * Success means queued. At eight batches in flight the next submit waits
 * up to OPTICS_GFX_DEFAULT_FRAME_TIMEOUT_NS for the oldest fence. Failure
 * leaves the entire new batch unsubmitted. */
OPTICS_GFX_NODISCARD OPTICS_GFX_API optics_gfx_result
optics_gfx_compute_submit(const optics_gfx_compute_dispatch_opts *dispatches, size_t count);

#ifdef __cplusplus
}
#endif

#endif /* OPTICS_GFX_COMPUTE_H */
