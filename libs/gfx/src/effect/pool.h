#ifndef OPTICS_GFX_EFFECT_POOL_H
#define OPTICS_GFX_EFFECT_POOL_H

#include <optics/gfx/core.h>

/* Access is serialized by the device's effect-state lock. Intermediate and
 * output images have independent budgets and share a reset epoch. */
typedef struct effect_image_pool {
    struct effect_slot *head;
    uint64_t bytes;
    uint64_t serial;
    uint32_t count;
} effect_image_pool;

typedef struct effect_pools {
    effect_image_pool scratch;
    effect_image_pool outputs;
} effect_pools;

typedef struct effect_request {
    uint32_t width, height;
    optics_gfx_format format;
    bool needs_pong;
} effect_request;

typedef struct effect_images {
    optics_gfx_image *ping, *pong, *output;
} effect_images;

[[nodiscard]] optics_gfx_result effect_pools_acquire(optics_gfx_device *device, effect_pools *pools,
                                                     const effect_request *request,
                                                     effect_images *images);
void effect_pools_reset(effect_pools *pools);
void effect_pools_destroy(optics_gfx_device *device, effect_pools *pools);

#endif
