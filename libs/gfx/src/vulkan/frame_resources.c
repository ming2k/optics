/* Keep every sampled resource alive through the slot fence. Imported images
 * additionally require explicit ownership transfers around queue submission. */
#include "frame_resources.h"
#include "image_internal.h"

#include <stdckdint.h>
#include <string.h>

void optics_gfx_foreign_images_clear(optics_gfx_surface *s, optics_gfx_per_frame *pf) {
    for (uint32_t i = 0; i < pf->foreign_image_count; ++i) {
        optics_gfx_frame_foreign_image *entry = &pf->foreign_images[i];
        if (entry->acquire_semaphore) {
#ifdef OPTICS_GFX_HAVE_DMABUF
            if (entry->acquire_wait_submitted)
                optics_gfx_dmabuf_acquire_semaphore_recycle(s->device, entry->acquire_semaphore);
            else
#endif
                optics_gfx_vk_semaphore_object_destroyed(s->device, entry->acquire_semaphore);
        }
        if (entry->release)
            entry->release(entry->resource);
    }
    pf->foreign_image_count = 0;
    if (!pf->foreign_images)
        pf->foreign_image_capacity = 0;
}

void optics_gfx_frame_foreign_images_destroy(optics_gfx_surface *s, optics_gfx_per_frame *pf) {
    optics_gfx_foreign_images_clear(s, pf);
    optics_gfx_internal_free(s->device, pf->foreign_images);
    optics_gfx_internal_free(s->device, pf->foreign_waits);
    pf->foreign_images = nullptr;
    pf->foreign_waits = nullptr;
    pf->foreign_image_capacity = 0;
}

static bool foreign_images_grow(optics_gfx_surface *s, optics_gfx_per_frame *pf) {
    uint32_t old_capacity = pf->foreign_image_capacity;
    uint32_t new_capacity = old_capacity ? old_capacity * 2u : 8u;
    size_t bytes = 0;
    size_t wait_bytes = 0;
    if (new_capacity < old_capacity ||
        ckd_mul(&bytes, (size_t)new_capacity, sizeof(*pf->foreign_images)) ||
        ckd_mul(&wait_bytes, (size_t)new_capacity + 1u, sizeof(*pf->foreign_waits))) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_RANGE, "too many foreign images in one frame");
        return false;
    }
    optics_gfx_frame_foreign_image *grown = optics_gfx_internal_alloc(s->device, bytes);
    if (!grown) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY,
                        "foreign image frame tracking allocation failed");
        return false;
    }
    VkSemaphoreSubmitInfo *grown_waits = optics_gfx_internal_alloc(s->device, wait_bytes);
    if (!grown_waits) {
        optics_gfx_internal_free(s->device, grown);
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY, "foreign image wait allocation failed");
        return false;
    }
    if (pf->foreign_images) {
        memcpy(grown, pf->foreign_images,
               (size_t)pf->foreign_image_count * sizeof(*pf->foreign_images));
        optics_gfx_internal_free(s->device, pf->foreign_images);
    }
    optics_gfx_internal_free(s->device, pf->foreign_waits);
    pf->foreign_images = grown;
    pf->foreign_waits = grown_waits;
    pf->foreign_image_capacity = new_capacity;
    return true;
}

static optics_gfx_frame_foreign_image *track_resource(optics_gfx_frame *f, void *resource,
                                                      optics_gfx_frame_resource_retain_fn retain,
                                                      optics_gfx_frame_resource_release_fn release,
                                                      optics_gfx_image *imported_image) {
    if (!f || !f->surface || f->state != OPTICS_GFX_FRAME_STATE_RECORDING || !resource || !retain ||
        !release)
        return nullptr;

    optics_gfx_surface *s = f->surface;
    optics_gfx_per_frame *pf = &s->frames[f->slot];
    for (uint32_t i = 0; i < pf->foreign_image_count; ++i) {
        if (pf->foreign_images[i].resource == resource)
            return &pf->foreign_images[i];
    }
    if (pf->foreign_image_count == pf->foreign_image_capacity && !foreign_images_grow(s, pf))
        return nullptr;

    optics_gfx_frame_foreign_image *entry = &pf->foreign_images[pf->foreign_image_count];
    *entry = (optics_gfx_frame_foreign_image){
        .imported_image = imported_image,
        .resource = retain(resource),
        .release = release,
        .acquired = imported_image && imported_image->foreign_owned,
        .acquire_semaphore = VK_NULL_HANDLE,
        .acquire_wait_submitted = false,
    };
    if (!entry->resource)
        return nullptr;

    ++pf->foreign_image_count;
    return entry;
}

static void *retain_image(void *object) {
    return optics_gfx_image_retain(object);
}

static void release_image(void *object) {
    optics_gfx_image_release(object);
}

optics_gfx_result optics_gfx_frame_track_image(optics_gfx_frame *f, optics_gfx_image *image) {
    if (!image || image->device != optics_gfx_frame_device(f))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (!track_resource(f, image, retain_image, release_image, image->imported ? image : nullptr))
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_frame_track_image_target(optics_gfx_frame *f,
                                                      optics_gfx_image *target) {
    if (!target || !target->render_target || target->device != optics_gfx_frame_device(f))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_frame_foreign_image *entry =
        track_resource(f, target, retain_image, release_image, nullptr);
    if (!entry)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    /* A later pass in the same frame may consume the first pass's result. */
    if (!entry->target_layout) {
        entry->target_layout = &target->current_layout;
        entry->initial_layout = target->current_layout;
    }
    return OPTICS_GFX_OK;
}

bool optics_gfx_frame_track_resource(optics_gfx_frame *frame, void *resource,
                                     optics_gfx_frame_resource_retain_fn retain,
                                     optics_gfx_frame_resource_release_fn release) {
    return track_resource(frame, resource, retain, release, nullptr) != nullptr;
}

bool optics_gfx_frame_set_foreign_image_acquire(optics_gfx_frame *f, void *resource,
                                                VkSemaphore semaphore) {
    if (!f || !f->surface || f->state != OPTICS_GFX_FRAME_STATE_RECORDING || !resource ||
        !semaphore)
        return false;

    optics_gfx_per_frame *pf = &f->surface->frames[f->slot];
    for (uint32_t i = 0; i < pf->foreign_image_count; ++i) {
        optics_gfx_frame_foreign_image *entry = &pf->foreign_images[i];
        if (entry->resource != resource)
            continue;
        if (entry->acquire_semaphore)
            return false;
        entry->acquire_semaphore = semaphore;
        entry->acquire_wait_submitted = false;
        return true;
    }
    return false;
}

uint32_t optics_gfx_foreign_images_build_waits(optics_gfx_per_frame *pf, uint32_t offset) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < pf->foreign_image_count; ++i) {
        VkSemaphore semaphore = pf->foreign_images[i].acquire_semaphore;
        if (!semaphore)
            continue;
        pf->foreign_waits[offset + count++] = (VkSemaphoreSubmitInfo){
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .semaphore = semaphore,
            .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        };
    }
    return count;
}

VkResult optics_gfx_foreign_images_record_acquire(optics_gfx_per_frame *pf, bool *out_recorded) {
    *out_recorded = false;
    for (uint32_t i = 0; i < pf->foreign_image_count; ++i) {
        if (pf->foreign_images[i].acquired) {
            *out_recorded = true;
            break;
        }
    }
    if (!*out_recorded)
        return VK_SUCCESS;

    VkCommandBufferBeginInfo begin = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    VkResult vr = vkBeginCommandBuffer(pf->foreign_acquire_cmd, &begin);
    if (vr != VK_SUCCESS)
        return vr;

    for (uint32_t i = 0; i < pf->foreign_image_count; ++i) {
        const optics_gfx_frame_foreign_image *entry = &pf->foreign_images[i];
        if (!entry->acquired)
            continue;
        optics_gfx_vk_foreign_transfer(pf->foreign_acquire_cmd, entry->imported_image, true);
    }
    return vkEndCommandBuffer(pf->foreign_acquire_cmd);
}

void optics_gfx_foreign_images_record_release(optics_gfx_per_frame *pf) {
    for (uint32_t i = 0; i < pf->foreign_image_count; ++i) {
        const optics_gfx_frame_foreign_image *entry = &pf->foreign_images[i];
        if (entry->imported_image)
            optics_gfx_vk_foreign_transfer(pf->cmd, entry->imported_image, false);
    }
}

void optics_gfx_foreign_images_submit_succeeded(optics_gfx_per_frame *pf) {
    for (uint32_t i = 0; i < pf->foreign_image_count; ++i) {
        if (pf->foreign_images[i].acquire_semaphore)
            pf->foreign_images[i].acquire_wait_submitted = true;
        if (pf->foreign_images[i].imported_image)
            pf->foreign_images[i].imported_image->foreign_owned = true;
    }
}
