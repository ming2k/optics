/* Transient image leases for one-shot effects (ADR-0205). */
#include "pool.h"
#include "../vulkan/image_internal.h"

/* Two full-size intermediates must fit even when a single 16F image
 * exceeds the normal byte budget. Only unleased slots can be evicted. */
#define EFFECT_POOL_BUDGET_BYTES (32ull * 1024ull * 1024ull)
#define EFFECT_POOL_MIN_ENTRIES 2u

typedef struct effect_slot {
    optics_gfx_image *image;
    struct effect_slot *next;
    uint64_t last_used;
    bool leased;
} effect_slot;

static uint64_t image_bytes(uint32_t width, uint32_t height, optics_gfx_format format) {
    return (uint64_t)width * height * (format == OPTICS_GFX_FORMAT_RGBA16_SFLOAT ? 8u : 4u);
}

static void drop_slot(optics_gfx_device *device, effect_image_pool *pool, effect_slot **link) {
    effect_slot *slot = *link;
    optics_gfx_image *image = slot->image;
    *link = slot->next;
    pool->bytes -= image_bytes(image->width, image->height, image->format);
    pool->count--;
    optics_gfx_image_release(image);
    optics_gfx_internal_free(device, slot);
}

static bool make_room(optics_gfx_device *device, effect_image_pool *pool, uint64_t incoming) {
    while (pool->count >= EFFECT_POOL_MIN_ENTRIES &&
           (pool->bytes > EFFECT_POOL_BUDGET_BYTES ||
            incoming > EFFECT_POOL_BUDGET_BYTES - pool->bytes)) {
        effect_slot **victim = nullptr;
        for (effect_slot **link = &pool->head; *link; link = &(*link)->next) {
            if (!(*link)->leased && (!victim || (*link)->last_used < (*victim)->last_used))
                victim = link;
        }
        if (!victim)
            return false;
        drop_slot(device, pool, victim);
    }
    return true;
}

static optics_gfx_result lease(optics_gfx_device *device, effect_image_pool *pool,
                               const effect_request *request, effect_slot **out) {
    const uint32_t w = request->width, h = request->height;
    const optics_gfx_format format = request->format;
    for (effect_slot *slot = pool->head; slot; slot = slot->next) {
        const optics_gfx_image *image = slot->image;
        if (!slot->leased && image->width == w && image->height == h && image->format == format) {
            slot->leased = true;
            slot->last_used = ++pool->serial;
            *out = slot;
            return OPTICS_GFX_OK;
        }
    }

    const uint64_t bytes = image_bytes(w, h, format);
    if (!make_room(device, pool, bytes)) {
        OPTICS_GFX_FAILF(OPTICS_GFX_ERROR_OUT_OF_MEMORY,
                         "effect pool at its %llu MiB budget: %u entries / %llu MiB resident, "
                         "requesting %ux%u (%llu MiB), all entries leased",
                         (unsigned long long)(EFFECT_POOL_BUDGET_BYTES >> 20), pool->count,
                         (unsigned long long)(pool->bytes >> 20), w, h,
                         (unsigned long long)(bytes >> 20));
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }

    optics_gfx_image *image = nullptr;
    optics_gfx_result result = optics_gfx_image_create(
        device,
        &(optics_gfx_image_desc){.type = OPTICS_GFX_TYPE_IMAGE_DESC,
                                 .width = w,
                                 .height = h,
                                 .format = format,
                                 .usage = OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE},
        &image);
    if (result != OPTICS_GFX_OK)
        return result;
    /* Pool transients live inside device->effect_state and are released during
     * optics_gfx_device_release; break the refcount cycle explicitly (ADR-0242). */
    optics_gfx_image_make_device_weak(image);
    effect_slot *slot = optics_gfx_internal_alloc(device, sizeof *slot);
    if (!slot) {
        optics_gfx_image_release(image);
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    *slot = (effect_slot){
        .image = image, .next = pool->head, .last_used = ++pool->serial, .leased = true};
    pool->head = slot;
    pool->count++;
    pool->bytes += bytes;
    *out = slot;
    return OPTICS_GFX_OK;
}

optics_gfx_result effect_pools_acquire(optics_gfx_device *device, effect_pools *pools,
                                       const effect_request *request, effect_images *images) {
    effect_slot *ping = nullptr, *pong = nullptr, *output = nullptr;
    optics_gfx_result result = lease(device, &pools->scratch, request, &ping);
    if (result != OPTICS_GFX_OK)
        return result;
    if (request->needs_pong)
        result = lease(device, &pools->scratch, request, &pong);
    if (result == OPTICS_GFX_OK)
        result = lease(device, &pools->outputs, request, &output);
    if (result != OPTICS_GFX_OK) {
        /* Leave leases held by earlier dispatches in this epoch untouched. */
        ping->leased = false;
        if (pong)
            pong->leased = false;
        return result;
    }
    *images = (effect_images){
        .ping = ping->image, .pong = pong ? pong->image : nullptr, .output = output->image};
    return OPTICS_GFX_OK;
}

void effect_pools_reset(effect_pools *pools) {
    for (effect_slot *slot = pools->outputs.head; slot; slot = slot->next)
        slot->leased = false;
    for (effect_slot *slot = pools->scratch.head; slot; slot = slot->next)
        slot->leased = false;
}

void effect_pools_destroy(optics_gfx_device *device, effect_pools *pools) {
    while (pools->outputs.head)
        drop_slot(device, &pools->outputs, &pools->outputs.head);
    while (pools->scratch.head)
        drop_slot(device, &pools->scratch, &pools->scratch.head);
}
