/*
 * Per-frame command recording + dynamic-rendering pass +
 * synchronization2 submit + present.
 *
 * Layout / transition contract:
 *   begin_frame    UNDEFINED|PRESENT_SRC -> COLOR_ATTACHMENT_OPTIMAL
 *                  (transition on the acquired swapchain image)
 *   begin_pass     vkCmdBeginRendering with a single colour
 *                  attachment matching the swapchain (when desc
 *                  attachments have NULL views), or caller-supplied
 *                  views otherwise.
 *   end_pass       vkCmdEndRendering
 *   submit         COLOR_ATTACHMENT_OPTIMAL -> PRESENT_SRC, then
 *                  end recording and vkQueueSubmit2 with sync.
 *   present        vkQueuePresentKHR waiting on render_finished.
 */
#include "frame.h"
#include "frame_resources.h"
#include "surface/wsi.h"
#include <optics/gfx/vulkan.h>

#include <math.h>

/* The recording frame stack for this thread (ADR-0089 1B-2B). Uploads are
 * device-global and may run on any thread, so a device-level "current frame"
 * would attach one surface's upload to another surface's plan. A thread-local
 * stack follows the actual recording context instead: the frame a synchronous
 * upload belongs to, if any. Work from a worker thread that is not recording a
 * frame has no plan to join; the upload stays on the frame-independent path,
 * and optics_gfx_surface_begin_frame has already flushed any open batch before a
 * frame can sample it. */
#define OPTICS_GFX_CURRENT_FRAME_MAX 8u
static thread_local optics_gfx_frame *g_current_frames[OPTICS_GFX_CURRENT_FRAME_MAX];
static thread_local uint32_t g_current_frame_count;

static void current_frame_push(optics_gfx_frame *f) {
    if (g_current_frame_count < OPTICS_GFX_CURRENT_FRAME_MAX)
        g_current_frames[g_current_frame_count++] = f;
}

static void current_frame_remove(optics_gfx_frame *f) {
    for (uint32_t i = g_current_frame_count; i-- > 0;) {
        if (g_current_frames[i] != f)
            continue;
        for (uint32_t j = i + 1; j < g_current_frame_count; ++j)
            g_current_frames[j - 1] = g_current_frames[j];
        g_current_frame_count--;
        return;
    }
}

optics_gfx_frame *optics_gfx_frame_current(void) {
    return g_current_frame_count ? g_current_frames[g_current_frame_count - 1u] : nullptr;
}

/* Leave the RECORDING state, keeping the device's recording-frame count and
 * this thread's current-frame stack honest. Every transition out of RECORDING
 * goes through here, including resize/release teardown with no submit: a
 * stale TLS entry would attach an unrelated upload to a freed frame (the
 * malloc-perturbed image-retire lane caught exactly that). */
void optics_gfx_frame_leave_recording(optics_gfx_frame *f, bool submitted) {
    if (!f || !f->surface || f->state != OPTICS_GFX_FRAME_STATE_RECORDING)
        return;
    if (!submitted) {
        optics_gfx_per_frame *pf = &f->surface->frames[f->slot];
        for (uint32_t i = 0; i < pf->foreign_image_count; ++i) {
            optics_gfx_frame_foreign_image *entry = &pf->foreign_images[i];
            if (entry->target_layout)
                *entry->target_layout = entry->initial_layout;
        }
        optics_gfx_plan_destroy(&f->plan);
    }
    current_frame_remove(f);
    atomic_fetch_sub_explicit(&f->surface->device->recording_frames, 1u, memory_order_acq_rel);
}

/* ------------------------------------------------------------------ */
/*  Layout transitions (sync2 barriers)                               */
/* ------------------------------------------------------------------ */

static void barrier_to_color_attachment(VkCommandBuffer cmd, VkImage img, VkImageLayout old_layout,
                                        bool foreign_owned, uint32_t graphics_family) {
    VkPipelineStageFlags2 src_stage = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
    VkAccessFlags2 src_access = 0;
    if (old_layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
        src_stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        src_access = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    } else if (old_layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) {
        src_stage = VK_PIPELINE_STAGE_2_COPY_BIT;
        src_access = VK_ACCESS_2_TRANSFER_READ_BIT;
    } else if (old_layout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR || foreign_owned) {
        src_stage = VK_PIPELINE_STAGE_2_NONE;
    }
    VkImageMemoryBarrier2 b = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = src_stage,
        .srcAccessMask = src_access,
        .dstStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        .dstAccessMask =
            VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        .oldLayout = old_layout,
        .newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .srcQueueFamilyIndex =
            foreign_owned ? VK_QUEUE_FAMILY_FOREIGN_EXT : VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = foreign_owned ? graphics_family : VK_QUEUE_FAMILY_IGNORED,
        .image = img,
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

static void barrier_to_readback(VkCommandBuffer cmd, VkImage img) {
    VkImageMemoryBarrier2 b = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        .srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
        .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = img,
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

/* End-of-frame transition. Windowed surfaces go to PRESENT_SRC for the
 * presentation engine; exportable offscreen surfaces return to GENERAL and
 * foreign ownership; plain offscreen surfaces remain TRANSFER_SRC. */
static void barrier_to_final(VkCommandBuffer cmd, VkImage img, bool offscreen, bool exportable,
                             uint32_t graphics_family, VkImageLayout old_layout) {
    VkImageLayout final_layout = exportable  ? VK_IMAGE_LAYOUT_GENERAL
                                 : offscreen ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
                                             : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    if (old_layout == final_layout && !exportable)
        return;
    bool after_readback = old_layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    bool after_copy_dst = old_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    VkImageMemoryBarrier2 b = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = (after_readback || after_copy_dst)
                            ? VK_PIPELINE_STAGE_2_COPY_BIT
                            : VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        .srcAccessMask = after_readback   ? VK_ACCESS_2_TRANSFER_READ_BIT
                         : after_copy_dst ? VK_ACCESS_2_TRANSFER_WRITE_BIT
                                          : VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        .dstStageMask = exportable  ? VK_PIPELINE_STAGE_2_NONE
                        : offscreen ? VK_PIPELINE_STAGE_2_COPY_BIT
                                    : VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
        .dstAccessMask = exportable ? 0 : (offscreen ? VK_ACCESS_2_TRANSFER_READ_BIT : 0),
        .oldLayout = old_layout,
        .newLayout = final_layout,
        .srcQueueFamilyIndex = exportable ? graphics_family : VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = exportable ? VK_QUEUE_FAMILY_FOREIGN_EXT : VK_QUEUE_FAMILY_IGNORED,
        .image = img,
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

/* ------------------------------------------------------------------ */
/*  ADR-0149: damage-scoped presentation                              */
/* ------------------------------------------------------------------ */

static void content_barrier(VkCommandBuffer cmd, VkImage image, VkPipelineStageFlags2 src_stage,
                            VkAccessFlags2 src_access, VkPipelineStageFlags2 dst_stage,
                            VkAccessFlags2 dst_access, VkImageLayout old_layout,
                            VkImageLayout new_layout) {
    VkImageMemoryBarrier2 b = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = src_stage,
        .srcAccessMask = src_access,
        .dstStageMask = dst_stage,
        .dstAccessMask = dst_access,
        .oldLayout = old_layout,
        .newLayout = new_layout,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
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

/* Wait at the stage that will first use the acquired swapchain image. The
 * acquire wait and the layout transition's source scope must intersect. */
static VkPipelineStageFlags2 swapchain_acquire_stage(const optics_gfx_surface *s) {
    return s->content.image ? VK_PIPELINE_STAGE_2_COPY_BIT
                            : VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
}

optics_gfx_result optics_gfx_surface_sync_content(optics_gfx_surface *s, optics_gfx_frame *f) {
    if (!s || !f || s->offscreen || !s->content.image)
        return OPTICS_GFX_OK;
    VkCommandBuffer cmd = optics_gfx_frame_vk_command_buffer(f);
    const uint32_t idx = s->current_image;

    /* What this image is missing: the union of write areas committed since it
     * last presented. This frame's own entry is already in the history, so a
     * frame that wrote nothing and an image that is already current both fall
     * out of the same computation — the latter as an empty result, which needs
     * no copy at all. */
    optics_gfx_rect regions[OPTICS_GFX_FRAME_DAMAGE_CAPACITY];
    bool whole = false;
    const uint32_t count = optics_gfx_damage_history_since(
        &s->damage_history, s->image_epoch[idx], regions, OPTICS_GFX_FRAME_DAMAGE_CAPACITY, &whole);

    const VkImageCopy full = {
        .srcSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
        .dstSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
        .extent = {s->extent.width, s->extent.height, 1},
    };
    optics_gfx_recti boxes[OPTICS_GFX_FRAME_DAMAGE_CAPACITY];
    uint32_t n = 0;
    if (!whole && count > 0) {
        for (uint32_t i = 0; i < count; i++) {
            int32_t x0 = (int32_t)floorf(regions[i].x);
            int32_t y0 = (int32_t)floorf(regions[i].y);
            int32_t x1 = (int32_t)ceilf(regions[i].x + regions[i].w);
            int32_t y1 = (int32_t)ceilf(regions[i].y + regions[i].h);
            if (x0 < 0)
                x0 = 0;
            if (y0 < 0)
                y0 = 0;
            if (x1 > (int32_t)s->extent.width)
                x1 = (int32_t)s->extent.width;
            if (y1 > (int32_t)s->extent.height)
                y1 = (int32_t)s->extent.height;
            if (x1 <= x0 || y1 <= y0)
                continue;
            const optics_gfx_recti box = {x0, y0, (uint32_t)(x1 - x0), (uint32_t)(y1 - y0)};
            /* Decompose against existing boxes so VkImageCopy regions are
             * strictly pairwise-disjoint (VUID-vkCmdCopyImage-pRegions-00124). */
            if (!optics_gfx_append_disjoint_recti(boxes, &n, OPTICS_GFX_FRAME_DAMAGE_CAPACITY,
                                                  box)) {
                whole = true;
                break;
            }
        }
    }
    /* ADR-0089 1B-2B: the presentation blit is a managed write, so it is an
     * OUTPUT node in the frame plan. It reads the persistent content image
     * (whose identity in the plan is the surface that owns it) and writes the
     * acquired presentation image; the Canvas node(s) that wrote the content
     * image are its producers. An empty copy records no node: nothing is
     * written, so there is no write to state. */
    if (whole || n > 0) {
        optics_gfx_render_region region = {.full = true};
        if (!whole && n > 0 && n <= OPTICS_GFX_RENDER_PLAN_MAX_REGION_RECTS) {
            region.full = false;
            region.count = n;
            for (uint32_t i = 0; i < n; ++i) {
                region.rects[i] = (optics_gfx_rect){(float)boxes[i].x, (float)boxes[i].y,
                                                    (float)boxes[i].w, (float)boxes[i].h};
            }
        }
        optics_gfx_render_access accesses[2] = {
            {
                .resource = {OPTICS_GFX_RENDER_RESOURCE_IMAGE, (const void *)s, 0},
                .mode = OPTICS_GFX_RENDER_ACCESS_READ,
                .region = region,
            },
            {
                .resource = {OPTICS_GFX_RENDER_RESOURCE_IMAGE, (const void *)s->images[idx], 0},
                .mode = OPTICS_GFX_RENDER_ACCESS_WRITE,
                .region = region,
            },
        };
        uint32_t dependencies[1] = {};
        uint32_t dependency_count = 0;
        uint32_t producer = optics_gfx_render_plan_last_writer(&f->render_plan, (const void *)s);
        if (producer != UINT32_MAX)
            dependencies[dependency_count++] = producer;
        const optics_gfx_render_node_desc node = {
            .kind = OPTICS_GFX_RENDER_NODE_OUTPUT,
            .label = "surface.present",
            .accesses = accesses,
            .access_count = 2,
            .dependencies = dependencies,
            .dependency_count = dependency_count,
            .required_capabilities = OPTICS_GFX_RENDER_CAP_TRANSFER,
        };
        uint32_t index = 0;
        optics_gfx_result plan_result =
            optics_gfx_render_plan_add_node(&f->render_plan, &node, &index);
        if (plan_result == OPTICS_GFX_OK)
            plan_result = optics_gfx_render_plan_validate_reported(&f->render_plan);
        if (plan_result != OPTICS_GFX_OK) {
            if (f->render_plan.node_count == index + 1u)
                f->render_plan.node_count = index;
            OPTICS_GFX_FAIL(plan_result, "presentation blit cannot be described by the RenderPlan");
            return plan_result;
        }
    }

    if (whole) {
        vkCmdCopyImage(cmd, s->content.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->images[idx],
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &full);
    } else if (n > 0) {
        VkImageCopy copies[OPTICS_GFX_FRAME_DAMAGE_CAPACITY];
        for (uint32_t i = 0; i < n; i++) {
            copies[i] = (VkImageCopy){
                .srcSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
                .srcOffset = {boxes[i].x, boxes[i].y, 0},
                .dstSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
                .dstOffset = {boxes[i].x, boxes[i].y, 0},
                .extent = {boxes[i].w, boxes[i].h, 1},
            };
        }
        vkCmdCopyImage(cmd, s->content.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->images[idx],
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, n, copies);
    }

    /* The copies must be visible to the presentation engine's read of the image;
     * `barrier_to_final` orders that at the end of submit. Recording the epoch
     * here — not at the copy — is what makes the next reacquisition of *this*
     * image ask for exactly the frames it will have missed. */
    s->image_epoch[idx] = s->damage_history.committed;
    s->image_layouts[idx] = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    return OPTICS_GFX_OK;
}

/* ------------------------------------------------------------------ */
/*  Frame lifecycle                                                   */
/* ------------------------------------------------------------------ */

/* Copy one caller-supplied damage set into a frame-owned fixed set. Overflow
 * degrades to full rather than truncating: the one failure mode this pipeline
 * must never have is "forgot a changed region". */
static void frame_copy_damage_set(optics_gfx_frame_damage_set *dst, bool *dst_full,
                                  const optics_gfx_damage *src, bool src_full) {
    dst->count = 0;
    *dst_full = src_full;
    if (src_full || !src || src->count == 0)
        return;
    for (uint32_t i = 0; i < src->count; i++) {
        const optics_gfx_rect r = src->rects[i];
        if (!(r.w > 0.0f) || !(r.h > 0.0f))
            continue;
        if (!optics_gfx_rect_set_append_disjoint(dst->rects, &dst->count,
                                                 OPTICS_GFX_FRAME_DAMAGE_CAPACITY, r)) {
            dst->count = 0;
            *dst_full = true;
            return;
        }
    }
}

/* Derive what the caller must paint into the acquired image.
 *
 * Windowed content-backed surfaces keep one authoritative image and repair an
 * acquired swapchain image by copying the epochs it missed at submit. Their
 * canvas scope is therefore only the current damage. Offscreen surfaces render
 * directly into the acquired image, so the scope is the missed history union the
 * current damage. The caller never has to know which strategy is in use. */
static void frame_compute_repaint(optics_gfx_surface *s, optics_gfx_frame *f) {
    f->repaint.count = 0;
    f->repaint_full = false;
    if (f->damage_full) {
        f->repaint_full = true;
        return;
    }

    const bool content_backed = !s->offscreen && s->content.image != VK_NULL_HANDLE;
    const uint64_t image_epoch = s->image_epoch[s->current_image];
    if (content_backed && image_epoch != OPTICS_GFX_DAMAGE_EPOCH_NONE) {
        f->repaint = f->damage;
        return;
    }

    optics_gfx_rect history[OPTICS_GFX_FRAME_DAMAGE_CAPACITY];
    bool history_full = false;
    const uint32_t history_count = optics_gfx_damage_history_since(
        &s->damage_history, image_epoch, history, OPTICS_GFX_FRAME_DAMAGE_CAPACITY, &history_full);
    if (history_full) {
        f->repaint_full = true;
        return;
    }
    for (uint32_t i = 0; i < history_count; i++) {
        if (!optics_gfx_rect_set_append_disjoint(f->repaint.rects, &f->repaint.count,
                                                 OPTICS_GFX_FRAME_DAMAGE_CAPACITY, history[i])) {
            f->repaint.count = 0;
            f->repaint_full = true;
            return;
        }
    }
    for (uint32_t i = 0; i < f->damage.count; i++) {
        if (!optics_gfx_rect_set_append_disjoint(f->repaint.rects, &f->repaint.count,
                                                 OPTICS_GFX_FRAME_DAMAGE_CAPACITY,
                                                 f->damage.rects[i])) {
            f->repaint.count = 0;
            f->repaint_full = true;
            return;
        }
    }
}

/* Keep device loss distinct from a stale swapchain, even if a resize races
 * the failing frame. A window with an acquired, unsubmitted image must
 * replace its acquire semaphore before the next begin. */
static optics_gfx_result frame_vk_failure(optics_gfx_surface *s, VkResult vr, bool acquired,
                                          const char *message) {
    const optics_gfx_result r = wsi_result(vr);
    if (r == OPTICS_GFX_ERROR_DEVICE_LOST || r == OPTICS_GFX_ERROR_NATIVE_SURFACE_LOST)
        s->wsi_error = r;
    else if (acquired && !s->offscreen)
        s->wsi_error = OPTICS_GFX_ERROR_SURFACE_LOST;
    OPTICS_GFX_FAIL_VK(r, message, vr);
    return r;
}

static VkResult create_slot_fence(optics_gfx_surface *s, optics_gfx_per_frame *pf) {
    const VkFenceCreateInfo fci = {
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .flags = VK_FENCE_CREATE_SIGNALED_BIT,
    };
    return optics_gfx_vk_create_fence(s->device, &fci, &pf->in_flight);
}

optics_gfx_result optics_gfx_surface_begin_frame(optics_gfx_surface *s,
                                                 const optics_gfx_frame_begin_desc *desc,
                                                 optics_gfx_frame **out) {
    if (!s || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (desc && desc->damage.count > 0 && !desc->damage.rects) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "frame damage names a count but no rects");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }

    if (s->frame_active) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE,
                        "optics_gfx_surface_begin_frame called while a frame is already in flight");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    if (s->wsi_error != OPTICS_GFX_OK)
        return s->wsi_error;
    if (s->extent.width == 0 || s->extent.height == 0) {
        /* Minimised — nothing to render to. */
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }

    /* A frame must never sample resources whose upload is still
     * unsubmitted: flush any open upload batch first. */
    {
        optics_gfx_result fr = optics_gfx_uploads_flush(s->device);
        if (fr == OPTICS_GFX_ERROR_DEVICE_LOST)
            s->wsi_error = fr;
        if (fr != OPTICS_GFX_OK)
            return fr;
    }

    uint64_t timeout = 0;
    if (desc && desc->non_blocking) {
        timeout = 0;
    } else if (desc && desc->timeout_ns) {
        timeout = desc->timeout_ns;
    } else {
        timeout = OPTICS_GFX_DEFAULT_FRAME_TIMEOUT_NS;
    }

    uint32_t slot = s->current_frame;
    if (s->offscreen && s->image_export_leases && s->image_export_leases[slot] > 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BUSY,
                        "image slot still leased by an external dma-buf consumer");
        return OPTICS_GFX_ERROR_BUSY;
    }
    optics_gfx_per_frame *pf = &s->frames[slot];
    VkDevice vkd = s->device->device;

    /* An out-of-memory submission can also fail to allocate its replacement
     * fence. Retry that allocation before using the slot again. */
    if (!pf->in_flight) {
        const VkResult retry = create_slot_fence(s, pf);
        if (retry != VK_SUCCESS)
            return frame_vk_failure(s, retry, false, "frame fence recreation failed");
    }

    /* Wait for this slot's previous submit to finish. */
    VkResult vr = vkWaitForFences(vkd, 1, &pf->in_flight, VK_TRUE, timeout);
    if (vr == VK_TIMEOUT)
        return OPTICS_GFX_ERROR_TIMEOUT;
    if (vr != VK_SUCCESS)
        return frame_vk_failure(s, vr, false, "vkWaitForFences failed");
    /* The slot's previous batch just retired; because the graphics queue
     * is FIFO, every batch up to its serial is done. Raise the retire
     * watermark so zombies parked before it are destroyed now. */
    optics_gfx_vk_note_graphics_completed(s->device, pf->submitted_serial);
    if (s->last_readback_slot == slot)
        s->last_readback_completed = true;
    optics_gfx_foreign_images_clear(s, pf);

    /* An unexported payload cannot be signalled again. The slot fence above
     * has retired its submission, so the semaphore can now be destroyed. */
    if (pf->completion_export_pending) {
        optics_gfx_vk_semaphore_object_destroyed(s->device, pf->completion_export);
        pf->completion_export = VK_NULL_HANDLE;
        pf->completion_export_pending = false;
    }

    /* If a previous offscreen submission on this slot signalled the binary
     * export semaphore without exporting its SYNC_FD (e.g. a deferred or
     * abandoned external flip), recreate the semaphore now that pf->in_flight
     * has retired so the upcoming vkQueueSubmit2 starts from an unsignalled
     * binary semaphore. */
    if (s->offscreen && s->render_finished[slot] != VK_NULL_HANDLE &&
        !s->image_sync_exported[slot]) {
        VkExportSemaphoreCreateInfo export_info = {
            .sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
            .handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
        };
        VkSemaphoreCreateInfo semaphore_info = {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
            .pNext = &export_info,
        };
        VkSemaphore replacement = VK_NULL_HANDLE;
        vr = optics_gfx_vk_create_semaphore(s->device, &semaphore_info, &replacement);
        if (vr != VK_SUCCESS)
            return frame_vk_failure(s, vr, false, "offscreen export semaphore reset failed");
        optics_gfx_vk_semaphore_object_destroyed(s->device, s->render_finished[slot]);
        s->render_finished[slot] = replacement;
        s->image_sync_exported[slot] = true;
    }

    /* Acquire. Offscreen surfaces have no swapchain (ADR-0013): the
     * image index is the frame slot and the fence wait above already
     * serialised its reuse. */
    uint32_t image_index = slot;
    if (s->offscreen)
        goto acquired;
    vr = vkAcquireNextImageKHR(vkd, s->swapchain, timeout, pf->image_acquired, VK_NULL_HANDLE,
                               &image_index);
    if (vr == VK_TIMEOUT || vr == VK_NOT_READY) {
        /* No swapchain image became available within the caller's timeout.
         * Not an error: the presentation engine is simply not releasing images
         * (e.g. the compositor has the display asleep or the surface occluded).
         * Report it distinctly so the caller can skip the frame and retry
         * instead of treating it as a backend failure. The acquire neither
         * signals image_acquired nor consumes an image on timeout, so no
         * cleanup is required before the next begin_frame. */
        return OPTICS_GFX_ERROR_TIMEOUT;
    }
    s->wsi_error = wsi_result(vr);
    if (s->wsi_error != OPTICS_GFX_OK) {
        OPTICS_GFX_FAIL_VK(s->wsi_error, "vkAcquireNextImageKHR failed", vr);
        return s->wsi_error;
    }
    s->acquire_suboptimal = vr == VK_SUBOPTIMAL_KHR;
acquired:
    s->current_image = image_index;

    /* Reset command recording while the slot fence remains signalled. The
     * fence is reset only immediately before queue submission, so a recording
     * failure cannot leave a permanently-unsignalled slot. */
    vr = vkResetCommandPool(vkd, pf->pool, 0);
    if (vr != VK_SUCCESS)
        return frame_vk_failure(s, vr, true, "vkResetCommandPool failed");

    /* Recycle this slot's transient ring slice. */
    s->transient.cursor[slot] = 0;

    /* Collect prior-frame timestamps before resetting this slot's
     * query pool. The fence wait above guarantees they're available. */
    pf->ts_result_count = 0;
    if (pf->query_pool && pf->ts_was_submitted && pf->ts_scope_count > 0) {
        uint64_t raw[OPTICS_GFX_MAX_TIMESTAMPS_PER_FRAME * 2];
        uint32_t count = pf->ts_next;
        if (count > 0 && count <= OPTICS_GFX_MAX_TIMESTAMPS_PER_FRAME * 2) {
            VkResult qr =
                vkGetQueryPoolResults(vkd, pf->query_pool, 0, count, sizeof(raw[0]) * count, raw,
                                      sizeof(raw[0]), VK_QUERY_RESULT_64_BIT);
            if (qr == VK_ERROR_DEVICE_LOST)
                return frame_vk_failure(s, qr, true, "vkGetQueryPoolResults failed");
            if (qr == VK_SUCCESS) {
                uint32_t n = pf->ts_scope_count;
                if (n > OPTICS_GFX_MAX_TIMESTAMPS_PER_FRAME)
                    n = OPTICS_GFX_MAX_TIMESTAMPS_PER_FRAME;
                for (uint32_t i = 0; i < n; ++i) {
                    optics_gfx_timestamp_scope *sc = &pf->ts_scopes[i];
                    if (sc->end_query == UINT32_MAX)
                        continue;
                    uint64_t b = raw[sc->begin_query];
                    uint64_t e = raw[sc->end_query];
                    pf->ts_results[pf->ts_result_count++] = (optics_gfx_timestamp_result){
                        .label = sc->label,
                        .ms = optics_gfx_timestamp_ms(s->device, b, e),
                    };
                }
            }
        }
    }
    if (pf->upload_timer && pf->upload_timer->label) {
        if (pf->ts_was_submitted) {
            optics_gfx_timestamp_result result = {};
            optics_gfx_upload_timer_collect(s->device, pf->upload_timer, &result);
            if (result.label)
                pf->ts_results[pf->ts_result_count++] = result;
        }
        pf->upload_timer->label = nullptr;
    }
    pf->ts_was_submitted = false;
    pf->ts_next = 0;
    pf->ts_scope_count = 0;
    pf->ts_open_top = 0;
    pf->ts_ignored_depth = 0;
    if (pf->query_pool) {
        vkResetQueryPool(vkd, pf->query_pool, 0, OPTICS_GFX_MAX_TIMESTAMPS_PER_FRAME * 2);
    }

    VkCommandBufferBeginInfo cbbi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    vr = vkBeginCommandBuffer(pf->cmd, &cbbi);
    if (vr != VK_SUCCESS)
        return frame_vk_failure(s, vr, true, "vkBeginCommandBuffer failed");

    /* ADR-0149: a windowed frame renders into the persistent content image, not
     * into the acquired swapchain image. The acquired image is only a
     * presentation buffer; it receives pixels at submit time, restricted to what
     * the frame's passes actually wrote. Transitioning it to COLOR_ATTACHMENT
     * here is therefore unnecessary — and would be wrong for the copy source,
     * which is TRANSFER_SRC from the content image.
     *
     * Offscreen surfaces keep the direct-image path: their "rotation" is one
     * image per frame slot, so a damage-scoped pass accumulates correctly. */
    if (!s->offscreen && s->content.image) {
        /* The content image is the render target for every pass of this frame,
         * so it arrives in COLOR_ATTACHMENT from the previous frame (or UNDEFINED
         * on first use). */
        const VkImageLayout content_layout = s->content.layout;
        VkPipelineStageFlags2 src_stage = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
        VkAccessFlags2 src_access = 0;
        if (content_layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) {
            src_stage = VK_PIPELINE_STAGE_2_COPY_BIT;
            src_access = VK_ACCESS_2_TRANSFER_READ_BIT;
        } else if (content_layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
            src_stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            src_access = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        } else if (content_layout != VK_IMAGE_LAYOUT_UNDEFINED) {
            src_stage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            src_access = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_TRANSFER_READ_BIT |
                         VK_ACCESS_2_SHADER_READ_BIT;
        }
        content_barrier(pf->cmd, s->content.image, src_stage, src_access,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
                            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                        content_layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        s->content.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        /* The acquired image is the copy destination for this frame. Its prior
         * layout is whatever the previous present of *this image* left behind
         * (PRESENT_SRC, or UNDEFINED before its first present). */
        const VkPipelineStageFlags2 stage = swapchain_acquire_stage(s);
        content_barrier(pf->cmd, s->images[image_index], stage, 0, stage,
                        VK_ACCESS_2_TRANSFER_WRITE_BIT, s->image_layouts[image_index],
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        s->image_layouts[image_index] = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    } else if (!s->offscreen) {
        const VkPipelineStageFlags2 stage = swapchain_acquire_stage(s);
        content_barrier(pf->cmd, s->images[image_index], stage, 0, stage,
                        VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
                            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                        s->image_layouts[image_index], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        s->image_layouts[image_index] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    } else {
        barrier_to_color_attachment(pf->cmd, s->images[image_index], s->image_layouts[image_index],
                                    s->image_foreign_owned[image_index],
                                    s->device->graphics_family);
        s->image_layouts[image_index] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        /* A recorded ownership transfer takes effect only at submit. */
    }

    /* Surface-owned frame slot. Stable pointer for the caller's
     * lifetime of this frame; cleared by optics_gfx_frame_present. Safe
     * for a single thread driving multiple surfaces (the old
     * thread_local design clobbered other surfaces' slots). */
    s->frame_slot = (struct optics_gfx_frame){
        .surface = s,
        .slot = slot,
        .state = OPTICS_GFX_FRAME_STATE_RECORDING,
    };
    /* ADR-0147: the plan recycles this slot's secondaries. The fence wait
     * for `slot` above already guarantees nothing the previous plan
     * recorded is still executing. */
    optics_gfx_plan_reset(&s->frame_slot.plan, &s->frame_slot.render_plan, s->device, pf);
    optics_gfx_render_target render_target = {
        .width = s->extent.width,
        .height = s->extent.height,
        .scale = 1.0f,
        .format = optics_gfx_format_from_vk(s->format),
        .color_space = s->content_space,
        .sample_count = 1,
        .load = true,
        .store = true,
        .capabilities = OPTICS_GFX_RENDER_CAP_SAMPLED_IMAGE | OPTICS_GFX_RENDER_CAP_STORAGE_IMAGE |
                        OPTICS_GFX_RENDER_CAP_STORAGE_BUFFER | OPTICS_GFX_RENDER_CAP_TRANSFER |
                        OPTICS_GFX_RENDER_CAP_COLOR_ATTACHMENT | OPTICS_GFX_RENDER_CAP_COMPUTE |
                        OPTICS_GFX_RENDER_CAP_SCENE,
    };
    optics_gfx_render_plan_init(&s->frame_slot.render_plan, &render_target);
    {
        const optics_gfx_damage damage = desc ? desc->damage : (optics_gfx_damage){};
        const bool damage_full = desc ? desc->damage_full : true;
        frame_copy_damage_set(&s->frame_slot.damage, &s->frame_slot.damage_full, &damage,
                              damage_full);
        frame_compute_repaint(s, &s->frame_slot);
    }
    s->frame_active = true;
    atomic_fetch_add_explicit(&s->device->recording_frames, 1u, memory_order_acq_rel);
    current_frame_push(&s->frame_slot);
    *out = &s->frame_slot;
    return OPTICS_GFX_OK;
}

/* ------------------------------------------------------------------ */
/*  Submit + present                                                  */
/* ------------------------------------------------------------------ */

/* No commands reached a usable queue. Discard speculative damage and query
 * writes, and retire the CPU borrow on the recording thread. The event-loop
 * thread may tear down this surface as soon as the presenter returns. */
static optics_gfx_result frame_reject_submission(optics_gfx_frame *f, optics_gfx_result result) {
    optics_gfx_surface *s = f->surface;
    s->frames[f->slot].ts_was_submitted = false;
    optics_gfx_frame_leave_recording(f, false);
    f->state = OPTICS_GFX_FRAME_STATE_INVALID;
    s->frame_active = false;
    optics_gfx_surface_invalidate_damage(s);
    if (result == OPTICS_GFX_ERROR_DEVICE_LOST || result == OPTICS_GFX_ERROR_NATIVE_SURFACE_LOST)
        s->wsi_error = result;
    else if (!s->offscreen)
        s->wsi_error = OPTICS_GFX_ERROR_SURFACE_LOST;
    else
        s->image_layouts[s->current_image] = s->image_foreign_owned[s->current_image]
                                                 ? VK_IMAGE_LAYOUT_GENERAL
                                                 : VK_IMAGE_LAYOUT_UNDEFINED;
    return result;
}

void optics_gfx_frame_cancel(optics_gfx_frame *f) {
    if (!f || f->state != OPTICS_GFX_FRAME_STATE_RECORDING || optics_gfx_frame_has_active_pass(f))
        return;
    /* No fence was reset and no queue submission occurred. Reuse the
     * rejection path to clear the current frame and invalidate damage. */
    (void)frame_reject_submission(f, OPTICS_GFX_OK);
}

static optics_gfx_result frame_submit_failure(optics_gfx_frame *f, VkResult vr) {
    optics_gfx_surface *s = f->surface;
    /* A lost device is terminal. Its fence may still be associated with
     * work, so leave destruction to normal surface teardown after idle. */
    if (vr != VK_ERROR_DEVICE_LOST) {
        /* No submission will signal the reset fence. Do not turn a second
         * allocation failure into a spurious device restart. */
        optics_gfx_per_frame *pf = &s->frames[f->slot];
        optics_gfx_vk_fence_object_destroyed(s->device, pf->in_flight);
        const VkResult restore = create_slot_fence(s, pf);
        if (restore != VK_SUCCESS) {
            if (s->last_submitted_slot == f->slot)
                s->last_submitted_slot = UINT32_MAX;
            if (s->last_readback_slot == f->slot)
                s->last_readback_slot = UINT32_MAX;
            return frame_reject_submission(
                f, frame_vk_failure(s, restore, true, "frame fence recreation failed"));
        }
    }
    return frame_reject_submission(f, frame_vk_failure(s, vr, true, "vkQueueSubmit2 failed"));
}

optics_gfx_result optics_gfx_frame_request_completion_fd(optics_gfx_frame *f) {
    if (!f || !f->surface || f->state != OPTICS_GFX_FRAME_STATE_RECORDING)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    optics_gfx_surface *s = f->surface;
    optics_gfx_device *d = s->device;
    if (s->offscreen || !d->pfn_get_semaphore_fd)
        return OPTICS_GFX_ERROR_UNSUPPORTED;

    optics_gfx_per_frame *pf = &s->frames[f->slot];
    if (!pf->completion_export) {
        const VkExportSemaphoreCreateInfo export_info = {
            .sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
            .handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
        };
        const VkSemaphoreCreateInfo semaphore_info = {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
            .pNext = &export_info,
        };
        VkResult vr = optics_gfx_vk_create_semaphore(d, &semaphore_info, &pf->completion_export);
        if (vr != VK_SUCCESS)
            return frame_vk_failure(s, vr, false, "window completion semaphore creation failed");
    }
    f->completion_requested = true;
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_frame_take_completion_fd(optics_gfx_frame *f, int *out_fd) {
    if (!out_fd)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_fd = -1;
    if (!f || !f->surface || f->state != OPTICS_GFX_FRAME_STATE_SUBMITTED)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    optics_gfx_surface *s = f->surface;
    optics_gfx_per_frame *pf = &s->frames[f->slot];
    if (!pf->completion_export_pending)
        return OPTICS_GFX_ERROR_INVALID_STATE;

    PFN_vkGetSemaphoreFdKHR get_fd = s->device->pfn_get_semaphore_fd;
    if (!get_fd)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    const VkSemaphoreGetFdInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
        .semaphore = pf->completion_export,
        .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    VkResult vr = get_fd(s->device->device, &info, out_fd);
    if (vr != VK_SUCCESS)
        return frame_vk_failure(s, vr, false, "window completion semaphore export failed");
    pf->completion_export_pending = false;
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_frame_submit(optics_gfx_frame *f) {
    if (!f || !f->surface || f->state != OPTICS_GFX_FRAME_STATE_RECORDING)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    optics_gfx_surface *s = f->surface;
    optics_gfx_per_frame *pf = &s->frames[f->slot];

    if (f->pass_active) {
        optics_gfx_frame_end_pass(f);
    }
    f->canvas_pass_active = false;

    if (f->target_error != OPTICS_GFX_OK)
        return frame_reject_submission(f, f->target_error);

    bool copy_readback = s->offscreen_require_readback || f->readback_requested;
    optics_gfx_readback_region readback_region = s->offscreen_require_readback
                                              ? (optics_gfx_readback_region){
                                                    .width = s->extent.width,
                                                    .height = s->extent.height,
                                                }
                                              : f->readback_region;

    /* Deferred compute can sample imported images. Finish it before
     * returning ownership to the foreign queue family. */
    optics_gfx_result plan_result = optics_gfx_plan_finalize(&f->plan, pf->cmd);
    if (plan_result != OPTICS_GFX_OK)
        return frame_reject_submission(f, plan_result);
    optics_gfx_foreign_images_record_release(s, pf);
    bool foreign_acquire_recorded = false;
    VkResult vr = optics_gfx_foreign_images_record_acquire(s, pf, &foreign_acquire_recorded);
    if (vr != VK_SUCCESS) {
        return frame_reject_submission(
            f, frame_vk_failure(s, vr, true, "foreign image acquire recording failed"));
    }

    /* ADR-0149: on a windowed surface the frame rendered into the content image,
     * so that is what readback must copy from — and it is the complete frame, so
     * a damage-scoped frame reads back correctly rather than a half-updated
     * swapchain image. */
    const bool content_backed = !s->offscreen && s->content.image != VK_NULL_HANDLE;
    const VkImage frame_output = content_backed ? s->content.image : s->images[s->current_image];

    if (copy_readback) {
        barrier_to_readback(pf->cmd, frame_output);
        VkBufferImageCopy region = {
            .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
            .imageOffset = {(int32_t)readback_region.x, (int32_t)readback_region.y, 0},
            .imageExtent = {readback_region.width, readback_region.height, 1},
        };
        vkCmdCopyImageToBuffer(pf->cmd, frame_output, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               s->readback_staging->buffer, 1, &region);

        /* All in-flight slots share this surface's staging buffer. Order
         * both host reads and a following frame's overwrite of that buffer. */
        VkBufferMemoryBarrier2 readback_barrier = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT | VK_PIPELINE_STAGE_2_COPY_BIT,
            .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer = s->readback_staging->buffer,
            .size = VK_WHOLE_SIZE,
        };
        VkDependencyInfo readback_dependency = {
            .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
            .bufferMemoryBarrierCount = 1,
            .pBufferMemoryBarriers = &readback_barrier,
        };
        vkCmdPipelineBarrier2(pf->cmd, &readback_dependency);
    }

    /* Commit this frame's *delta* into the epoch history for every surface,
     * windowed or offscreen. Submission is the commit point for image content:
     * a later KMS rejection abandons the flip, not the pixels. The delta is the
     * caller's current damage, not the repaint scope: an offscreen image also
     * writes the history it missed, and re-committing that as new damage would
     * make first-use Full circulate around the ring forever. */
    f->epoch = optics_gfx_damage_history_commit(&s->damage_history, f->damage.rects,
                                                f->damage.count, f->damage_full);

    if (content_backed) {
        /* Content image -> TRANSFER_SRC for the copy. It was left in
         * COLOR_ATTACHMENT (or TRANSFER_SRC by a preceding readback barrier). */
        if (!copy_readback) {
            content_barrier(pf->cmd, s->content.image,
                            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
                            VK_ACCESS_2_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        }
        s->content.layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

        optics_gfx_result sync = optics_gfx_surface_sync_content(s, f);
        if (sync != OPTICS_GFX_OK) {
            /* The copy is the only thing that makes this image coherent with
             * the content image. A failed sync invalidates every epoch rather
             * than leaving a silently stale image in the rotation. */
            return frame_reject_submission(f, sync);
        }
    } else {
        /* Offscreen surfaces render directly into the acquired image; the
         * commit above is the image's new content epoch. */
        s->image_epoch[s->current_image] = f->epoch;
    }

    /* Copy-destination images went to TRANSFER_DST in sync_content; the final
     * transition therefore starts from TRANSFER_DST, not COLOR_ATTACHMENT. */
    const VkImageLayout swapchain_old_layout =
        content_backed ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL
                       : (copy_readback ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
                                        : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    barrier_to_final(pf->cmd, s->images[s->current_image], s->offscreen, s->offscreen_exportable,
                     s->device->graphics_family, swapchain_old_layout);

    pf->ts_was_submitted = pf->ts_scope_count > 0 || (pf->upload_timer && pf->upload_timer->label);

    vr = vkEndCommandBuffer(pf->cmd);
    if (vr != VK_SUCCESS)
        return frame_reject_submission(f,
                                       frame_vk_failure(s, vr, true, "vkEndCommandBuffer failed"));

    vr = vkResetFences(s->device->device, 1, &pf->in_flight);
    if (vr != VK_SUCCESS)
        return frame_reject_submission(f, frame_vk_failure(s, vr, true, "vkResetFences failed"));

    if (s->offscreen) {
        /* No window-system acquire semaphore exists. Reused imported
         * dma-bufs may still contribute per-frame acquire-fence waits. */
        uint32_t wait_count = optics_gfx_foreign_images_build_waits(pf, 0);
        VkCommandBufferSubmitInfo command_buffers[2] = {};
        uint32_t command_buffer_count = 0;
        if (foreign_acquire_recorded) {
            command_buffers[command_buffer_count++] = (VkCommandBufferSubmitInfo){
                .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
                .commandBuffer = pf->foreign_acquire_cmd,
            };
        }
        command_buffers[command_buffer_count++] = (VkCommandBufferSubmitInfo){
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
            .commandBuffer = pf->cmd,
        };
        VkSemaphoreSubmitInfo signal = {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .semaphore = s->render_finished[s->current_image],
            .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        };
        bool signal_sync = signal.semaphore != VK_NULL_HANDLE;
        VkSubmitInfo2 osi = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
            .waitSemaphoreInfoCount = wait_count,
            .pWaitSemaphoreInfos = wait_count ? pf->foreign_waits : nullptr,
            .commandBufferInfoCount = command_buffer_count,
            .pCommandBufferInfos = command_buffers,
            .signalSemaphoreInfoCount = signal_sync ? 1u : 0u,
            .pSignalSemaphoreInfos = signal_sync ? &signal : nullptr,
        };
        optics_gfx_platform_mutex_lock(&s->device->queue_lock);
        vr = vkQueueSubmit2(s->device->graphics_queue, 1, &osi, pf->in_flight);
        if (vr == VK_SUCCESS)
            pf->submitted_serial = optics_gfx_vk_note_graphics_submission(s->device);
        optics_gfx_platform_mutex_unlock(&s->device->queue_lock);
        if (vr != VK_SUCCESS)
            return frame_submit_failure(f, vr);
        optics_gfx_foreign_images_submit_succeeded(pf);
        s->last_submitted_slot = f->slot;
        if (copy_readback) {
            s->last_readback_slot = f->slot;
            s->last_readback_completed = false;
            s->last_readback_region = readback_region;
        }
        s->image_layouts[s->current_image] = s->offscreen_exportable
                                                 ? VK_IMAGE_LAYOUT_GENERAL
                                                 : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        s->image_foreign_owned[s->current_image] = s->offscreen_exportable;
        s->image_sync_exported[s->current_image] = false;
        optics_gfx_frame_leave_recording(f, true);
        f->state = OPTICS_GFX_FRAME_STATE_SUBMITTED;
        return OPTICS_GFX_OK;
    }

    /* Windowed path: signal the acquired image's render-finished semaphore.
     * Indexing by image (rather than frame slot) makes reuse safe with respect
     * to the presentation engine. */
    VkSemaphoreSubmitInfo window_wait = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = pf->image_acquired,
        .stageMask = swapchain_acquire_stage(s),
    };
    uint32_t foreign_wait_count = optics_gfx_foreign_images_build_waits(pf, 1);
    const VkSemaphoreSubmitInfo *waits = &window_wait;
    uint32_t wait_count = 1;
    if (foreign_wait_count > 0) {
        pf->foreign_waits[0] = window_wait;
        waits = pf->foreign_waits;
        wait_count += foreign_wait_count;
    }
    const VkSemaphoreSubmitInfo signals[] = {
        {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .semaphore = s->render_finished[s->current_image],
            .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        },
        {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .semaphore = pf->completion_export,
            .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        },
    };
    VkCommandBufferSubmitInfo command_buffers[2] = {};
    uint32_t command_buffer_count = 0;
    if (foreign_acquire_recorded) {
        command_buffers[command_buffer_count++] = (VkCommandBufferSubmitInfo){
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
            .commandBuffer = pf->foreign_acquire_cmd,
        };
    }
    command_buffers[command_buffer_count++] = (VkCommandBufferSubmitInfo){
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
        .commandBuffer = pf->cmd,
    };
    VkSubmitInfo2 si = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .waitSemaphoreInfoCount = wait_count,
        .pWaitSemaphoreInfos = waits,
        .commandBufferInfoCount = command_buffer_count,
        .pCommandBufferInfos = command_buffers,
        .signalSemaphoreInfoCount = f->completion_requested ? 2u : 1u,
        .pSignalSemaphoreInfos = signals,
    };
    optics_gfx_platform_mutex_lock(&s->device->queue_lock);
    vr = vkQueueSubmit2(s->device->graphics_queue, 1, &si, pf->in_flight);
    if (vr == VK_SUCCESS)
        pf->submitted_serial = optics_gfx_vk_note_graphics_submission(s->device);
    optics_gfx_platform_mutex_unlock(&s->device->queue_lock);
    if (vr != VK_SUCCESS)
        return frame_submit_failure(f, vr);
    optics_gfx_foreign_images_submit_succeeded(pf);
    if (copy_readback) {
        s->last_readback_slot = f->slot;
        s->last_readback_completed = false;
        s->last_readback_region = readback_region;
    }
    s->image_layouts[s->current_image] = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    pf->completion_export_pending = f->completion_requested;
    optics_gfx_frame_leave_recording(f, true);
    f->state = OPTICS_GFX_FRAME_STATE_SUBMITTED;
    return OPTICS_GFX_OK;
}

/* Use the display-facing history, which includes any writes since the last
 * successful present. Repaint scope is instead relative to the image slot. */
static uint32_t frame_present_rectangles(const optics_gfx_surface *s, VkRectLayerKHR *rects) {
    optics_gfx_rect damage[OPTICS_GFX_DAMAGE_CAPACITY];
    uint32_t count = 0;
    bool full = false;
    const optics_gfx_surface_scanout_damage_opts opts = {
        .out_rects = damage,
        .capacity = OPTICS_GFX_DAMAGE_CAPACITY,
        .out_count = &count,
        .out_full = &full,
    };
    if (optics_gfx_surface_scanout_damage(s, &opts) != OPTICS_GFX_OK || full)
        return 0;

    uint32_t written = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const optics_gfx_rect r = damage[i];
        const float right = r.x + r.w;
        const float bottom = r.y + r.h;
        if (!isfinite(r.x) || !isfinite(r.y) || !isfinite(right) || !isfinite(bottom))
            return 0;
        const float width = (float)s->extent.width;
        const float height = (float)s->extent.height;
        const int32_t x0 = (int32_t)floorf(fminf(width, fmaxf(0.0f, r.x)));
        const int32_t y0 = (int32_t)floorf(fminf(height, fmaxf(0.0f, r.y)));
        const int32_t x1 = (int32_t)ceilf(fminf(width, fmaxf(0.0f, right)));
        const int32_t y1 = (int32_t)ceilf(fminf(height, fmaxf(0.0f, bottom)));
        if (x0 < x1 && y0 < y1) {
            rects[written++] = (VkRectLayerKHR){
                .offset = {x0, y0},
                .extent = {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0)},
                .layer = 0,
            };
        }
    }
    return written;
}

void optics_gfx_frame_set_present_trace(optics_gfx_frame *f, optics_gfx_present_trace *trace) {
    if (f && f->surface && f->state == OPTICS_GFX_FRAME_STATE_SUBMITTED && !f->surface->offscreen)
        f->present_trace = trace && trace->now_ns ? trace : nullptr;
}

optics_gfx_result optics_gfx_frame_present(optics_gfx_frame *f) {
    if (!f || !f->surface || f->state != OPTICS_GFX_FRAME_STATE_SUBMITTED)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    OPTICS_GFX_PROFILE_ZONE(z_present, "gfx.frame_present");
    optics_gfx_surface *s = f->surface;

    if (s->offscreen) {
        /* Nothing to present (ADR-0013); complete the frame so the
         * caller's begin → submit → present loop works unchanged. */
        s->current_frame = (s->current_frame + 1u) % s->frames_in_flight;
        s->presented_epoch = f->epoch;
        s->frame_active = false;
        f->state = OPTICS_GFX_FRAME_STATE_PRESENTED;
        /* ADR-0129 decision 4: the frame boundary is the only drain point
         * that can be enforced continuously without stalling, so it is
         * checked here in every build. The check is a read of the ledger's
         * atomics and a no-op when nothing frame-lifetime is live. */
        (void)optics_gfx_observe_frame_drain_check(f->surface->device);
        OPTICS_GFX_PROFILE_ZONE_END(z_present);
        return OPTICS_GFX_OK;
    }

    /* Synchronous present on the calling (main) thread. Mesa's WSI
     * dispatches Wayland events inside vkQueuePresentKHR; running it on
     * the same thread as the window event loop (e.g. glfwPollEvents)
     * keeps the wl_display single-threaded. The per-image render_finished
     * semaphore signalled by optics_gfx_frame_submit gates the present on
     * rendering completion. queue_lock serialises vs concurrent submits
     * on the same queue. */
    VkRectLayerKHR rectangles[OPTICS_GFX_DAMAGE_CAPACITY];
    const VkPresentRegionKHR region = {
        .rectangleCount =
            s->device->has_incremental_present ? frame_present_rectangles(s, rectangles) : 0,
        .pRectangles = rectangles,
    };
    const VkPresentRegionsKHR present_regions = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR,
        .swapchainCount = 1,
        .pRegions = &region,
    };
    VkPresentInfoKHR pi = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .pNext = region.rectangleCount ? &present_regions : nullptr,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &s->render_finished[s->current_image],
        .swapchainCount = 1,
        .pSwapchains = &s->swapchain,
        .pImageIndices = &s->current_image,
    };
    OPTICS_GFX_PROFILE_ZONE(z_vk_present, "gfx.vkQueuePresent");
    optics_gfx_present_trace *trace = f->present_trace;
    f->present_trace = nullptr;
    const int64_t start = trace ? trace->now_ns() : 0;
    optics_gfx_platform_mutex_lock(&s->device->queue_lock);
    const int64_t locked = trace ? trace->now_ns() : 0;
    VkResult vr = vkQueuePresentKHR(s->device->graphics_queue, &pi);
    const int64_t returned = trace ? trace->now_ns() : 0;
    optics_gfx_platform_mutex_unlock(&s->device->queue_lock);
    if (trace) {
        trace->queue_lock_ns = locked - start;
        trace->wsi_ns = returned - locked;
    }
    OPTICS_GFX_PROFILE_ZONE_END(z_vk_present);

    s->current_frame = (s->current_frame + 1u) % s->frames_in_flight;
    s->frame_active = false;
    f->state = OPTICS_GFX_FRAME_STATE_PRESENTED;
    (void)optics_gfx_observe_frame_drain_check(s->device);
    OPTICS_GFX_PROFILE_FRAME("gfx.present");
    OPTICS_GFX_PROFILE_ZONE_END(z_present);

    s->wsi_error = wsi_result(vr);
    if (s->wsi_error != OPTICS_GFX_OK) {
        OPTICS_GFX_FAIL_VK(s->wsi_error, "vkQueuePresentKHR failed", vr);
        return s->wsi_error;
    }
    s->presented_epoch = f->epoch;
    /* Android can report a transform change before the new extent, then
     * silently scale the old buffers on VK_SUCCESS. Check the actual WSI
     * geometry on each presented frame. No polling while the window sleeps.
     * A recurring SUBOPTIMAL alone never invalidates an unchanged chain. */
#ifndef __ANDROID__
    if (!s->acquire_suboptimal && vr != VK_SUBOPTIMAL_KHR)
        return OPTICS_GFX_OK;
#endif
    VkSurfaceCapabilitiesKHR caps;
    vr =
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR(s->device->physical_device, s->vk_surface, &caps);
    if (vr != VK_SUCCESS) {
        s->wsi_error = wsi_result(vr);
        OPTICS_GFX_FAIL_VK(s->wsi_error, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR failed", vr);
        return s->wsi_error;
    }
    if (wsi_geometry_changed(&caps, s->pre_transform, s->extent)) {
        s->wsi_error = OPTICS_GFX_ERROR_SURFACE_LOST;
        return s->wsi_error;
    }
    return OPTICS_GFX_OK;
}

void optics_gfx_frame_abandon(optics_gfx_frame *f) {
    if (!f || !f->surface || f->state != OPTICS_GFX_FRAME_STATE_SUBMITTED)
        return;
    f->present_trace = nullptr;
    optics_gfx_surface *s = f->surface;
    if (!s->offscreen)
        s->wsi_error = OPTICS_GFX_ERROR_SURFACE_LOST;
    s->frame_active = false;
    f->state = OPTICS_GFX_FRAME_STATE_PRESENTED;
}

/* ------------------------------------------------------------------ */
/*  Frame transient + timestamps (Stage 2b.2 / 2b.3)                  */
/* ------------------------------------------------------------------ */

optics_gfx_result
optics_gfx_frame_alloc_transient(optics_gfx_frame *f,
                                 const optics_gfx_frame_alloc_transient_opts *opts) {
    if (!f || !opts || !f->surface || !opts->out || f->state != OPTICS_GFX_FRAME_STATE_RECORDING)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    size_t bytes = opts->bytes;
    size_t alignment = opts->alignment;
    optics_gfx_transient *out = opts->out;
    *out = (optics_gfx_transient){};
    if (alignment == 0)
        alignment = 16; /* sensible default */
    if (alignment > 256 || (alignment & (alignment - 1)) != 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "transient alignment must be a power of two in [1, 256]");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }

    optics_gfx_transient_ring *r = &f->surface->transient;
    VkDeviceSize base = (VkDeviceSize)f->slot * r->per_frame_size;
    VkDeviceSize cur = r->cursor[f->slot];
    VkDeviceSize mask = (VkDeviceSize)alignment - 1;
    if (cur > r->per_frame_size || cur > UINT64_MAX - mask) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_RANGE, "transient ring cursor overflow");
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    }
    VkDeviceSize alg_rel = (cur + mask) & ~mask;
    if (alg_rel > r->per_frame_size || (VkDeviceSize)bytes > r->per_frame_size - alg_rel) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_RANGE, "transient ring exhausted for this frame");
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    }
    VkDeviceSize alg = base + alg_rel;
    VkDeviceSize end = alg_rel + (VkDeviceSize)bytes;
    r->cursor[f->slot] = end;

    *out = (optics_gfx_transient){
        .cpu = r->mapped + alg,
        .gpu_address = r->device_address + alg,
        .size = bytes,
        .alignment = alignment,
        .bindless_handle = r->bindless_handle,
        .offset = (uint32_t)alg,
    };
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_frame_materialize_image(optics_gfx_frame *f, optics_gfx_image *image) {
    if (!f || !image)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (!f->surface || f->state != OPTICS_GFX_FRAME_STATE_RECORDING) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "materialize requires a recording frame");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    /* Compute cannot be recorded inside a render pass, so the caller must be
     * at a boundary. Reporting it here keeps the failure at the call site
     * instead of surfacing as a Vulkan validation error later. */
    if (optics_gfx_frame_has_active_pass(f)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE,
                        "materialize requires a pass boundary; a canvas pass is active");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    /* Build the producers this image depends on, then execute them HERE, at
     * the caller's boundary. Executing now — rather than at some later
     * flush — is what guarantees the pixels exist before the dispatches the
     * caller is about to record: it is the caller who needs them. */
    if (optics_gfx_image_device(image) != f->surface->device)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    return optics_gfx_plan_materialize(&f->plan, image, optics_gfx_frame_vk_command_buffer(f));
}

optics_gfx_result optics_gfx_frame_plan_stats(const optics_gfx_frame *f,
                                              optics_gfx_frame_plan_counters *out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (!f || !f->surface || f->state != OPTICS_GFX_FRAME_STATE_RECORDING) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "plan stats require a recording frame");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    /* Pruned is derived, not accumulated: a pass that has not executed by the
     * time the caller asks is, by definition, one nothing has required. */
    out->registered = f->plan.pass_count;
    out->executed = f->plan.executed_total;
    out->pruned = f->plan.pass_count - f->plan.executed_total;
    out->fallbacks = f->plan.fallback_total;
    return OPTICS_GFX_OK;
}

uint32_t optics_gfx_frame_index(const optics_gfx_frame *f) {
    return f ? f->slot : 0;
}

uint32_t optics_gfx_frame_image_index(const optics_gfx_frame *f) {
    if (!f || !f->surface)
        return 0;
    return f->surface->current_image;
}

optics_gfx_frame_state optics_gfx_frame_get_state(const optics_gfx_frame *f) {
    return f ? f->state : OPTICS_GFX_FRAME_STATE_INVALID;
}

bool optics_gfx_frame_has_active_pass(const optics_gfx_frame *f) {
    return f ? (f->pass_active || f->canvas_pass_active) : false;
}

optics_gfx_device *optics_gfx_frame_device(const optics_gfx_frame *f) {
    return (f && f->surface) ? f->surface->device : nullptr;
}

void optics_gfx_frame_get_target_info(const optics_gfx_frame *f,
                                      optics_gfx_frame_target_info *out) {
    if (!out)
        return;
    *out = (optics_gfx_frame_target_info){};
    if (!f || !f->surface)
        return;
    const optics_gfx_surface *s = f->surface;
    out->width = s->extent.width;
    out->height = s->extent.height;
    out->format = optics_gfx_format_from_vk(s->format);
}
