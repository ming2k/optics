#ifndef OPTICS_GFX_CORE_OBSERVE_INTERNAL_H
#define OPTICS_GFX_CORE_OBSERVE_INTERNAL_H

#include "platform.h"
#include <optics/gfx/observe.h>
#include <stdatomic.h>

/* ------------------------------------------------------------------ */
/*  Observation plane (observe.c, ADR-0129)                           */
/*                                                                    */
/*  Fixed-capacity, allocation-free ledger. Rows are interned once by  */
/*  pointer identity of the (scope, kind, owner) triple; every later   */
/*  acquire/release is one atomic on an already-resolved row, so the   */
/*  frame path never hashes and never takes a lock.                   */
/*                                                                    */
/*  Capacity is a hard bound with an overflow counter, never silent    */
/*  truncation: a report whose `overflowed_kinds` is non-zero is       */
/*  incomplete and says so.                                           */
/* ------------------------------------------------------------------ */

#define OPTICS_GFX_OBSERVE_MAX_ROWS 48u
#define OPTICS_GFX_OBSERVE_NAME_BYTES 64u
/* Live named instances tracked per kind. A toolbar of 32 materials or a 32-deep
 * image pool is well inside this; beyond it the report says so instead of
 * silently reusing a name. */
#define OPTICS_GFX_OBSERVE_NAME_RING 32u

typedef struct optics_gfx_observe_row {
    const char *kind;  /* interned literal */
    const char *owner; /* interned literal */
    /* Precomputed content hash of (scope, kind, owner). Rows must be
     * resolvable from a *different link unit* than the one that interned
     * them — a test binary, a host, a Rust binding — so identity cannot be
     * pointer comparison of string literals. The hash is compared first and
     * strcmp confirms only on a hit, which keeps the scan integer-only in
     * the common (miss) case. */
    uint64_t key_hash;
    _Atomic(const char *) site; /* first acquire; literal or NULL */
    optics_gfx_scope scope;
    optics_gfx_observe_lifetime lifetime; /* drain point (OPTICS_GFX_LIFETIME_*) */
    /* Live named instances for this kind (ADR-0132), oldest first. Each slot
     * owns its name buffer, so the pointer handed to the driver for instance N
     * is not overwritten by instance N+1: with a single shared buffer, two
     * objects created back to back would give the driver the same address
     * twice, which is safe only because drivers copy synchronously — the exact
     * assumption this design refuses to make.
     *
     * Bounded, with the overflow counted rather than hidden: past
     * OPTICS_GFX_OBSERVE_NAME_RING live instances, the oldest name is recycled and
     * `name_overflow` says how often. */
    struct {
        uint32_t id;
        char name[40];
    } names[OPTICS_GFX_OBSERVE_NAME_RING];
    uint32_t name_top;
    uint32_t name_overflow;
    atomic_uint_fast64_t live;
    atomic_uint_fast64_t peak;
    atomic_uint_fast64_t acquire_total;
    atomic_uint_fast64_t release_total;
    atomic_uint_fast64_t bytes_live;
    atomic_uint_fast64_t bytes_peak;
} optics_gfx_observe_row;

typedef struct optics_gfx_observe_state {
    optics_gfx_platform_mutex lock; /* serialises row interning only */
    bool lock_initialized;
    /* Release-published row count. Reporters read it without the interning
     * lock, so it must be atomic: a plain uint32_t here was a data race
     * between an acquire on one thread and a report on another, and it could
     * expose a half-initialised row whose kind/owner pointers were still
     * NULL (dereferenced by strcmp). */
    atomic_uint row_count;
    atomic_uint_fast64_t overflowed_kinds;
    atomic_uint_fast64_t unmatched_releases;
    uint32_t capabilities; /* OR of optics_gfx_observe_capability */
    /* Per-device instance ids (ADR-0132). Monotonic; never reused, so a name
     * never refers to two different objects in one capture. */
    atomic_uint next_instance;
    optics_gfx_log_fn log;
    void *log_user;
    optics_gfx_observe_row rows[OPTICS_GFX_OBSERVE_MAX_ROWS];
} optics_gfx_observe_state;

optics_gfx_result optics_gfx_observe_init(optics_gfx_device *d,
                                          const optics_gfx_observe_opts *opts);
void optics_gfx_observe_destroy(optics_gfx_device *d);

/* Object naming (ADR-0132).
 *
 * The name is derived from the ledger ("<kind>#<instance>") and rendered into
 * the device-owned ledger row, then handed to the driver. Two properties this
 * buys over the previous per-call-site `char buf[N]` + `snprintf`:
 *
 *   - the pointer cannot dangle: the row outlives every object of its kind and
 *     the ledger is torn down after the device;
 *   - the name is unique per live instance, which is the only thing a capture
 *     can use ("optics_gfx_image#7", not the seventh "optics_gfx_image 512x512").
 *
 * Returns the name that was set, or nullptr when naming is compiled out or the
 * capability is off. Callers do not branch on it: handing the result back to
 * optics_gfx_vk_set_name would defeat the storage guarantee, so this calls the
 * driver itself. */
const char *optics_gfx_observe_name_object(optics_gfx_device *d, optics_gfx_scope scope,
                                           const char *kind, const char *owner);

#endif /* OPTICS_GFX_CORE_OBSERVE_INTERNAL_H */
