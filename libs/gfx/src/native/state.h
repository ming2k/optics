/* Internal storage shared by non-Vulkan drivers. */
#pragma once
#include "../core/damage_history.h"
#include "../core/damage_rect.h"
#include "../core/internal.h"
#include "../core/observe_internal.h"
#include "../core/render_plan.h"
#include "driver.h"
#include <optics/gfx/profile.h>
#include <stdlib.h>
#include <string.h>

struct optics_gfx_device {
    atomic_uint refs;
    optics_gfx_observe_state observe;
    optics_gfx_allocator allocator;
    optics_gfx_log_fn log;
    void *log_user;
    native_device *gpu;
    atomic_uint next_image;
    optics_gfx_platform_mutex lock;
};

struct optics_gfx_target {
    atomic_uint ref_count;
    uint32_t width, height, usage;
    uint8_t *cpu_buffer;
    size_t cpu_stride;
    bool is_cpu, owns_cpu_buffer, in_use;
};

struct optics_gfx_sampler {
    atomic_uint refs;
    optics_gfx_device *device;
    optics_gfx_bindless_handle handle;
};

struct optics_gfx_image {
    atomic_uint refs;
    optics_gfx_device *device;
    optics_gfx_bindless_handle bindless;
    uint32_t width, height, bpp;
    optics_gfx_format format;
    optics_gfx_mat3 to_srgb;
    bool immutable, append_only;
    optics_gfx_image *atlas;
    uint8_t pixels[];
};

typedef struct native_ref {
    void *object;
    void (*release)(void *);
    uint32_t image, offset;
} native_ref;
struct optics_gfx_frame {
    optics_gfx_surface *surface;
    optics_gfx_frame_state state;
    optics_gfx_render_plan render_plan;
    optics_gfx_frame_damage_set damage, repaint;
    bool damage_full, repaint_full;
    bool pass;
    optics_gfx_result error;
    native_ref *refs;
    size_t count, capacity;
    optics_gfx_readback_region region;
    optics_gfx_present_trace *trace;
};

struct optics_gfx_readback {
    optics_gfx_device *device;
    optics_gfx_readback_region region;
    size_t capacity;
    uint8_t pixels[];
};
struct optics_gfx_surface {
    atomic_uint refs;
    optics_gfx_device *device;
    native_surface *gpu;
    optics_gfx_surface_info info;
    bool offscreen, require_readback;
    optics_gfx_readback *capture;
    optics_gfx_buffer *transient;
    size_t cursor;
    optics_gfx_frame frame;
    optics_gfx_damage_history damage_history;
    uint64_t presented_epoch;
    bool initialized, ready;
    uint32_t *words;
    uint32_t used, capacity;
};

bool optics_gfx_frame_track_resource(optics_gfx_frame *, void *, void *(*)(void *),
                                     void (*)(void *));
optics_gfx_result native_stream_begin(optics_gfx_surface *, uint32_t extra_words, uint32_t **extra);
optics_gfx_device *optics_gfx_sampler_owner(const optics_gfx_sampler *);
static inline const void *optics_gfx_image_plan_handle(const optics_gfx_image *im) {
    return im;
}
static inline optics_gfx_result
optics_gfx_render_plan_validate_reported(const optics_gfx_render_plan *p) {
    return optics_gfx_render_plan_validate(p);
}
