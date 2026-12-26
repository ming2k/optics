#include "backend.h"
#include <stdlib.h>
#include <string.h>

void *optics_gfx_internal_alloc(optics_gfx_device *d, size_t bytes) {
    void *p;
    if (d && d->allocator.alloc) {
        p = d->allocator.alloc(bytes, d->allocator.user);
        if (p)
            memset(p, 0, bytes);
    } else {
        p = calloc(1, bytes);
    }
    /* The single host-side chokepoint (ADR-0129). Counting here rather than
     * at each resource constructor is what makes coverage total: a new
     * resource type cannot be added without crossing this line.
     *
     * Bytes are deliberately not tracked for this kind: free() does not
     * receive a size, so a byte counter here would drift monotonically and
     * manufacture a fake leak. Byte-domain accounting lives on
     * VkDeviceMemory, which does know its size at both ends. */
    if (p)
        OPTICS_GFX_OBSERVE_ACQUIRE(d, OPTICS_GFX_SCOPE_DEVICE, OPTICS_GFX_LIFETIME_CONTEXT, "host",
                                   "gfx/core", 0, OPTICS_GFX_SITE_HOST_ALLOC);
    return p;
}

void optics_gfx_internal_free(optics_gfx_device *d, void *ptr) {
    if (!ptr)
        return;
    OPTICS_GFX_OBSERVE_RELEASE(d, OPTICS_GFX_SCOPE_DEVICE, "host", "gfx/core", 0);
    if (d && d->allocator.free)
        d->allocator.free(ptr, d->allocator.user);
    else
        free(ptr);
}

/* Device-owned host allocation (ADR-0135).
 *
 * The ownership pair is what makes adoption safe: a peer library routing its
 * memory through here is attributed to itself rather than to gfx. Counting
 * still happens at one chokepoint, but with the caller's (owner, kind, scope)
 * instead of a hardcoded gfx pair.
 *
 * optics_gfx_internal_alloc stays the funnel for gfx's own objects and keeps
 * reporting owner="gfx/core"; this function deliberately does not use it,
 * because that would re-attribute the caller's memory to gfx. */
optics_gfx_result optics_gfx_device_alloc(optics_gfx_device *d,
                                          const optics_gfx_device_alloc_opts *opts, void **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!opts || opts->type != OPTICS_GFX_TYPE_DEVICE_ALLOC_OPTS) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "optics_gfx_device_alloc_opts.type mismatch");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    /* Required, not defaulted: an allocation with no owner is exactly the
     * unattributable row this ADR exists to remove. */
    if (!opts->owner || !opts->kind) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "optics_gfx_device_alloc requires owner and kind");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if ((uint32_t)opts->scope >= (uint32_t)OPTICS_GFX_SCOPE_COUNT) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "optics_gfx_device_alloc: bad scope");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (opts->bytes == 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "optics_gfx_device_alloc: zero bytes");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }

    void *p;
    if (d && d->allocator.alloc) {
        p = d->allocator.alloc(opts->bytes, d->allocator.user);
        if (p)
            memset(p, 0, opts->bytes); /* contract: returned memory is zeroed */
    } else {
        p = calloc(1, opts->bytes);
    }
    if (!p) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY, "host allocation failed");
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    OPTICS_GFX_OBSERVE_ACQUIRE(d, opts->scope, OPTICS_GFX_LIFETIME_CONTEXT, opts->kind, opts->owner,
                               0, OPTICS_GFX_SITE_NONE);
    *out = p;
    return OPTICS_GFX_OK;
}

void optics_gfx_device_free(optics_gfx_device *d, const optics_gfx_device_free_opts *opts) {
    if (!opts || opts->type != OPTICS_GFX_TYPE_DEVICE_FREE_OPTS || !opts->ptr)
        return;
    OPTICS_GFX_OBSERVE_RELEASE(d, opts->scope, opts->kind, opts->owner, 0);
    if (d && d->allocator.free)
        d->allocator.free(opts->ptr, d->allocator.user);
    else
        free(opts->ptr);
}

optics_gfx_bindless_binding optics_gfx_bindless_handle_binding(optics_gfx_bindless_handle h) {
    uint32_t binding = h >> OPTICS_GFX_BINDLESS_BINDING_SHIFT;
    if (h == OPTICS_GFX_BINDLESS_INVALID || binding >= OPTICS_GFX_BINDLESS_BINDING_COUNT)
        return OPTICS_GFX_BINDLESS_BINDING_NONE;
    return (optics_gfx_bindless_binding)binding;
}

uint32_t optics_gfx_bindless_handle_slot(optics_gfx_bindless_handle h) {
    return h & OPTICS_GFX_BINDLESS_SLOT_MASK;
}

optics_gfx_bindless_handle optics_gfx_bindless_handle_pack(optics_gfx_bindless_binding binding,
                                                           uint32_t slot) {
    if ((uint32_t)binding >= OPTICS_GFX_BINDLESS_BINDING_COUNT ||
        slot > OPTICS_GFX_BINDLESS_SLOT_MASK)
        return OPTICS_GFX_BINDLESS_INVALID;
    return ((uint32_t)binding << OPTICS_GFX_BINDLESS_BINDING_SHIFT) | slot;
}
