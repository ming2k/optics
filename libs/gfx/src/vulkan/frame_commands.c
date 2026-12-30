/* Commands recorded inside an active frame. Submission and presentation
 * own the frame state transitions in frame.c. */
#include "format.h"
#include "frame.h"
#include "image_internal.h"

#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/*  Dynamic-rendering pass                                            */
/* ------------------------------------------------------------------ */

void optics_gfx_frame_begin_pass(optics_gfx_frame *f, const optics_gfx_pass_desc *desc) {
    if (!f || !f->surface || f->state != OPTICS_GFX_FRAME_STATE_RECORDING ||
        f->target_error != OPTICS_GFX_OK)
        return;
    optics_gfx_surface *s = f->surface;
    optics_gfx_per_frame *pf = &s->frames[f->slot];

    /* ADR-0149: an attachment-less pass targets the frame's render image, which
     * on a windowed surface is the persistent content image rather than the
     * acquired swapchain image. The accessor is the single definition of that
     * choice, so the canvas backend and this path cannot disagree. */
    VkRenderingAttachmentInfo color = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = optics_gfx_surface_render_view(s),
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = {.color = {{0.0f, 0.0f, 0.0f, 1.0f}}},
    };

    /* If the caller supplied attachment descriptors, honour the first
     * one. Stage 2b.1 supports a single colour attachment matching
     * the swapchain; multiple attachments and caller-supplied views
     * land later. */
    if (desc && desc->color_attachment_count > 0 && desc->color_attachments) {
        const optics_gfx_pass_attachment *a = &desc->color_attachments[0];
        if (a->view != VK_NULL_HANDLE)
            color.imageView = a->view;
        color.loadOp = (a->load_op == OPTICS_GFX_LOAD_CLEAR)  ? VK_ATTACHMENT_LOAD_OP_CLEAR
                       : (a->load_op == OPTICS_GFX_LOAD_LOAD) ? VK_ATTACHMENT_LOAD_OP_LOAD
                                                              : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.storeOp = (a->store_op == OPTICS_GFX_STORE_STORE) ? VK_ATTACHMENT_STORE_OP_STORE
                                                                : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color.clearValue.color = (VkClearColorValue){{
            a->clear_color.x,
            a->clear_color.y,
            a->clear_color.z,
            a->clear_color.w,
        }};
        /* MSAA: render into the caller's multisample view and resolve into the
         * swapchain image. The multisample contents need not be stored. */
        if (a->resolve_view != VK_NULL_HANDLE) {
            /* ADR-0017: resolve into a caller-supplied view (canvas target
             * capture) rather than the swapchain. */
            color.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
            color.resolveImageView = a->resolve_view;
            color.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            color.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        } else if (a->resolve_to_surface && a->view != VK_NULL_HANDLE) {
            color.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
            /* ADR-0149: "surface" means the frame's render image, i.e. the
             * persistent content image on a windowed surface. */
            color.resolveImageView = optics_gfx_surface_render_view(s);
            color.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            color.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        }
    }

    VkExtent2D render_extent = s->extent;
    if (desc && desc->width > 0 && desc->height > 0)
        render_extent = (VkExtent2D){desc->width, desc->height};
    /* A partial-frame pass (dirty-rect update) carries a non-zero origin;
     * otherwise the renderArea starts at (0,0). */
    int32_t render_offset_x = desc ? desc->render_offset_x : 0;
    int32_t render_offset_y = desc ? desc->render_offset_y : 0;

    VkRenderingInfo ri = {
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = {.offset = {render_offset_x, render_offset_y}, .extent = render_extent},
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color,
    };

    /* Peer-supplied depth attachment (ADR-0001). Pipelines built with
     * a depth format (scene materials) require the pass instance to
     * carry a matching attachment. */
    VkRenderingAttachmentInfo depth;
    if (desc && desc->depth && desc->depth->view != VK_NULL_HANDLE) {
        const optics_gfx_pass_depth_attachment *da = desc->depth;
        depth = (VkRenderingAttachmentInfo){
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView = da->view,
            .imageLayout = optics_gfx_vk_depth_layout(da->format),
            .loadOp = (da->load_op == OPTICS_GFX_LOAD_CLEAR)  ? VK_ATTACHMENT_LOAD_OP_CLEAR
                      : (da->load_op == OPTICS_GFX_LOAD_LOAD) ? VK_ATTACHMENT_LOAD_OP_LOAD
                                                              : VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .storeOp = (da->store_op == OPTICS_GFX_STORE_STORE) ? VK_ATTACHMENT_STORE_OP_STORE
                                                                : VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .clearValue = {.depthStencil = {da->clear_depth, da->clear_stencil}},
        };
        ri.pDepthAttachment = &depth;
    }

    /* Stencil-only attachment (ADR-0014); depth fields are ignored. */
    VkRenderingAttachmentInfo stencil;
    if (desc && desc->stencil && desc->stencil->view != VK_NULL_HANDLE) {
        const optics_gfx_pass_depth_attachment *sa = desc->stencil;
        stencil = (VkRenderingAttachmentInfo){
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView = sa->view,
            .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            .loadOp = (sa->load_op == OPTICS_GFX_LOAD_CLEAR)  ? VK_ATTACHMENT_LOAD_OP_CLEAR
                      : (sa->load_op == OPTICS_GFX_LOAD_LOAD) ? VK_ATTACHMENT_LOAD_OP_LOAD
                                                              : VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .storeOp = (sa->store_op == OPTICS_GFX_STORE_STORE) ? VK_ATTACHMENT_STORE_OP_STORE
                                                                : VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .clearValue = {.depthStencil = {0.0f, sa->clear_stencil}},
        };
        ri.pStencilAttachment = &stencil;
    }

    /* Pass-scope debug label (ADR-0133). optics_gfx_frame_begin_pass/end_pass is the
     * one seam every backend routes through — Vulkan canvas, tile-compute
     * coverage, scene — so labelling here covers all of them, and the CPU
     * backend simply never reaches this function. Off unless
     * OPTICS_GFX_OBSERVE_PASS_LABELS is requested and attribution is compiled in. */
    optics_gfx_vk_cmd_begin_label(s->device, pf->cmd, desc && desc->label ? desc->label : "pass");
    vkCmdBeginRendering(pf->cmd, &ri);
    f->pass_active = true;
}

void optics_gfx_frame_end_pass(optics_gfx_frame *f) {
    if (!f || !f->surface || f->state != OPTICS_GFX_FRAME_STATE_RECORDING || !f->pass_active)
        return;
    optics_gfx_per_frame *pf = &f->surface->frames[f->slot];
    vkCmdEndRendering(pf->cmd);
    optics_gfx_vk_cmd_end_label(f->surface->device, pf->cmd);
    f->pass_active = false;
}

void optics_gfx_frame_set_viewport(optics_gfx_frame *f,
                                   const optics_gfx_frame_set_viewport_opts *opts) {
    if (!f || !opts || !f->surface || f->state != OPTICS_GFX_FRAME_STATE_RECORDING)
        return;
    optics_gfx_per_frame *pf = &f->surface->frames[f->slot];
    VkViewport viewport = {
        .x = opts->x,
        .y = opts->y,
        .width = opts->width,
        .height = opts->height,
        .minDepth = opts->min_depth,
        .maxDepth = opts->max_depth,
    };
    vkCmdSetViewport(pf->cmd, 0, 1, &viewport);
}

void optics_gfx_frame_set_scissor(optics_gfx_frame *f,
                                  const optics_gfx_frame_set_scissor_opts *opts) {
    if (!f || !opts || !f->surface || f->state != OPTICS_GFX_FRAME_STATE_RECORDING)
        return;
    optics_gfx_per_frame *pf = &f->surface->frames[f->slot];
    VkRect2D scissor = {.offset = {opts->x, opts->y}, .extent = {opts->width, opts->height}};
    vkCmdSetScissor(pf->cmd, 0, 1, &scissor);
}

void optics_gfx_frame_timestamp_begin(optics_gfx_frame *f, const char *label) {
    if (!f || !f->surface || f->state != OPTICS_GFX_FRAME_STATE_RECORDING)
        return;
    optics_gfx_per_frame *pf = &f->surface->frames[f->slot];
    if (!pf->query_pool)
        return;
    /* Every admitted scope reserves both queries. Consume matching ends
     * for rejected scopes before touching the outer stack. */
    if (pf->ts_scope_count >= OPTICS_GFX_MAX_TIMESTAMPS_PER_FRAME ||
        pf->ts_open_top >= OPTICS_GFX_MAX_TIMESTAMP_DEPTH) {
        ++pf->ts_ignored_depth;
        return;
    }

    uint32_t scope_idx = pf->ts_scope_count++;
    pf->ts_scopes[scope_idx] = (optics_gfx_timestamp_scope){
        .label = label,
        .begin_query = pf->ts_next++,
        .end_query = UINT32_MAX,
    };
    pf->ts_open_stack[pf->ts_open_top++] = scope_idx;
    vkCmdWriteTimestamp(pf->cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, pf->query_pool,
                        pf->ts_scopes[scope_idx].begin_query);
}

void optics_gfx_frame_timestamp_end(optics_gfx_frame *f) {
    if (!f || !f->surface || f->state != OPTICS_GFX_FRAME_STATE_RECORDING)
        return;
    optics_gfx_per_frame *pf = &f->surface->frames[f->slot];
    if (pf->ts_ignored_depth) {
        --pf->ts_ignored_depth;
        return;
    }

    if (!pf->query_pool || pf->ts_open_top == 0)
        return;
    uint32_t scope_idx = pf->ts_open_stack[--pf->ts_open_top];
    pf->ts_scopes[scope_idx].end_query = pf->ts_next++;
    vkCmdWriteTimestamp(pf->cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pf->query_pool,
                        pf->ts_scopes[scope_idx].end_query);
}

optics_gfx_result
optics_gfx_frame_collect_timestamps(optics_gfx_frame *f,
                                    const optics_gfx_frame_collect_timestamps_opts *opts) {
    if (!f || !opts || !f->surface || !opts->inout_count)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_timestamp_result *out = opts->out;
    uint32_t *inout_count = opts->inout_count;
    optics_gfx_per_frame *pf = &f->surface->frames[f->slot];
    uint32_t cap = *inout_count;
    uint32_t n = pf->ts_result_count < cap ? pf->ts_result_count : cap;
    if (out)
        memcpy(out, pf->ts_results, n * sizeof(*out));
    *inout_count = pf->ts_result_count;
    return OPTICS_GFX_OK;
}

/* ------------------------------------------------------------------ */
/*  Raw VK accessors (vulkan.h)                                       */
/* ------------------------------------------------------------------ */

VkCommandBuffer optics_gfx_frame_vk_command_buffer(const optics_gfx_frame *f) {
    if (!f || !f->surface)
        return VK_NULL_HANDLE;
    return f->surface->frames[f->slot].cmd;
}

VkImage optics_gfx_frame_vk_image(const optics_gfx_frame *f) {
    if (!f || !f->surface)
        return VK_NULL_HANDLE;
    return f->surface->images[f->surface->current_image];
}

VkImageView optics_gfx_frame_vk_image_view(const optics_gfx_frame *f) {
    if (!f || !f->surface)
        return VK_NULL_HANDLE;
    return f->surface->image_views[f->surface->current_image];
}

VkBuffer optics_gfx_frame_vk_transient_buffer(const optics_gfx_frame *f) {
    return (f && f->surface) ? f->surface->transient.buffer : VK_NULL_HANDLE;
}

static VkPipelineStageFlags2 stage_to_vk(optics_gfx_pipeline_stage stage) {
    VkPipelineStageFlags2 flags = 0;
    if (stage & OPTICS_GFX_STAGE_TOP_OF_PIPE)
        flags |= VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
    if (stage & OPTICS_GFX_STAGE_DRAW_INDIRECT)
        flags |= VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
    if (stage & OPTICS_GFX_STAGE_VERTEX_INPUT)
        flags |= VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
    if (stage & OPTICS_GFX_STAGE_VERTEX_SHADER)
        flags |= VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT;
    if (stage & OPTICS_GFX_STAGE_FRAGMENT_SHADER)
        flags |= VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    if (stage & OPTICS_GFX_STAGE_EARLY_FRAGMENT_TESTS)
        flags |= VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT;
    if (stage & OPTICS_GFX_STAGE_LATE_FRAGMENT_TESTS)
        flags |= VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    if (stage & OPTICS_GFX_STAGE_COLOR_ATTACHMENT_OUTPUT)
        flags |= VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    if (stage & OPTICS_GFX_STAGE_COMPUTE_SHADER)
        flags |= VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    if (stage & OPTICS_GFX_STAGE_TRANSFER)
        flags |= VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    if (stage & OPTICS_GFX_STAGE_BOTTOM_OF_PIPE)
        flags |= VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;
    return flags;
}

static VkAccessFlags2 access_to_vk(optics_gfx_access_flags access) {
    VkAccessFlags2 flags = 0;
    if (access & OPTICS_GFX_ACCESS_INDIRECT_COMMAND_READ)
        flags |= VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;
    if (access & OPTICS_GFX_ACCESS_INDEX_READ)
        flags |= VK_ACCESS_2_INDEX_READ_BIT;
    if (access & OPTICS_GFX_ACCESS_VERTEX_ATTRIBUTE_READ)
        flags |= VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT;
    if (access & OPTICS_GFX_ACCESS_UNIFORM_READ)
        flags |= VK_ACCESS_2_UNIFORM_READ_BIT;
    if (access & OPTICS_GFX_ACCESS_SHADER_READ)
        flags |= VK_ACCESS_2_SHADER_READ_BIT;
    if (access & OPTICS_GFX_ACCESS_SHADER_WRITE)
        flags |= VK_ACCESS_2_SHADER_WRITE_BIT;
    if (access & OPTICS_GFX_ACCESS_COLOR_ATTACHMENT_READ)
        flags |= VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT;
    if (access & OPTICS_GFX_ACCESS_COLOR_ATTACHMENT_WRITE)
        flags |= VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    if (access & OPTICS_GFX_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ)
        flags |= VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    if (access & OPTICS_GFX_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE)
        flags |= VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    if (access & OPTICS_GFX_ACCESS_TRANSFER_READ)
        flags |= VK_ACCESS_2_TRANSFER_READ_BIT;
    if (access & OPTICS_GFX_ACCESS_TRANSFER_WRITE)
        flags |= VK_ACCESS_2_TRANSFER_WRITE_BIT;
    return flags;
}

void optics_gfx_frame_pipeline_barrier(optics_gfx_frame *f,
                                       const optics_gfx_frame_pipeline_barrier_opts *opts) {
    if (!f || !opts || !opts->image_barriers || opts->count == 0)
        return;
    const optics_gfx_image_barrier *image_barriers = opts->image_barriers;
    uint32_t count = opts->count;
    VkCommandBuffer cmd = optics_gfx_frame_vk_command_buffer(f);
    if (!cmd)
        return;

    /* One logical barrier may cover two independently imported images. */
    uint32_t capacity = count;
    for (uint32_t i = 0; i < count; ++i) {
        const optics_gfx_image *im = image_barriers[i].image;
        if (im && im->image_chroma && ckd_add(&capacity, capacity, 1u))
            return;
    }
    VkImageMemoryBarrier2 stack_barriers[16];
    size_t bytes;
    if (ckd_mul(&bytes, capacity, sizeof(*stack_barriers)))
        return;
    VkImageMemoryBarrier2 *vk_barriers = capacity <= 16 ? stack_barriers : malloc(bytes);
    if (!vk_barriers)
        return;

    uint32_t valid_count = 0;
    for (uint32_t i = 0; i < count; i++) {
        const optics_gfx_image_barrier *b = &image_barriers[i];
        if (!b->image)
            continue;
        VkImage img = b->image->image;
        if (!img)
            continue;

        uint32_t src_qf = (b->src_queue_family == OPTICS_GFX_QUEUE_FAMILY_IGNORED)
                              ? VK_QUEUE_FAMILY_IGNORED
                              : b->src_queue_family;
        uint32_t dst_qf = (b->dst_queue_family == OPTICS_GFX_QUEUE_FAMILY_IGNORED)
                              ? VK_QUEUE_FAMILY_IGNORED
                              : b->dst_queue_family;

        vk_barriers[valid_count++] = (VkImageMemoryBarrier2){
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = stage_to_vk(b->src_stage),
            .srcAccessMask = access_to_vk(b->src_access),
            .dstStageMask = stage_to_vk(b->dst_stage),
            .dstAccessMask = access_to_vk(b->dst_access),
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .srcQueueFamilyIndex = src_qf,
            .dstQueueFamilyIndex = dst_qf,
            .image = img,
            .subresourceRange =
                {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .levelCount = 1,
                    .layerCount = 1,
                },
        };
        if (b->image->image_chroma) {
            vk_barriers[valid_count] = vk_barriers[valid_count - 1];
            vk_barriers[valid_count++].image = b->image->image_chroma;
        }
    }

    if (valid_count > 0) {
        VkDependencyInfo di = {
            .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
            .imageMemoryBarrierCount = valid_count,
            .pImageMemoryBarriers = vk_barriers,
        };
        vkCmdPipelineBarrier2(cmd, &di);
    }

    if (vk_barriers != stack_barriers)
        free(vk_barriers);
}
