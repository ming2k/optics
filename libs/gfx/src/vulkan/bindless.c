#include "device.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/*  Bindless descriptor heap                                          */
/*                                                                    */
/*  Single VkDescriptorSet at slot 0 with four bindings:              */
/*    0  SAMPLED_IMAGE   (default 16 384 slots, capped by device)     */
/*    1  STORAGE_IMAGE   (default  4 096)                             */
/*    2  SAMPLER         (default    256)                             */
/*    3  STORAGE_BUFFER  (default  4 096)                             */
/*  All bindings carry UPDATE_AFTER_BIND + PARTIALLY_BOUND +          */
/*  VARIABLE_DESCRIPTOR_COUNT, so registration after draw recording   */
/*  is legal and unused slots cost nothing.                           */
/*                                                                    */
/*  Slot allocator: per-binding free-list stack populated with        */
/*  0..capacity-1 at init. Registration pops; release pushes.         */
/* ------------------------------------------------------------------ */

static inline bool slot_is_live(const optics_gfx_bindless_pool *p, uint32_t slot) {
    return (p->allocated[slot >> 6] >> (slot & 63u)) & 1u;
}

static inline void slot_mark(optics_gfx_bindless_pool *p, uint32_t slot, bool live) {
    uint64_t mask = 1ull << (slot & 63u);
    if (live) {
        p->allocated[slot >> 6] |= mask;
        p->live++;
    } else {
        p->allocated[slot >> 6] &= ~mask;
        p->live--;
    }
}

static uint32_t slot_alloc(optics_gfx_bindless_pool *p) {
    if (p->free_top == 0)
        return OPTICS_GFX_BINDLESS_INVALID;
    uint32_t slot = p->free_stack[--p->free_top];
    /* An allocated bit can only be set here, and slot_free clears it, so a
     * set bit means internal corruption of the free stack itself (not a
     * caller double release). Refuse rather than hand out an alias. */
    if (slot_is_live(p, slot))
        return OPTICS_GFX_BINDLESS_INVALID;
    slot_mark(p, slot, true);
    return slot;
}

typedef enum slot_action : uint8_t {
    SLOT_RELEASE,
    SLOT_RETIRE,
    SLOT_RECLAIM,
} slot_action;

/* Returns false when `slot` was not live, i.e. the caller released a handle
 * twice or released a handle it never owned. The free stack is left
 * untouched: pushing a live-but-already-free slot is what silently aliased
 * two resources (ADR-0131). */
static bool slot_free(optics_gfx_bindless_pool *p, uint32_t slot, slot_action action) {
    if (slot >= p->capacity)
        return false;
    if (!slot_is_live(p, slot))
        return false;
    if (p->free_top >= p->capacity)
        return false;
    uint64_t mask = 1ull << (slot & 63u);
    uint64_t *word = &p->retiring[slot >> 6];
    if ((*word & mask) && action != SLOT_RECLAIM)
        return false;
    if (action == SLOT_RETIRE) {
        *word |= mask;
        return true;
    }
    *word &= ~mask;
    slot_mark(p, slot, false);
    p->free_stack[p->free_top++] = slot;
    return true;
}

static optics_gfx_result init_pool(optics_gfx_bindless_pool *p, uint32_t capacity) {
    p->capacity = capacity;
    p->free_stack = calloc(capacity, sizeof(uint32_t));
    if (!p->free_stack)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    /* Both bitmaps share an allocation. Retiring slots stay live and
     * counted until the queue returns them to the free stack. */
    size_t words = (size_t)(capacity + 63u) / 64u;
    p->allocated = calloc(2 * words, sizeof(uint64_t));
    if (!p->allocated) {
        free(p->free_stack);
        p->free_stack = nullptr;
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    p->retiring = p->allocated + words;
    /* Push 0..capacity-1 so slot 0 is allocated first. */
    for (uint32_t i = 0; i < capacity; ++i)
        p->free_stack[capacity - 1 - i] = i;
    p->free_top = capacity;
    p->live = 0;
    return OPTICS_GFX_OK;
}

static uint32_t cap_for_binding(optics_gfx_device *d, uint32_t binding, uint32_t want) {
    const VkPhysicalDeviceDescriptorIndexingProperties *di = &d->descriptor_indexing_props;
    uint32_t hw = 0;
    switch ((optics_gfx_bindless_binding)binding) {
    case OPTICS_GFX_BINDLESS_BINDING_SAMPLED_IMAGE:
        hw = di->maxPerStageDescriptorUpdateAfterBindSampledImages;
        break;
    case OPTICS_GFX_BINDLESS_BINDING_STORAGE_IMAGE:
        hw = di->maxPerStageDescriptorUpdateAfterBindStorageImages;
        break;
    case OPTICS_GFX_BINDLESS_BINDING_SAMPLER:
        hw = di->maxPerStageDescriptorUpdateAfterBindSamplers;
        break;
    case OPTICS_GFX_BINDLESS_BINDING_STORAGE_BUFFER:
        hw = di->maxPerStageDescriptorUpdateAfterBindStorageBuffers;
        break;
    case OPTICS_GFX_BINDLESS_BINDING_COUNT:
    case OPTICS_GFX_BINDLESS_BINDING_NONE:
        break;
    }
    if (hw == 0)
        hw = want;
    return want < hw ? want : hw;
}

/* Handle layout: top 4 bits = binding index (0..15), low 28 bits = slot index.
 * The packing is public ABI (<optics/gfx/vulkan.h>, ADR-0182); these three
 * functions are the single implementation the public accessors delegate to,
 * so the host half of the contract cannot drift from the shader half. */
static optics_gfx_bindless_handle pack_handle(uint32_t binding, uint32_t slot) {
    return optics_gfx_bindless_handle_pack((optics_gfx_bindless_binding)binding, slot);
}
static uint32_t handle_binding(optics_gfx_bindless_handle h) {
    return (uint32_t)optics_gfx_bindless_handle_binding(h);
}
static uint32_t handle_slot(optics_gfx_bindless_handle h) {
    return optics_gfx_bindless_handle_slot(h);
}

optics_gfx_result optics_gfx_bindless_heap_init(optics_gfx_device *d) {
    optics_gfx_bindless_heap *h = &d->bindless;

    const uint32_t defaults[OPTICS_GFX_BINDLESS_BINDINGS] = {
        [OPTICS_GFX_BINDLESS_BINDING_SAMPLED_IMAGE] = 16384,
        [OPTICS_GFX_BINDLESS_BINDING_STORAGE_IMAGE] = 4096,
        [OPTICS_GFX_BINDLESS_BINDING_SAMPLER] = 256,
        [OPTICS_GFX_BINDLESS_BINDING_STORAGE_BUFFER] = 4096,
    };
    uint32_t caps[OPTICS_GFX_BINDLESS_BINDINGS];
    for (uint32_t i = 0; i < OPTICS_GFX_BINDLESS_BINDINGS; ++i)
        caps[i] = cap_for_binding(d, i, defaults[i]);

    VkDescriptorType types[OPTICS_GFX_BINDLESS_BINDINGS] = {
        [OPTICS_GFX_BINDLESS_BINDING_SAMPLED_IMAGE] = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        [OPTICS_GFX_BINDLESS_BINDING_STORAGE_IMAGE] = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
        [OPTICS_GFX_BINDLESS_BINDING_SAMPLER] = VK_DESCRIPTOR_TYPE_SAMPLER,
        [OPTICS_GFX_BINDLESS_BINDING_STORAGE_BUFFER] = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
    };

    VkDescriptorSetLayoutBinding bindings[OPTICS_GFX_BINDLESS_BINDINGS];
    VkDescriptorBindingFlags flags[OPTICS_GFX_BINDLESS_BINDINGS];
    VkDescriptorPoolSize pool_sz[OPTICS_GFX_BINDLESS_BINDINGS];
    for (uint32_t i = 0; i < OPTICS_GFX_BINDLESS_BINDINGS; ++i) {
        bindings[i] = (VkDescriptorSetLayoutBinding){
            .binding = i,
            .descriptorType = types[i],
            .descriptorCount = caps[i],
            .stageFlags = VK_SHADER_STAGE_ALL,
        };
        flags[i] = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT |
                   VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
                   VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT;
        pool_sz[i] = (VkDescriptorPoolSize){.type = types[i], .descriptorCount = caps[i]};
    }
    /* Only the last binding may carry VARIABLE_DESCRIPTOR_COUNT;
     * leaving it off all bindings still works — the set has fixed
     * capacity that we allocate from. */

    VkDescriptorSetLayoutBindingFlagsCreateInfo flags_ci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO,
        .bindingCount = OPTICS_GFX_BINDLESS_BINDINGS,
        .pBindingFlags = flags,
    };
    VkDescriptorSetLayoutCreateInfo dsli = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .pNext = &flags_ci,
        .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT,
        .bindingCount = OPTICS_GFX_BINDLESS_BINDINGS,
        .pBindings = bindings,
    };
    VkResult vr = vkCreateDescriptorSetLayout(d->device, &dsli, nullptr, &h->layout);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "bindless DescriptorSetLayout failed",
                           vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }

    VkDescriptorPoolCreateInfo dpci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT,
        .maxSets = 1,
        .poolSizeCount = OPTICS_GFX_BINDLESS_BINDINGS,
        .pPoolSizes = pool_sz,
    };
    vr = vkCreateDescriptorPool(d->device, &dpci, nullptr, &h->pool);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "bindless DescriptorPool failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }

    VkDescriptorSetAllocateInfo dsai = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = h->pool,
        .descriptorSetCount = 1,
        .pSetLayouts = &h->layout,
    };
    vr = vkAllocateDescriptorSets(d->device, &dsai, &h->set);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                           "bindless AllocateDescriptorSets failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }

    for (uint32_t i = 0; i < OPTICS_GFX_BINDLESS_BINDINGS; ++i) {
        optics_gfx_result r = init_pool(&h->pools[i], caps[i]);
        if (r != OPTICS_GFX_OK)
            return r;
    }
    optics_gfx_platform_mutex_init(&h->lock);
    h->lock_initialized = true;
    return OPTICS_GFX_OK;
}

void optics_gfx_bindless_heap_destroy(optics_gfx_device *d) {
    optics_gfx_bindless_heap *h = &d->bindless;
    if (!d->device)
        return;
    if (h->lock_initialized)
        optics_gfx_platform_mutex_destroy(&h->lock);
    if (h->pool)
        vkDestroyDescriptorPool(d->device, h->pool, nullptr);
    if (h->layout)
        vkDestroyDescriptorSetLayout(d->device, h->layout, nullptr);
    for (uint32_t i = 0; i < OPTICS_GFX_BINDLESS_BINDINGS; ++i) {
        free(h->pools[i].free_stack);
        free(h->pools[i].allocated);
    }
    memset(h, 0, sizeof(*h));
}

/* Allocate a slot in `binding`'s pool and write one descriptor into it.
 * `image_info` and `buffer_info` are mutually exclusive; the caller passes
 * whichever matches the binding. */
static optics_gfx_result bindless_write(optics_gfx_device *d, optics_gfx_bindless_binding binding,
                                        VkDescriptorType dtype,
                                        const VkDescriptorImageInfo *image_info,
                                        const VkDescriptorBufferInfo *buffer_info,
                                        optics_gfx_bindless_handle *out) {
    if (!d || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if ((uint32_t)binding >= OPTICS_GFX_BINDLESS_BINDING_COUNT) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "bindless register: unknown binding");
        *out = OPTICS_GFX_BINDLESS_INVALID;
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    optics_gfx_platform_mutex_lock(&d->bindless.lock);

    optics_gfx_bindless_pool *p = &d->bindless.pools[binding];
    uint32_t slot = slot_alloc(p);
    if (slot == OPTICS_GFX_BINDLESS_INVALID) {
        optics_gfx_platform_mutex_unlock(&d->bindless.lock);
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY, "bindless heap binding exhausted");
        *out = OPTICS_GFX_BINDLESS_INVALID;
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }

    VkWriteDescriptorSet w = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = d->bindless.set,
        .dstBinding = (uint32_t)binding,
        .dstArrayElement = slot,
        .descriptorCount = 1,
        .descriptorType = dtype,
        .pImageInfo = image_info,
        .pBufferInfo = buffer_info,
    };
    /* Vulkan requires external synchronisation on writes to a single
     * descriptor set; the same lock covers our slot allocator and
     * the descriptor write. */
    vkUpdateDescriptorSets(d->device, 1, &w, 0, nullptr);
    optics_gfx_platform_mutex_unlock(&d->bindless.lock);
    *out = pack_handle((uint32_t)binding, slot);
    OPTICS_GFX_OBSERVE_ACQUIRE(d, OPTICS_GFX_SCOPE_DEVICE, OPTICS_GFX_LIFETIME_CONTEXT, "bindless",
                               "gfx/core", 0, OPTICS_GFX_SITE_BINDLESS);
    return OPTICS_GFX_OK;
}

static optics_gfx_result write_image(optics_gfx_device *d, optics_gfx_bindless_binding binding,
                                     VkImageView view, VkImageLayout layout, VkSampler sampler,
                                     optics_gfx_bindless_handle *out) {
    if (!d || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    /* Writing a null handle into a descriptor is undefined behavior
     * per spec (VUID-VkWriteDescriptorSet-descriptorType-00325/-00326)
     * — ANV happens to tolerate it; lavapipe crashes. Reject it here
     * so the error is defined and driver-independent. */
    if (binding == OPTICS_GFX_BINDLESS_BINDING_SAMPLER ? sampler == VK_NULL_HANDLE
                                                       : view == VK_NULL_HANDLE) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "bindless register: null handle");
        *out = OPTICS_GFX_BINDLESS_INVALID;
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    VkDescriptorImageInfo dii = {.imageView = view, .imageLayout = layout, .sampler = sampler};
    VkDescriptorType dtype =
        (binding == OPTICS_GFX_BINDLESS_BINDING_SAMPLED_IMAGE)   ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
        : (binding == OPTICS_GFX_BINDLESS_BINDING_STORAGE_IMAGE) ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                                 : VK_DESCRIPTOR_TYPE_SAMPLER;
    return bindless_write(d, binding, dtype, &dii, nullptr, out);
}

optics_gfx_result optics_gfx_bindless_register_image(optics_gfx_device *d, VkImageView view,
                                                     VkImageLayout layout,
                                                     optics_gfx_bindless_handle *out) {
    return write_image(d, OPTICS_GFX_BINDLESS_BINDING_SAMPLED_IMAGE, view, layout, VK_NULL_HANDLE,
                       out);
}

optics_gfx_result optics_gfx_bindless_register_storage_image(optics_gfx_device *d, VkImageView view,
                                                             VkImageLayout layout,
                                                             optics_gfx_bindless_handle *out) {
    return write_image(d, OPTICS_GFX_BINDLESS_BINDING_STORAGE_IMAGE, view, layout, VK_NULL_HANDLE,
                       out);
}

optics_gfx_result optics_gfx_bindless_register_sampler(optics_gfx_device *d, VkSampler sampler,
                                                       optics_gfx_bindless_handle *out) {
    return write_image(d, OPTICS_GFX_BINDLESS_BINDING_SAMPLER, VK_NULL_HANDLE,
                       VK_IMAGE_LAYOUT_UNDEFINED, sampler, out);
}

optics_gfx_result optics_gfx_vk_bindless_register_raw_buffer(optics_gfx_device *d, VkBuffer buffer,
                                                             VkDeviceSize offset,
                                                             VkDeviceSize range,
                                                             optics_gfx_bindless_handle *out) {
    if (!d || buffer == VK_NULL_HANDLE || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = OPTICS_GFX_BINDLESS_INVALID;
    const VkPhysicalDeviceLimits *limits = &d->props.limits;
    if (!range || range > limits->maxStorageBufferRange ||
        offset % limits->minStorageBufferOffsetAlignment != 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_RANGE,
                        "storage buffer window violates device alignment or range limits");
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    }
    VkDescriptorBufferInfo dbi = {
        .buffer = buffer,
        .offset = offset,
        .range = range,
    };
    return bindless_write(d, OPTICS_GFX_BINDLESS_BINDING_STORAGE_BUFFER,
                          VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &dbi, out);
}

static void bindless_drop(optics_gfx_device *d, optics_gfx_bindless_handle h, slot_action action) {
    if (!d || h == OPTICS_GFX_BINDLESS_INVALID)
        return;
    uint32_t binding = handle_binding(h);
    uint32_t slot = handle_slot(h);
    if (binding >= OPTICS_GFX_BINDLESS_BINDINGS) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "bindless release: handle names no binding");
        return;
    }
    optics_gfx_platform_mutex_lock(&d->bindless.lock);
    bool released = slot_free(&d->bindless.pools[binding], slot, action);
    optics_gfx_platform_mutex_unlock(&d->bindless.lock);

    /* ADR-0131: a duplicated release used to push the slot a second time,
     * after which two registrations popped the same index and one resource
     * was silently re-pointed at the other. Refuse it loudly instead. */
    if (!released) {
        if (d->log) {
            char buf[160];
            snprintf(buf, sizeof(buf),
                     "bindless release refused: binding=%u slot=%u was not live "
                     "(double release or foreign handle)",
                     binding, slot);
            d->log(OPTICS_GFX_LOG_ERROR, "gfx", 0, "%s", buf, d->log_user);
        }
        return;
    }
    if (action == SLOT_RETIRE) {
        /* The sampler retirement path also accepts a standalone slot. */
        optics_gfx_device_retire_sampler(d, VK_NULL_HANDLE, h);
        return;
    }
    OPTICS_GFX_OBSERVE_RELEASE(d, OPTICS_GFX_SCOPE_DEVICE, "bindless", "gfx/core", 0);
    /* Note: the descriptor write is not cleared. PARTIALLY_BOUND +
     * UPDATE_UNUSED_WHILE_PENDING means the stale descriptor is
     * harmless as long as nothing indexes the freed slot. Callers
     * are responsible for not using a released handle in a shader. */
}

void optics_gfx_bindless_release(optics_gfx_device *d, optics_gfx_bindless_handle h) {
    bindless_drop(d, h, SLOT_RELEASE);
}

void optics_gfx_bindless_retire(optics_gfx_device *d, optics_gfx_bindless_handle h) {
    bindless_drop(d, h, SLOT_RETIRE);
}

void optics_gfx_vk_bindless_reclaim(optics_gfx_device *d, optics_gfx_bindless_handle h) {
    bindless_drop(d, h, SLOT_RECLAIM);
}

VkDescriptorSet optics_gfx_device_bindless_set(optics_gfx_device *d) {
    return d ? d->bindless.set : VK_NULL_HANDLE;
}
VkDescriptorSetLayout optics_gfx_device_bindless_layout(optics_gfx_device *d) {
    return d ? d->bindless.layout : VK_NULL_HANDLE;
}

optics_gfx_bindless_handle optics_gfx_device_default_sampler_handle(optics_gfx_device *d) {
    if (!d)
        return OPTICS_GFX_BINDLESS_INVALID;
    /* Fast path: the handle is immutable once published (the single writer
     * below never changes it afterwards — teardown destroys the device).
     * Every glyph run and image draw lands here, so an uncontended atomic
     * load replaces the bindless lock round-trip that used to dominate
     * text-heavy frames. */
    optics_gfx_bindless_handle published =
        atomic_load_explicit(&d->default_sampler_handle, memory_order_acquire);
    if (published != OPTICS_GFX_BINDLESS_INVALID)
        return published;
    optics_gfx_platform_mutex_lock(&d->bindless.lock);
    if (d->default_sampler != VK_NULL_HANDLE) {
        optics_gfx_bindless_handle h =
            atomic_load_explicit(&d->default_sampler_handle, memory_order_relaxed);
        optics_gfx_platform_mutex_unlock(&d->bindless.lock);
        return h;
    }
    optics_gfx_platform_mutex_unlock(&d->bindless.lock);

    /* Build outside the lock to avoid blocking other allocations. */
    VkSamplerCreateInfo sci = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter = VK_FILTER_LINEAR,
        .minFilter = VK_FILTER_LINEAR,
        .mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR,
        .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .maxLod = VK_LOD_CLAMP_NONE,
    };
    VkSampler s = VK_NULL_HANDLE;
    if (vkCreateSampler(d->device, &sci, nullptr, &s) != VK_SUCCESS) {
        return OPTICS_GFX_BINDLESS_INVALID;
    }
    optics_gfx_bindless_handle h = OPTICS_GFX_BINDLESS_INVALID;
    if (optics_gfx_bindless_register_sampler(d, s, &h) != OPTICS_GFX_OK) {
        vkDestroySampler(d->device, s, nullptr);
        return OPTICS_GFX_BINDLESS_INVALID;
    }

    optics_gfx_platform_mutex_lock(&d->bindless.lock);
    if (d->default_sampler != VK_NULL_HANDLE) {
        /* Lost the race; another thread already built one. */
        optics_gfx_platform_mutex_unlock(&d->bindless.lock);
        optics_gfx_bindless_release(d, h);
        vkDestroySampler(d->device, s, nullptr);
        optics_gfx_platform_mutex_lock(&d->bindless.lock);
        h = atomic_load_explicit(&d->default_sampler_handle, memory_order_relaxed);
        optics_gfx_platform_mutex_unlock(&d->bindless.lock);
        return h;
    }
    d->default_sampler = s;
    /* Publish after `default_sampler` and the heap registration are both
     * visible; readers on the fast path acquire-sync against this store. */
    atomic_store_explicit(&d->default_sampler_handle, h, memory_order_release);
    optics_gfx_platform_mutex_unlock(&d->bindless.lock);
    return h;
}
