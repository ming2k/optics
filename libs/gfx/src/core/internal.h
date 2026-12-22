/*
 * Internal device layout. Never installed.
 */
#ifndef OPTICS_GFX_CORE_INTERNAL_H
#define OPTICS_GFX_CORE_INTERNAL_H

#include "damage_history.h"
#include <optics/gfx/core.h>
#include <optics/gfx/math.h>
#include <optics/gfx/observe.h> /* optics_gfx_scope, optics_gfx_observe_opts (ADR-0129) */
#include <optics/gfx/profile.h> /* profiler telemetry facade (ADR-0138) */
#include <optics/gfx/vulkan.h>  /* optics_gfx_bindless_handle */
#include <stdatomic.h>
#include <vulkan/vulkan.h>

#include "plan.h"        /* optics_gfx_plan: deferred passes (ADR-0147) */
#include "platform.h"    /* optics_gfx_platform_mutex + friends (OS shims) */
#include "render_plan.h" /* optics_gfx_render_plan: target contract IR (ADR-0089) */

/* Set the structured error info for this thread. Pass __func__ /
 * __FILE__ / __LINE__ at the call site. message and backend_code may
 * be NULL / 0.
 *
 * The message pointer is *borrowed* for the lifetime of the thread-local
 * slot: it must be a string literal or otherwise outlive the next failure.
 * Anything formatted must go through OPTICS_GFX_FAILF, which renders into the
 * slot's own buffer instead of a caller stack frame — a `char buf[192]`
 * handed to optics_gfx_set_last_error dangles the moment the function returns,
 * and the slot is exactly what optics_gfx_get_last_error is read from later.
 *
 * Defined in src/core/result.c. */
void optics_gfx_set_last_error(optics_gfx_result code, const char *function, const char *file,
                               int line, const char *message, int32_t backend_code);

/* Not exported: gnu_symbol_visibility is hidden, so this stays internal. */
void optics_gfx_set_last_errorf(optics_gfx_result code, const char *function, const char *file,
                                int line, int32_t backend_code, const char *fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 6, 7)))
#endif
    ;

#define OPTICS_GFX_FAIL(code, msg)                                                                 \
    do {                                                                                           \
        optics_gfx_set_last_error((code), __func__, __FILE__, __LINE__, (msg), 0);                 \
    } while (0)

#define OPTICS_GFX_FAIL_VK(code, msg, vk)                                                          \
    do {                                                                                           \
        optics_gfx_set_last_error((code), __func__, __FILE__, __LINE__, (msg), (int32_t)(vk));     \
    } while (0)

/* OPTICS_GFX_FAIL for a composed message. Use whenever the diagnostic needs
 * values spliced in; the text is copied into the error slot, not borrowed. */
#define OPTICS_GFX_FAILF(code, ...)                                                                \
    do {                                                                                           \
        optics_gfx_set_last_errorf((code), __func__, __FILE__, __LINE__, 0, __VA_ARGS__);          \
    } while (0)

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
    const char *site; /* first acquire; literal or NULL */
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

/* ------------------------------------------------------------------ */
/*  Device                                                            */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/*  GPU memory allocator (vk_allocator.c)                             */
/*                                                                    */
/*  Block-based sub-allocation. Pools are keyed by the triple         */
/*  (memory_type, is_image_pool, has_dev_addr); each pool is a list   */
/*  of fixed-size blocks with per-block free-list coalescing.         */
/*  Oversize requests fall back to a dedicated VkDeviceMemory.        */
/*  Thread-safe via a single per-allocator mutex.                     */
/*                                                                    */
/*  Buffer-image granularity is handled conservatively: images and    */
/*  buffers live in disjoint pools so adjacent placements never need  */
/*  the granularity check.                                            */
/*                                                                    */
/*  Safety: every dealloc is validated against the owning block's     */
/*  live byte counter; a double-free (or stale optics_gfx_vk_alloc copy)    */
/*  is rejected loudly instead of corrupting the free-list.           */
/*                                                                    */
/*  Reclaim: a block whose live count drops to zero is returned to    */
/*  the driver immediately if a same-key peer exists. Lost ranges     */
/*  (free-list node OOM during dealloc) are accounted per-block so    */
/*  the reclaim path still recognises them as empty.                  */
/* ------------------------------------------------------------------ */

#define OPTICS_GFX_VK_BLOCK_SIZE (64ull * 1024 * 1024)                /* 64 MiB */
#define OPTICS_GFX_VK_DEDICATED_THRESH (OPTICS_GFX_VK_BLOCK_SIZE / 4) /* 16 MiB */
/* prefersDedicated is honoured only at or above this size: some drivers
 * set the preference liberally, and dedicating every small allocation
 * would burn the per-process vkAllocateMemory count the pool exists to
 * protect. requiresDedicated is always honoured regardless of size. */
#define OPTICS_GFX_VK_PREFER_DEDICATED_MIN (1ull * 1024 * 1024) /* 1 MiB */

typedef struct optics_gfx_vk_range {
    VkDeviceSize offset;
    VkDeviceSize size;
    struct optics_gfx_vk_range *next;
} optics_gfx_vk_range;

typedef struct optics_gfx_vk_block {
    VkDeviceMemory memory;
    VkDeviceSize size;
    uint32_t memory_type;
    bool is_image_pool;
    bool has_dev_addr;
    void *mapped;                   /* non-NULL iff HOST_VISIBLE */
    optics_gfx_vk_range *free_list; /* sorted ascending by offset */
    /* Live allocation accounting. Updated under the allocator lock.
     *
     * `allocated_bytes` is the mirror of the free-list: it sums every
     * currently-outstanding sub-allocation in this block. It is the
     * authoritative "is this block empty?" check and the double-free
     * detector.
     *
     * `lost_bytes` counts ranges that were freed but could not be
     * reinserted into the free-list due to host OOM. They count as
     * "not allocated" for reclaim purposes — a block whose
     * allocated_bytes==0 is reclaimable even if some freed bytes were
     * lost — but they are no longer usable for new allocations until
     * the block itself is destroyed and re-created. */
    VkDeviceSize allocated_bytes;
    VkDeviceSize lost_bytes;
    uint32_t live_allocations;
    struct optics_gfx_vk_block *next;
} optics_gfx_vk_block;

typedef struct optics_gfx_vk_allocator {
    optics_gfx_vk_block *blocks;
    optics_gfx_platform_mutex lock;
    bool lock_initialized;
    /* Diagnostics — counted under the lock. */
    uint64_t bytes_in_use;
    uint64_t bytes_reserved;
    uint64_t lost_ranges_bytes; /* bytes lost due to OOM on free-list node alloc */
    uint32_t live_allocations;
    uint32_t live_blocks;
    uint32_t block_seq; /* monotonically increasing, for debug names */
    bool has_memory_budget;
} optics_gfx_vk_allocator;

typedef struct optics_gfx_vk_alloc {
    VkDeviceMemory memory;      /* The VkDeviceMemory this sub-alloc lives in. */
    VkDeviceSize offset;        /* Offset within `memory`. */
    VkDeviceSize size;          /* Padded size we reserved. */
    void *mapped;               /* CPU pointer at offset; NULL if not host-visible. */
    optics_gfx_vk_block *block; /* NULL when this is a dedicated allocation. */
    bool host_coherent;         /* True iff chosen memory type has HOST_COHERENT_BIT. */
} optics_gfx_vk_alloc;

optics_gfx_result optics_gfx_vk_allocator_init(optics_gfx_device *d);
void optics_gfx_vk_allocator_destroy(optics_gfx_device *d);

/* Account for a VkDeviceMemory living outside the slab (dma-buf import
 * or export): note_external counts it up, unnote_external counts it
 * back down. Keeps bytes_in_use / live_allocations honest so the
 * teardown leak warning and optics_gfx_device_memory_stats see external
 * memory too. Thread-safe. */
void optics_gfx_vk_allocator_note_external(optics_gfx_device *d, VkDeviceSize bytes);
void optics_gfx_vk_allocator_unnote_external(optics_gfx_device *d, VkDeviceSize bytes);

/* Driver dedication hint for optics_gfx_vk_allocate, sourced from
 * VkMemoryDedicatedRequirements chained on the resource's
 * vkGet*MemoryRequirements2. When the driver requires or prefers a
 * dedicated allocation for the resource, the request bypasses the slab
 * and chains VkMemoryDedicatedAllocateInfo on the resource handle. */
typedef struct optics_gfx_vk_dedication {
    VkBuffer buffer; /* At most one of buffer/image set. */
    VkImage image;
    bool required;
    bool preferred;
} optics_gfx_vk_dedication;

optics_gfx_result optics_gfx_vk_allocate(optics_gfx_device *d, VkMemoryRequirements mr,
                                         VkMemoryPropertyFlags wanted_flags, bool is_image,
                                         bool wants_device_address,
                                         const optics_gfx_vk_dedication *dedication,
                                         optics_gfx_vk_alloc *out);

void optics_gfx_vk_deallocate(optics_gfx_device *d, optics_gfx_vk_alloc *alloc);

/* ------------------------------------------------------------------ */
/*  Bindless descriptor heap                                          */
/* ------------------------------------------------------------------ */

/* The binding numbers and the set layout are public ABI now
 * (<optics/gfx/vulkan.h>, ADR-0182). Internal code names them through the
 * public enum so a renumbering attempt fails to compile everywhere at once
 * instead of silently disagreeing with the shader-visible contract. */
#define OPTICS_GFX_BINDLESS_BINDINGS ((uint32_t)OPTICS_GFX_BINDLESS_BINDING_COUNT)

/* Largest push-constant range the library imposes on a device.
 * Currently driven by optics_gfx_canvas_push (canvas pipelines). Every
 * module's push struct is static_assert'd not to exceed this in
 * its own translation unit. The public name is the same value: a custom
 * effect pipeline sizes its shader to it (ADR-0182). */
#define OPTICS_GFX_DEVICE_REQUIRED_PUSH_BYTES OPTICS_GFX_PUSH_CONSTANT_BYTES
static_assert(OPTICS_GFX_PUSH_CONSTANT_BYTES == 160u,
              "the public push-constant budget changed; update the shaders that size to it");

typedef struct optics_gfx_bindless_pool {
    uint32_t capacity;
    uint32_t free_top;    /* count of indices currently free */
    uint32_t *free_stack; /* indices available for allocation */
    /* Occupancy bitmap, one bit per slot, 1 = live (ADR-0131). The free
     * stack alone cannot detect a duplicated release: pushing an already
     * free slot leaves the stack non-full, so the old guard passed and the
     * heap then handed the same index to two resources. Capacity bits at
     * default sizes is 3 KiB per device; the alternatives are either a
     * shader-visible ABI break (generational handles) or silent aliasing. */
    uint64_t *allocated;
    uint32_t live; /* popcount of `allocated`; counted under the heap lock */
} optics_gfx_bindless_pool;

typedef struct optics_gfx_bindless_heap {
    VkDescriptorSetLayout layout;
    VkDescriptorPool pool;
    VkDescriptorSet set;
    optics_gfx_bindless_pool pools[OPTICS_GFX_BINDLESS_BINDINGS];
    /* Serialises register / release. Descriptor-set writes through
     * the Vulkan API are externally synchronised for the same set,
     * so we cover both the slot allocator and the descriptor write
     * under one lock. */
    optics_gfx_platform_mutex lock;
    bool lock_initialized;
} optics_gfx_bindless_heap;

/* Memory planes a dma-buf image may bind (one VkDeviceMemory each when the
 * import is disjoint). Equal to OPTICS_GFX_DMABUF_MAX_PLANES; dmabuf.c pins the
 * two together with a static_assert so the core does not include the dma-buf
 * header. */
#define OPTICS_GFX_VK_MAX_MEMORY_PLANES 4u

/* One released resource parked until the graphics queue has provably
 * retired every batch that could still reference it. All fields are
 * destroyed exactly as the owning release path used to destroy them
 * inline; members the resource does not own stay zeroed. */
typedef struct optics_gfx_retire_zombie {
    VkImageView view;
    VkImageView view_chroma;
    VkImage image;
    VkBuffer buffer;
    VkSampler sampler;
    VkPipeline pipeline; /* a released pipeline parked by optics_gfx_vk_retire_pipeline */
    optics_gfx_vk_alloc alloc;
    VkDeviceMemory imported_memory[OPTICS_GFX_VK_MAX_MEMORY_PLANES];
    VkDeviceSize imported_size; /* bytes to uncount from allocator stats
                                 * when imported_memory is freed; 0 when
                                 * no imported_memory is set */
    uint32_t bindless;          /* OPTICS_GFX_BINDLESS_INVALID when unset */
    uint32_t bindless_chroma;   /* OPTICS_GFX_BINDLESS_INVALID when unset */
    uint32_t bindless_storage;  /* OPTICS_GFX_BINDLESS_INVALID when unset */
    uint64_t retire_after;      /* destroy once completed_serial >= this */
    struct optics_gfx_retire_zombie *next;
} optics_gfx_retire_zombie;

/* Backpressure bound for the retire FIFO (see optics_gfx_device and
 * zombie_park in device.c). Sized so normal operation — a few frames
 * in flight times the per-frame release churn of pools and atlases —
 * never reaches it; only a frozen watermark (host stops submitting
 * while still releasing, or the GPU is wedged) can, and then the
 * forced full drain is the intended behaviour. */
#define OPTICS_GFX_RETIRE_MAX_PENDING 4096u

/* One idle staging buffer in the device cache (see optics_gfx_device).
 * Buffer + allocation stay alive and mapped while cached. */
typedef struct optics_gfx_upload_buffer {
    atomic_uint refs;
    optics_gfx_device *owner;
    size_t length;
    VkBuffer buffer;
    optics_gfx_vk_alloc alloc;
    VkDeviceSize capacity;
    VkBufferUsageFlags usage;
    bool host_cached;
    struct optics_gfx_upload_buffer *next;
} optics_gfx_staging_buf;

/* One idle transient command pool in the device cache (see
 * optics_gfx_device). The pool is parked already reset, ready for
 * optics_gfx_vk_new_transient_cmd to hand out again. */
typedef struct optics_gfx_transient_pool {
    VkCommandPool pool;
    uint32_t family; /* queue family the pool was created for */
    struct optics_gfx_transient_pool *next;
} optics_gfx_transient_pool;

/* Command buffers recorded from a transient pool that must be freed
 * (not merely reset) once the batch that submitted them retires.
 * Drivers keep per-command-buffer driver-side state alive until the
 * buffer is explicitly freed or its pool destroyed; resetting the pool
 * returns the buffers to the initial state but keeps them allocated,
 * so a reset-and-reallocate cycle grows driver memory without bound
 * (observed on Intel ANV: ~72 KiB per cycle). Callers therefore pass
 * each submitted command buffer here so the recycle path can free it
 * before the pool returns to (and is re-acquired from) the cache. */
typedef struct optics_gfx_transient_cmdbufs {
    VkCommandBuffer cmd;  /* primary; VK_NULL_HANDLE allowed */
    VkCommandBuffer cmd2; /* QFOT graphics-side buffer; usually NULL */
} optics_gfx_transient_cmdbufs;

/* A batch may outlive a cancelled frame, including its surface.
 * Slot and batch fences therefore own independent references. */
#define OPTICS_GFX_UPLOAD_BATCH_MAX_IMAGES 64u

typedef struct optics_gfx_upload_batch_image {
    VkBuffer staging;
    VkImage dst;
    VkDeviceSize offset;
    uint32_t pitch;
    int32_t ox;
    int32_t oy;
    uint32_t w;
    uint32_t h;
    VkImageLayout old_layout;
} optics_gfx_upload_batch_image;

typedef struct optics_gfx_upload_timer {
    atomic_uint refs;
    VkQueryPool pool;
    uint32_t count;
    const char *label;
} optics_gfx_upload_timer;

void optics_gfx_upload_timer_release(optics_gfx_device *d, optics_gfx_upload_timer *timer);
void optics_gfx_upload_timer_collect(optics_gfx_device *d, optics_gfx_upload_timer *timer,
                                     optics_gfx_timestamp_result *result);

/* One submitted-but-not-yet-retired upload batch. Upload submissions are
 * deferred: the one-shot helpers and optics_gfx_uploads_flush hand the graphics
 * (or transfer) queue their copy commands and return without a fence wait,
 * parking everything the batch references here. The fence signals when the
 * GPU has retired the batch; entries are then recycled lazily by the
 * non-blocking sweep at the next upload call, or forcibly by
 * optics_gfx_vk_upload_pending_drain (diagnostics + device teardown). Recycling
 * any earlier is a use-after-submit: the staging buffers are still being
 * read and the command pools still executing. */
typedef struct optics_gfx_upload_pending {
    optics_gfx_upload_timer *timer;
    VkFence fence;                    /* signals when the copy batch retired */
    VkCommandPool pool;               /* returned to the transient pool cache on
                                       * recycle; VK_NULL_HANDLE allowed */
    VkCommandPool pool2;              /* QFOT graphics-side pool; usually NULL */
    uint32_t pool_family;             /* queue family of pool; UINT32_MAX when
                                       * unknown (destroy instead of caching) */
    uint32_t pool2_family;            /* same for pool2 */
    VkCommandBuffer pool_cmd;         /* command buffer allocated from `pool`;
                                       * freed on recycle (see optics_gfx_transient_cmdbufs) */
    VkCommandBuffer pool2_cmd;        /* same for `pool2` */
    VkSemaphore sem;                  /* QFOT handoff semaphore; usually NULL */
    optics_gfx_staging_buf *stagings; /* returned to the staging cache on recycle */
    uint64_t serial;                  /* graphics submission serial; 0 for non-graphics batches */
    struct optics_gfx_upload_pending *next;
} optics_gfx_upload_pending;

struct optics_gfx_device {
    atomic_uint ref_count;

    /* Observation plane (ADR-0129). Declared first among the non-atomic
     * state because teardown reporting reads it before anything else is
     * torn down, and because a ledger row must stay readable while the
     * subsystems it describes are already gone. */
    optics_gfx_observe_state observe;

    /* Caller-supplied policy */
    optics_gfx_allocator allocator;
    optics_gfx_log_fn log;
    void *log_user;
    uint32_t frames_in_flight;
    bool headless;
    bool validation_enabled;

    /* Hardware identification */
    uint32_t vendor_id;
    uint32_t device_id;
    bool is_nvidia;
    bool is_amd;
    bool is_intel;
    bool is_apple;
    bool large_points_enabled;
    VkDeviceSize buffer_image_granularity;

    /* Vulkan handles */
    VkInstance instance;
    VkDebugUtilsMessengerEXT debug_messenger; /* VK_NULL_HANDLE if validation off */
    /* VK_EXT_debug_utils is enabled whenever the instance advertises it
     * (validation or not) so objects stay nameable under RenderDoc and
     * validation captures alike; pfn_set_name is NULL when unavailable. */
    bool has_debug_utils;
    /* VK_EXT_hdr_metadata enabled at device creation when advertised
     * (ADR-0069); gates vkSetHdrMetadataEXT on HDR swapchains. */
    bool has_hdr_metadata;
    bool has_incremental_present;
    PFN_vkSetDebugUtilsObjectNameEXT pfn_set_name;
    PFN_vkCmdBeginDebugUtilsLabelEXT pfn_cmd_begin_label; /* NULL unless debug_utils */
    PFN_vkCmdEndDebugUtilsLabelEXT pfn_cmd_end_label;
    /* How many labels actually reached the driver (ADR-0133). Without this a
     * label implementation is unverifiable short of parsing a capture file, and
     * a pass-label feature nobody can verify is the same "declared, never
     * observed" failure this ADR family keeps removing. */
    atomic_uint_fast64_t labels_emitted;
    PFN_vkSetHdrMetadataEXT pfn_set_hdr_metadata; /* NULL unless has_hdr_metadata */
#if defined(__linux__)
    PFN_vkGetSemaphoreFdKHR pfn_get_semaphore_fd; /* cached at device init */
#endif

    VkPhysicalDevice physical_device;
    VkPhysicalDeviceProperties props;
    VkPhysicalDeviceMemoryProperties mem_props;
    /* Cached at device-init so the bindless heap and future callers
     * don't re-query (the per-binding cap_for_binding loop was hitting
     * vkGetPhysicalDeviceProperties2 N times). */
    VkPhysicalDeviceDescriptorIndexingProperties descriptor_indexing_props;

    VkDevice device;

    bool has_external_memory_fd;
    bool has_external_memory_dma_buf;
    bool has_image_drm_format_modifier;
    bool has_external_semaphore_fd;
    bool has_queue_family_foreign;
    optics_gfx_device_feature_flags enabled_features;
    optics_gfx_queue_global_priority queue_global_priority;
    optics_gfx_drm_device_identity drm_identity;

    uint32_t graphics_family;
    uint32_t graphics_queue_timestamp_valid_bits; /* 0 = timestamps unsupported */
    VkQueue graphics_queue;

    /* Transfer queue family — separate if available, else same as graphics. */
    uint32_t transfer_family;
    VkQueue transfer_queue;
    bool transfer_dedicated;

    /* Vulkan requires VkQueue access to be externally synchronised.
     * The frame path serialises submits per-surface implicitly, but
     * one-shot upload helpers (image_create, mesh_create, anything
     * calling optics_gfx_vk_upload_to_*) can be called from worker threads
     * during asset loading. This mutex guards every vkQueueSubmit2
     * issued by those helpers; the frame path acquires it too.
     * vkDeviceWaitIdle / vkQueueWaitIdle also count as host access to
     * the queues (observed as an ANV double-free when a wait raced a
     * concurrent submit), so they must go through optics_gfx_vk_wait_idle,
     * which funnels them through this same lock. */
    optics_gfx_platform_mutex queue_lock;
    bool queue_lock_initialized;
    /* Serializes image snapshot creation and content updates (ADR-0090). */
    optics_gfx_platform_mutex image_version_lock;
    bool image_version_lock_initialized;

    /* Reusable external SYNC_FD semaphores for per-frame dma-buf acquire
     * waits. A semaphore enters this pool only after the frame-slot fence
     * proves its temporary imported payload was consumed. */
    optics_gfx_platform_mutex dmabuf_acquire_pool_lock;
    bool dmabuf_acquire_pool_lock_initialized;
    VkSemaphore *dmabuf_acquire_pool;
    uint32_t dmabuf_acquire_pool_count;
    uint32_t dmabuf_acquire_pool_capacity;

    /* Deferred resource destruction (retire queue). A released image or
     * buffer may still be referenced by batches in flight on the
     * graphics queue; destroying the Vulkan handle or freeing its memory
     * at release time can fault the engine mid-batch (observed on i915
     * as a GPU hang and context reset, surfaced to hosts as a fence
     * timeout followed by VK_ERROR_DEVICE_LOST). Released resources are
     * parked as zombies tagged with the graphics submission serial and
     * destroyed only once a fence wait proves the queue passed every
     * batch that could reference them. */
    atomic_uint_fast64_t submit_serial;    /* graphics-queue batch counter */
    atomic_uint_fast64_t completed_serial; /* highest batch proven done    */
    /* Frames currently in RECORDING state, across every surface on this device.
     *
     * A resource released while a frame records may still be referenced by
     * commands already recorded into that frame's command buffer, so its retire
     * tag has to cover that frame's submission. With no recording frame nothing
     * can still reference it and the tag can be the current serial — which makes
     * released GPU memory reclaimable the moment the queue is idle
     * (optics_gfx_device_wait_idle), instead of after a subsequent submission. */
    atomic_uint recording_frames;
    optics_gfx_platform_mutex retire_lock;
    bool retire_lock_initialized;
    optics_gfx_retire_zombie *retire_head; /* FIFO; tags are non-decreasing */
    optics_gfx_retire_zombie **retire_tail;
    /* Live entries on the FIFO. Backpressure bound: parking more than
     * OPTICS_GFX_RETIRE_MAX_PENDING forces a full drain (see zombie_park), so
     * a host that releases resources while submitting no frames cannot
     * grow GPU memory without bound. Frames-in-flight operation stays
     * orders of magnitude below it. */
    uint32_t retire_pending;

    /* Batched uploads (public optics_gfx_uploads_begin/flush). While a batch
     * is open, the one-shot upload helpers record their copies into
     * batch_cmd instead of submitting individually; flush submits once.
     * Staging buffers are checked out of the staging cache per upload
     * (memcpy stays parallel across threads) and returned once the
     * flush's parked fence proves the GPU retired the batch.
     * upload_lock serialises batch state and all vkCmd* recording into
     * batch_cmd. */
    optics_gfx_platform_mutex upload_lock;
    bool upload_lock_initialized;
    atomic_bool upload_batch_open;
    /* Nesting depth of optics_gfx_uploads_begin without a matching flush. A
     * host that opens several upload scopes per frame (a compositor
     * batching per draw pass) reuses the single open batch instead of
     * submitting and later recycling one command pool per scope: each
     * recycled pool costs a vkResetCommandPool on the next frame's
     * sweep, which measured as a top CPU consumer on the frame path. */
    uint32_t upload_batch_depth;
    VkCommandPool upload_batch_pool;  /* acquired on first recorded work */
    VkCommandBuffer upload_batch_cmd; /* null for an empty scope */
    optics_gfx_upload_timer *upload_batch_timer;
    uint32_t upload_batch_end;
    optics_gfx_staging_buf *upload_batch_stagings; /* checked-out list, `next` chained */
    optics_gfx_upload_batch_image upload_batch_images[OPTICS_GFX_UPLOAD_BATCH_MAX_IMAGES];
    uint32_t upload_batch_image_count;

    /* Deferred upload retirement. Every one-shot upload submission parks
     * a optics_gfx_upload_pending here instead of blocking the caller on a
     * fence. Guarded by its own lock; recycled by sweep (non-blocking,
     * called from the upload entry points) or drain (waits, called from
     * optics_gfx_device_memory_stats and device teardown). */
    optics_gfx_platform_mutex upload_pending_lock;
    bool upload_pending_lock_initialized;
    optics_gfx_upload_pending *upload_pending_head;

    /* Staging buffer cache. The one-shot upload / readback helpers reuse
     * a host-visible staging buffer per copy; buffers are checked out
     * while an upload is in flight and returned by the pending-upload
     * sweep once the copy's fence signals (see above), so the cache
     * avoids a vkCreateBuffer + vkAllocateMemory pair per upload without
     * ever handing a buffer back while the GPU still reads it.
     * Idle entries are matched by usage and smallest-fit capacity, and
     * the cache is capped (see OPTICS_GFX_VK_STAGING_CACHE_CAP in oneshot.c).
     * Checked-out entries are owned by the caller; the idle list is
     * drained at device teardown, after the device is known idle. */
    optics_gfx_platform_mutex staging_lock;
    bool staging_lock_initialized;
    optics_gfx_staging_buf *staging_idle;
    uint64_t staging_idle_bytes;

    /* Open one-shot recordings started by the public optics_gfx_oneshot_begin
     * (oneshot.c). Maps the handed-out VkCommandBuffer back to its
     * transient pool so submit_and_end can recycle it. Guarded by
     * staging_lock (a leaf lock, same as the pool cache below). */
    struct {
        VkCommandPool pool;
        VkCommandBuffer cmd;
    } *oneshot_slots;
    uint32_t oneshot_slot_count;

    /* Transient command pool cache (oneshot.c). One-shot submissions
     * (uploads, layout transitions, readback) used to create + destroy
     * a VkCommandPool each time; the text atlas flush hits that path
     * every frame a new glyph appears. Pools are parked here — reset,
     * not destroyed — once the GPU provably retired every batch
     * recorded from them (the pending-upload fence), and handed out by
     * queue family. Shares staging_lock (a leaf lock, same recycle
     * paths); drained at device teardown by optics_gfx_vk_staging_pool_destroy
     * once the device is idle. */
    optics_gfx_transient_pool *transient_pool_idle;
    uint32_t transient_pool_idle_count;

    /* Protects publication of lazily-created per-module state slots. The lock
     * is held only while reading or publishing pointers and hooks; allocation,
     * Vulkan calls, and module locks must remain outside it. */
    optics_gfx_platform_mutex module_state_lock;
    bool module_state_lock_initialized;

    /* Vulkan requires external synchronisation for every operation that reads
     * or mutates the shared VkPipelineCache, including pipeline creation and
     * vkGetPipelineCacheData. Raw-cache users lock it through vulkan.h. */
    optics_gfx_platform_mutex pipeline_cache_lock;
    bool pipeline_cache_lock_initialized;
    VkPipelineCache pipeline_cache;

    /* Consumer-supplied pipeline-cache persistence hooks (Skia
     * PersistentCache model). Copied from optics_gfx_device_desc at create
     * time so release can flush without the desc. NULL = no
     * persistence; the in-memory VkPipelineCache is discarded at
     * release. */
    optics_gfx_pipeline_cache_load_fn pipeline_cache_load;
    optics_gfx_pipeline_cache_save_fn pipeline_cache_save;
    void *pipeline_cache_userdata;

    /* GPU memory allocator — backs every VkDeviceMemory we hand out.
     * Init'd eagerly in optics_gfx_device_create after the logical device,
     * destroyed before vkDestroyDevice. Named mem_allocator to avoid
     * a clash with the caller-supplied CPU allocator above. */
    optics_gfx_vk_allocator mem_allocator;

    optics_gfx_bindless_heap bindless;

    /* Default sampler (linear filtering, clamp-to-edge). Lazily
     * created on first image registration. Registered into the
     * bindless heap at SAMPLER binding slot 0; that handle is
     * accessible via optics_gfx_device_default_sampler_handle.
     * `default_sampler_handle` is read on every glyph-run / image draw
     * (the hot text path), so it is stored as an atomic: readers load
     * acquire and skip the bindless lock entirely once populated; the
     * single writer stores release inside the lock. */
    VkSampler default_sampler;
    _Atomic optics_gfx_bindless_handle default_sampler_handle;

    /* Per-module state slot. Modules attach a private struct here
     * lazily on first use; the device frees it via the per-module
     * destroy hook below at teardown. Keeps inter-module coupling
     * to a single typed pointer + a destroy callback, no header
     * dependency from core into canvas/compute/effect. */
    void *canvas_state;
    void (*canvas_state_destroy)(optics_gfx_device *d);
    void *effect_state;
    void (*effect_state_destroy)(optics_gfx_device *d);
};

optics_gfx_result optics_gfx_bindless_heap_init(optics_gfx_device *d);
void optics_gfx_bindless_heap_destroy(optics_gfx_device *d);

/* Vulkan helper: find a memory type index satisfying both
 * type_filter (bitmask from VkMemoryRequirements.memoryTypeBits) and
 * the requested property flags. Returns UINT32_MAX on failure. */
uint32_t optics_gfx_vk_find_memory_type(optics_gfx_device *d, uint32_t type_filter,
                                        VkMemoryPropertyFlags wanted);

/* Allocate a buffer backed by the GPU allocator. Caller destroys the
 * VkBuffer with vkDestroyBuffer and frees the backing memory with
 * optics_gfx_vk_deallocate. `wants_device_address` must be true iff the
 * buffer was created with SHADER_DEVICE_ADDRESS_BIT usage. */
optics_gfx_result optics_gfx_vk_alloc_buffer(optics_gfx_device *d, VkDeviceSize size,
                                             VkBufferUsageFlags usage, VkMemoryPropertyFlags props,
                                             bool wants_device_address, VkBuffer *out_buffer,
                                             optics_gfx_vk_alloc *out_alloc);

/* Same shape for an image. Caller destroys the VkImage and calls
 * optics_gfx_vk_deallocate on the backing memory. */
optics_gfx_result optics_gfx_vk_alloc_image(optics_gfx_device *d, const VkImageCreateInfo *ici,
                                            VkMemoryPropertyFlags props, VkImage *out_image,
                                            optics_gfx_vk_alloc *out_alloc);

/* Staging cache (bodies in oneshot.c). acquire returns a mapped
 * host-visible buffer of at least `size` bytes with `usage`, either
 * recycled from the idle list or freshly created; release returns it to
 * the cache (or destroys it once the cache cap is exceeded). Callers
 * must only release a buffer once the GPU work consuming it has provably
 * retired — the deferred upload submissions provide that by parking the
 * buffer on the pending list until its fence signals. */
optics_gfx_result optics_gfx_vk_staging_acquire(optics_gfx_device *d, VkDeviceSize size,
                                                VkBufferUsageFlags usage,
                                                optics_gfx_staging_buf **out);
void optics_gfx_vk_staging_release(optics_gfx_device *d, optics_gfx_staging_buf *sb);
/* Destroy every idle staging entry and every parked transient command
 * pool. Device must be idle (teardown only). */
void optics_gfx_vk_staging_pool_destroy(optics_gfx_device *d);

/* Deferred upload retirement (bodies in oneshot.c). drain waits on every
 * parked upload fence and recycles all entries — used by
 * optics_gfx_device_memory_stats (deterministic numbers) and by device
 * teardown once the device is idle. The upload entry points run the
 * non-blocking sweep internally. */
void optics_gfx_vk_upload_pending_drain(optics_gfx_device *d);

/* Fence + queue submission shared by the deferred upload paths (bodies
 * in oneshot.c). submit_upload submits `cmd` on `queue` with optional
 * wait/signal semaphores; on success *out_fence (when non-NULL) receives
 * the fence that signals when the batch retires, on failure nothing is
 * pending. upload_pending_park takes ownership of the batch's resources
 * (fence, command pools, handoff semaphore, staging list) and recycles
 * them once the fence signals. Used cross-module by the dma-buf import
 * path, whose acquire-fence transition must not block the caller. */
VkResult optics_gfx_vk_submit_upload(optics_gfx_device *d, VkQueue queue, VkCommandBuffer cmd,
                                     VkSemaphore wait_sem, VkPipelineStageFlags2 wait_stage,
                                     VkSemaphore signal_sem, VkPipelineStageFlags2 signal_stage,
                                     VkFence *out_fence, uint64_t *out_serial);
/* Park a pending upload batch and tag each pool with its queue family
 * so the recycle path returns it to the transient pool cache instead of
 * destroying it. Pass UINT32_MAX for an unknown/unused family.
 * pool_cmd/pool2_cmd are the command buffers allocated from the pools
 * (VK_NULL_HANDLE when none); the recycle path frees them before the
 * pools return to the cache, because a reset pool keeps its allocated
 * command buffers alive and re-allocation then grows driver memory
 * without bound on some drivers (see optics_gfx_transient_cmdbufs). */
void optics_gfx_vk_upload_pending_park_families(optics_gfx_device *d, VkFence fence,
                                                VkCommandPool pool, uint32_t pool_family,
                                                VkCommandBuffer pool_cmd, VkCommandPool pool2,
                                                uint32_t pool2_family, VkCommandBuffer pool2_cmd,
                                                VkSemaphore sem, optics_gfx_staging_buf *stagings,
                                                uint64_t serial);

/* Upload batch internals (public entry points are optics_gfx_uploads_begin /
 * optics_gfx_uploads_flush). Upload helpers record into the batch while
 * d->upload_batch_open (guarded by upload_lock). */
void optics_gfx_vk_upload_batch_attach_staging(optics_gfx_device *d, optics_gfx_staging_buf *sb);

/* One-shot host -> device upload via a graphics-queue command buffer
 * (uses the graphics queue rather than transfer to avoid queue-family
 * ownership transfer plumbing in this simple path). Copies through a
 * cached host-visible staging buffer (optics_gfx_vk_staging_acquire), records
 * vkCmdCopyBuffer to dst, and submits deferred — the caller returns
 * immediately and the staging buffer is recycled once the copy's parked
 * fence signals. */
optics_gfx_result optics_gfx_vk_upload_to_buffer(optics_gfx_device *d, VkBuffer dst,
                                                 VkDeviceSize offset, const void *data,
                                                 VkDeviceSize size);

/* CPU pixels for optics_gfx_vk_upload_to_image: `height` rows of
 * `bytes / height` bytes each, read from `data` at a pitch of `row_bytes`
 * (0 = tightly packed) and packed straight into the mapped staging buffer, so
 * a strided or premultiplied upload costs no scratch allocation and no second
 * CPU copy. `premultiply` converts straight RGBA8 alpha while packing. */
typedef struct optics_gfx_vk_upload_src {
    optics_gfx_staging_buf *staging;
    const void *data;
    size_t bytes; /* packed size: row bytes * height */
    size_t row_bytes;
    bool premultiply;
} optics_gfx_vk_upload_src;

/* One-shot host -> 2D image upload over a sub-region. Allocates a
 * host-visible staging buffer, copies in, records the layout
 * transitions and vkCmdCopyBufferToImage on a transient queue
 * submission. The image transitions from old_layout (UNDEFINED for a
 * first-time upload, SHADER_READ_ONLY_OPTIMAL for a region update)
 * through TRANSFER_DST_OPTIMAL and back to SHADER_READ_ONLY_OPTIMAL.
 *
 * `plan_destination` is the optics_gfx_image the upload writes (NULL for an internal
 * image with no plan identity, such as a baked LUT). When a frame is recording
 * on this thread, the upload records an UPLOAD node in that frame's RenderPlan
 * before the copy is emitted (ADR-0089 1B-2B). */
optics_gfx_result optics_gfx_vk_upload_to_image(optics_gfx_device *d,
                                                struct optics_gfx_image *plan_destination,
                                                VkImage dst, int32_t offset_x, int32_t offset_y,
                                                uint32_t width, uint32_t height,
                                                VkImageLayout old_layout,
                                                const optics_gfx_vk_upload_src *src);

/* One-shot layout transition (no data copy). Used when an image has
 * no initial_data but must still be in SHADER_READ_ONLY_OPTIMAL. */
optics_gfx_result optics_gfx_vk_transition_image_layout(optics_gfx_device *d, VkImage img,
                                                        VkImageLayout old_layout,
                                                        VkImageLayout new_layout);

/* One-shot submit infrastructure (bodies in oneshot.c). Shared with
 * optics_gfx_surface_read_pixels in surface.c; declared here rather than
 * static so both oneshot.c and surface.c reach the same code. */
bool optics_gfx_vk_prefer_transfer_queue(const optics_gfx_device *d);
VkResult optics_gfx_vk_new_transient_cmd(optics_gfx_device *d, uint32_t family,
                                         VkCommandPool *out_pool, VkCommandBuffer *out_cmd);
/* Submit and wait helpers guarantee that, once they return, the submitted
 * command buffer and synchronization objects are no longer pending and may be
 * destroyed. A finite fence timeout falls back to queue-idle before cleanup;
 * the original VK_TIMEOUT is preserved for the caller. */
VkResult optics_gfx_vk_submit_and_wait(optics_gfx_device *d, VkQueue queue, VkCommandBuffer cmd,
                                       VkSemaphore wait_sem, VkPipelineStageFlags2 wait_stage,
                                       VkSemaphore signal_sem, VkPipelineStageFlags2 signal_stage);
VkResult optics_gfx_vk_submit_one_shot_and_wait(optics_gfx_device *d, VkCommandBuffer cmd);

/* Graphics submission ordering for the retire queue (bodies in device.c).
 * note_submission returns the serial assigned to a batch just submitted
 * on the graphics queue; note_completed raises the completed watermark
 * (all graphics batches complete in FIFO order) and sweeps zombies whose
 * tag is covered. note_completed(0) is a harmless no-op for slots that
 * have never submitted. */
uint64_t optics_gfx_vk_note_graphics_submission(optics_gfx_device *d);
void optics_gfx_vk_note_graphics_completed(optics_gfx_device *d, uint64_t serial);

/* Every Vulkan object a released image may own. Members it does not own stay
 * VK_NULL_HANDLE / zero; bindless slots it does not own stay
 * OPTICS_GFX_BINDLESS_INVALID, which is why the struct is always started from
 * OPTICS_GFX_VK_IMAGE_PARTS_INIT. */
typedef struct optics_gfx_vk_image_parts {
    VkImage image;
    VkImageView view;
    VkImageView view_chroma;
    optics_gfx_vk_alloc alloc;
    VkDeviceMemory imported_memory[OPTICS_GFX_VK_MAX_MEMORY_PLANES];
    VkDeviceSize imported_size; /* bytes noted via optics_gfx_vk_allocator_note_external */
    uint32_t bindless;
    uint32_t bindless_chroma;
    uint32_t bindless_storage;
} optics_gfx_vk_image_parts;

#define OPTICS_GFX_VK_IMAGE_PARTS_INIT                                                             \
    {.bindless = OPTICS_GFX_BINDLESS_INVALID,                                                      \
     .bindless_chroma = OPTICS_GFX_BINDLESS_INVALID,                                               \
     .bindless_storage = OPTICS_GFX_BINDLESS_INVALID}

/* Park a released image's Vulkan pieces for deferred destruction. Takes
 * ownership of every object in `parts`; the bindless slots are freed when the
 * zombie is destroyed, and imported_size is uncounted from allocator stats
 * when the imported memory is freed. Thread-safe. */
void optics_gfx_device_retire_image(optics_gfx_device *d, const optics_gfx_vk_image_parts *parts);

/* Park a VkPipeline for deferred destruction (the compute and graphics
 * pipeline release paths). Destroys it once every submitted graphics batch
 * has completed. Thread-safe. */
void optics_gfx_vk_retire_pipeline(optics_gfx_device *d, VkPipeline pipeline);

/* ------------------------------------------------------------------ */
/*  Vulkan object ledger (ADR-0129, ADR-0197 §6c)                      */
/* ------------------------------------------------------------------ */
/*
 * Every Vulkan object gfx owns crosses one of these pairs: *created* once the
 * driver returned a non-null handle, *destroyed* instead of a bare
 * `vkDestroy*`. The destroy call lives in the pair, so "released the ledger but
 * forgot the object" and "destroyed the object but left the row live" are both
 * unexpressible rather than merely discouraged.
 *
 * One row per *concept*, matching the closed vocabulary in
 * <optics/gfx/observe.h>:
 *
 *   pipeline / layout -> "vk_pipeline" / "vk_layout"
 *   cmd               -> "vk_cmd"      (VkCommandPool; its buffers die with it)
 *   fence             -> "vk_fence"    (VkFence and VkSemaphore, one row)
 *   query             -> "vk_query"    (per-frame timestamp/occlusion pool)
 *   swapchain         -> "vk_swapchain" (recreated on reconfigure: a classic leak)
 *   image / buffer / sampler / memory keep their existing rows
 *
 * The pair is typed on purpose. VkFence and VkSemaphore are both 64-bit
 * non-dispatchable handles, so an untyped pair would accept a fence where a
 * semaphore belongs without a diagnostic.
 *
 * Rows span the *object's* lifetime, not the wrapper's: a retired pipeline is
 * parked and its row stays live until the retire queue destroys it. That is what
 * makes a leaked object visible at the drain point.
 *
 * `optics_gfx_vk_pipeline_object_destroyed` and its siblings tolerate a null
 * handle (a factory's `fail:` epilogue calls them for steps that never ran) and
 * do nothing for it, including nothing to the ledger: a release with no
 * acquisition would be a false defect report.
 */

void optics_gfx_vk_pipeline_object_created(optics_gfx_device *d, VkPipeline pipeline);
void optics_gfx_vk_pipeline_object_destroyed(optics_gfx_device *d, VkPipeline pipeline);

void optics_gfx_vk_layout_object_created(optics_gfx_device *d, VkPipelineLayout layout);
void optics_gfx_vk_layout_object_destroyed(optics_gfx_device *d, VkPipelineLayout layout);

void optics_gfx_vk_cmd_object_created(optics_gfx_device *d, VkCommandPool pool);
void optics_gfx_vk_cmd_object_destroyed(optics_gfx_device *d, VkCommandPool pool);

void optics_gfx_vk_fence_object_created(optics_gfx_device *d, VkFence fence);
void optics_gfx_vk_fence_object_destroyed(optics_gfx_device *d, VkFence fence);

void optics_gfx_vk_semaphore_object_created(optics_gfx_device *d, VkSemaphore semaphore);
void optics_gfx_vk_semaphore_object_destroyed(optics_gfx_device *d, VkSemaphore semaphore);

/* Per-frame-slot and per-surface objects: same lifetime shape as a command pool,
 * same failure if a teardown misses one, so the same treatment. */
void optics_gfx_vk_query_object_created(optics_gfx_device *d, VkQueryPool pool);
void optics_gfx_vk_query_object_destroyed(optics_gfx_device *d, VkQueryPool pool);

void optics_gfx_vk_swapchain_object_created(optics_gfx_device *d, VkSwapchainKHR swapchain);
void optics_gfx_vk_swapchain_object_destroyed(optics_gfx_device *d, VkSwapchainKHR swapchain);

/* Park a VkPipeline for deferred destruction (the compute and graphics
 * pipeline release paths). Destroys it once every submitted graphics batch
 * has completed. Thread-safe. */
void optics_gfx_vk_retire_pipeline(optics_gfx_device *d, VkPipeline pipeline);

/* Park a released buffer's Vulkan pieces for deferred destruction. Takes
 * ownership of buffer/alloc. Thread-safe. */
void optics_gfx_device_retire_buffer(optics_gfx_device *d, VkBuffer buffer,
                                     const optics_gfx_vk_alloc *alloc);

/* Park a released sampler for deferred destruction. The bindless slot and
 * the VkSampler are freed only once the queue provably passed every batch
 * whose push constants could still carry the slot number — an inline
 * release would let the slot be recycled mid-flight (silent mis-sampling)
 * and violates VUID-vkDestroySampler-sampler-01070. Thread-safe. */
void optics_gfx_device_retire_sampler(optics_gfx_device *d, VkSampler sampler, uint32_t bindless);

optics_gfx_result optics_gfx_vk_bindless_register_raw_buffer(optics_gfx_device *d, VkBuffer buffer,
                                                             VkDeviceSize offset,
                                                             VkDeviceSize range,
                                                             optics_gfx_bindless_handle *out);

/* vkDeviceWaitIdle serialised against concurrent queue submissions via
 * queue_lock. Every wait-idle in the library must go through this helper
 * (see the queue_lock comment in optics_gfx_device). */
void optics_gfx_vk_wait_idle(optics_gfx_device *d);

/* Best-effort debug name for a Vulkan object (VK_EXT_debug_utils).
 * No-op when the extension is unavailable. Names show up in RenderDoc
 * captures and validation messages. */
void optics_gfx_vk_set_name(optics_gfx_device *d, VkObjectType type, uint64_t handle,
                            const char *name);

/* Command-buffer section labels (ADR-0133). No-ops unless
 * OPTICS_GFX_OBSERVE_PASS_LABELS is both requested and compiled in, and always
 * no-ops when VK_EXT_debug_utils is unavailable. Never used on a CPU backend
 * that has no command buffer. */
void optics_gfx_vk_cmd_begin_label(optics_gfx_device *d, VkCommandBuffer cmd, const char *label);
void optics_gfx_vk_cmd_end_label(optics_gfx_device *d, VkCommandBuffer cmd);

/* Ledger-derived naming (ADR-0132). The only sanctioned way to name an object:
 * the string lives in the ledger row, so the driver can never receive a
 * pointer to dead stack. */
void optics_gfx_vk_set_name_from_ledger(optics_gfx_device *d, VkObjectType type, uint64_t handle,
                                        optics_gfx_scope scope, const char *kind,
                                        const char *owner);
/* Destroy every zombie whose tag is covered by completed_serial. */
void optics_gfx_device_sweep_retire(optics_gfx_device *d);
/* Unconditionally destroy all parked zombies (device teardown, after the
 * device is known idle). */
void optics_gfx_device_drain_retire(optics_gfx_device *d);

/* Allocator helpers — routed through device->allocator if set, else
 * libc. optics_gfx_internal_alloc always returns zeroed memory regardless
 * of allocator origin. */
void *optics_gfx_internal_alloc(optics_gfx_device *d, size_t bytes);
void optics_gfx_internal_free(optics_gfx_device *d, void *ptr);

#include <string.h> /* memset for optics_gfx_internal_alloc zeroing */

/* ------------------------------------------------------------------ */
/*  Surface + per-frame state                                         */
/* ------------------------------------------------------------------ */

static inline double optics_gfx_timestamp_ms(const optics_gfx_device *d, uint64_t begin,
                                             uint64_t end) {
    uint32_t bits = d->graphics_queue_timestamp_valid_bits;
    uint64_t mask = bits && bits < 64 ? (UINT64_C(1) << bits) - 1 : UINT64_MAX;
    return (double)((end - begin) & mask) * d->props.limits.timestampPeriod / 1.0e6;
}

typedef struct optics_gfx_timestamp_scope {
    const char *label; /* caller-owned string; assumed stable */
    uint32_t begin_query;
    uint32_t end_query; /* UINT32_MAX while open */
} optics_gfx_timestamp_scope;

typedef void *(*optics_gfx_frame_resource_retain_fn)(void *resource);
typedef void (*optics_gfx_frame_resource_release_fn)(void *resource);

typedef struct optics_gfx_frame_foreign_image {
    VkImage image;
    void *resource;
    optics_gfx_frame_resource_release_fn release;
    bool *foreign_owned;
    bool acquired;
    /* Optional one-shot sync_file import for this use of a reusable
     * dma-buf image. Recycled only after the frame-slot fence retires and a
     * successful queue submit proves the temporary payload was consumed. */
    VkSemaphore acquire_semaphore;
    bool acquire_wait_submitted;
} optics_gfx_frame_foreign_image;

typedef struct optics_gfx_per_frame {
    VkCommandPool pool;
    VkCommandBuffer cmd;
    VkCommandBuffer foreign_acquire_cmd;
    /* Pool reset keeps command buffers allocated. Retain each secondary
     * with its owning pool and reuse it after this slot's fence retires. */
    VkCommandBuffer effect_segments[OPTICS_GFX_PLAN_MAX_PASSES];
    VkSemaphore image_acquired; /* binary; signalled by acquire */
    VkFence in_flight;          /* CPU waits here before reuse  */
    VkSemaphore completion_export;
    bool completion_export_pending;

    /* Each frame slot owns a pool. Nested scopes close in stack order. */
    VkQueryPool query_pool;
    uint32_t ts_next;                                       /* next free query in region   */
    uint32_t ts_open_stack[OPTICS_GFX_MAX_TIMESTAMP_DEPTH]; /* scope index stack for end   */
    uint32_t ts_open_top;
    uint32_t ts_ignored_depth;
    uint32_t ts_scope_count;
    optics_gfx_timestamp_scope ts_scopes[OPTICS_GFX_MAX_TIMESTAMPS_PER_FRAME];
    bool ts_was_submitted;
    optics_gfx_timestamp_result ts_results[OPTICS_GFX_MAX_TIMESTAMP_RESULTS];
    uint32_t ts_result_count;
    optics_gfx_upload_timer *upload_timer;

    /* Graphics-queue submission serial of the batch guarded by
     * in_flight; a successful wait on in_flight retires everything up
     * to this serial (see the device retire queue). */
    uint64_t submitted_serial;

    /* Images sampled by this batch. Every image stays retained through the
     * slot fence, so atlas replacement and other mid-frame owner releases
     * cannot invalidate a recorded bindless handle. Imported dma-bufs also
     * carry the optional FOREIGN ownership bookkeeping below. */
    optics_gfx_frame_foreign_image *foreign_images;
    /* Submit-time storage. One extra entry accommodates the window-system
     * image-acquired semaphore before the foreign-image waits. */
    VkSemaphoreSubmitInfo *foreign_waits;
    uint32_t foreign_image_count;
    uint32_t foreign_image_capacity;
} optics_gfx_per_frame;

typedef struct optics_gfx_transient_ring {
    VkBuffer buffer;
    optics_gfx_vk_alloc alloc;
    VkDeviceSize total_size;
    VkDeviceSize per_frame_size;
    uint8_t *mapped;
    VkDeviceAddress device_address;
    optics_gfx_bindless_handle bindless_handle;
    /* Per-frame cursor (bytes used in slot, 0 at frame start). */
    VkDeviceSize cursor[OPTICS_GFX_MAX_FRAMES_IN_FLIGHT];
} optics_gfx_transient_ring;

struct optics_gfx_target {
    atomic_uint ref_count;
    optics_gfx_device *device; /* retained, NULL for pure CPU target */
    VkImage image;
    VkImageView view;
    optics_gfx_vk_alloc alloc;
    VkFormat format;
    uint32_t usage;
    uint32_t width;
    uint32_t height;

    /* Extended fields (ADR-0087) */
    bool is_cpu;
    uint8_t *cpu_buffer;
    size_t cpu_stride;
    bool owns_cpu_buffer;
    bool in_use;
};

/* Bounded damage-rect contract shared by every layer of the damage pipeline.
 * One frame can name at most this many disjoint device-pixel rectangles; a frame
 * that needs more degrades to one rectangle covering the whole extent, never to a
 * truncated list (ADR-0149 decision 3). Sized to the producer (ui reports at
 * most OPTICS_UI_DAMAGE_RECTS_CAPACITY = 64 regions). */
#define OPTICS_GFX_FRAME_DAMAGE_CAPACITY 64u

/* Integer rectangle in physical pixels. Backend-neutral (the Vulkan backend
 * converts it to VkRect2D or VkImageCopy offsets/extents). */
typedef struct optics_gfx_recti {
    int32_t x, y;
    uint32_t w, h;
} optics_gfx_recti;

/* Insert integer rectangle `r` into `out[0..*count)` by subtracting every
 * existing rectangle so the output set is strictly pairwise-disjoint. Returns
 * false if the disjoint decomposition cannot fit in `capacity`. */
static inline bool optics_gfx_append_disjoint_recti(optics_gfx_recti *out, uint32_t *count,
                                                    uint32_t capacity, optics_gfx_recti r) {
    if (!out || capacity == 0 || r.w == 0 || r.h == 0)
        return false;

    enum : uint32_t { WORKLIST_CAP = OPTICS_GFX_FRAME_DAMAGE_CAPACITY * 4u };
    optics_gfx_recti pending[WORKLIST_CAP];
    optics_gfx_recti next[WORKLIST_CAP];
    pending[0] = r;
    uint32_t pending_count = 1;

    const uint32_t existing_count = *count;
    for (uint32_t i = 0; i < existing_count && pending_count > 0; i++) {
        const optics_gfx_recti e = out[i];
        const int32_t ex0 = e.x;
        const int32_t ey0 = e.y;
        const int32_t ex1 = e.x + (int32_t)e.w;
        const int32_t ey1 = e.y + (int32_t)e.h;

        uint32_t next_count = 0;
        for (uint32_t p = 0; p < pending_count; p++) {
            const optics_gfx_recti c = pending[p];
            const int32_t cx0 = c.x;
            const int32_t cy0 = c.y;
            const int32_t cx1 = c.x + (int32_t)c.w;
            const int32_t cy1 = c.y + (int32_t)c.h;

            const int32_t ix0 = cx0 > ex0 ? cx0 : ex0;
            const int32_t iy0 = cy0 > ey0 ? cy0 : ey0;
            const int32_t ix1 = cx1 < ex1 ? cx1 : ex1;
            const int32_t iy1 = cy1 < ey1 ? cy1 : ey1;

            if (!(ix0 < ix1 && iy0 < iy1)) {
                if (next_count >= WORKLIST_CAP)
                    return false;
                next[next_count++] = c;
                continue;
            }
            if (cy0 < iy0) {
                if (next_count >= WORKLIST_CAP)
                    return false;
                next[next_count++] =
                    (optics_gfx_recti){cx0, cy0, (uint32_t)(cx1 - cx0), (uint32_t)(iy0 - cy0)};
            }
            if (iy1 < cy1) {
                if (next_count >= WORKLIST_CAP)
                    return false;
                next[next_count++] =
                    (optics_gfx_recti){cx0, iy1, (uint32_t)(cx1 - cx0), (uint32_t)(cy1 - iy1)};
            }
            if (cx0 < ix0) {
                if (next_count >= WORKLIST_CAP)
                    return false;
                next[next_count++] =
                    (optics_gfx_recti){cx0, iy0, (uint32_t)(ix0 - cx0), (uint32_t)(iy1 - iy0)};
            }
            if (ix1 < cx1) {
                if (next_count >= WORKLIST_CAP)
                    return false;
                next[next_count++] =
                    (optics_gfx_recti){ix1, iy0, (uint32_t)(cx1 - ix1), (uint32_t)(iy1 - iy0)};
            }
        }
        for (uint32_t p = 0; p < next_count; p++)
            pending[p] = next[p];
        pending_count = next_count;
    }

    if (pending_count == 0)
        return true;
    if (*count + pending_count > capacity)
        return false;
    for (uint32_t p = 0; p < pending_count; p++)
        out[(*count)++] = pending[p];
    return true;
}

/* Write-history depth and the never-synchronised sentinel live with the policy
 * that consumes them (ADR-0149); re-exported here so the surface layout below can
 * size its arrays from one definition. */
#define OPTICS_GFX_CONTENT_EPOCH_HISTORY OPTICS_GFX_DAMAGE_HISTORY_DEPTH
#define OPTICS_GFX_CONTENT_EPOCH_NONE OPTICS_GFX_DAMAGE_EPOCH_NONE

typedef struct optics_gfx_frame_damage_set {
    /* Disjoint device-pixel rectangles. The surrounding frame decides what an
     * empty set means: `damage_full` / `repaint_full` carry the whole-extent
     * verdict separately, so "no change" and "everything changed" never share
     * one representation. An over-capacity set degrades to the full flag. */
    optics_gfx_rect rects[OPTICS_GFX_FRAME_DAMAGE_CAPACITY];
    uint32_t count;
} optics_gfx_frame_damage_set;

struct optics_gfx_frame {
    optics_gfx_present_trace *present_trace;
    optics_gfx_surface *surface; /* not retained — surface owns the frame slot */
    uint32_t slot;               /* 0..frames_in_flight-1; matches per_frame[] */
    optics_gfx_frame_state state;
    bool pass_active;        /* true between hardware begin_pass and end_pass */
    bool canvas_pass_active; /* true between deferred canvas begin and end */
    bool readback_requested;
    bool completion_requested;
    /* Exact physical-pixel source region copied when readback_requested is
     * true. Full-frame compatibility requests populate the surface extent. */
    optics_gfx_readback_region readback_region;

    /* ---- ADR-0149 damage-scoped frame -----------------------------------
     *
     * `damage` is the caller's declared change set for this frame, in physical
     * pixels. `damage_full` is its explicit whole-extent verdict; empty with
     * false means "no new damage". `repaint` is the derived answer the caller
     * must paint: history the acquired image missed plus the current damage
     * (windowed content-backed surfaces repair history with an internal copy
     * and report only current damage). `epoch` is the history entry this frame
     * commits at submit; it is what present advances `presented_epoch` to and
     * what an abandoned frame leaves un-presented.
     *
     * The delta is the caller's damage, never a reconstruction from draw calls:
     * an offscreen image also writes the history it missed, and treating those
     * writes as new damage would make first-use Full circulate forever. */
    optics_gfx_frame_damage_set damage;
    bool damage_full;
    optics_gfx_frame_damage_set repaint;
    bool repaint_full;
    bool damage_scope_rejected; /* caller asked for a scope a pass could not honour */
    uint64_t epoch;             /* 0 until submit commits this frame */

    /* Deferred pass plan (ADR-0147). An effect registers a pass instead of
     * recording its dispatches, so work nothing samples is pruned rather
     * than executed. Lives on the frame: fixed arrays plus a bump arena, so
     * the plan costs no allocation and dies with the slot. */
    optics_gfx_plan plan;
    /* RenderPlan IR for this frame's Canvas pass graph (ADR-0089). The
     * direct backend path is still authoritative in 1B-1; this records and
     * validates the target/resource contract before a pass begins. */
    optics_gfx_render_plan render_plan;
};

/* Recorders call this before sampling an image. The first use in a frame
 * retains resource until the frame slot's fence retires. `foreign_owned` is
 * NULL for ordinary images; for imported dma-bufs, optics_gfx_frame_submit prepends
 * a FOREIGN -> graphics acquire when necessary and records the matching
 * graphics -> FOREIGN release after all sampling. */
bool optics_gfx_frame_track_foreign_image(optics_gfx_frame *frame, VkImage image, void *resource,
                                          optics_gfx_frame_resource_retain_fn retain,
                                          optics_gfx_frame_resource_release_fn release,
                                          bool *foreign_owned);
bool optics_gfx_frame_track_resource(optics_gfx_frame *frame, void *resource,
                                     optics_gfx_frame_resource_retain_fn retain,
                                     optics_gfx_frame_resource_release_fn release);
/* Attach a one-shot semaphore to an image already tracked by this frame.
 * Takes ownership of `semaphore` only on success. */
bool optics_gfx_frame_set_foreign_image_acquire(optics_gfx_frame *frame, void *resource,
                                                VkSemaphore semaphore);

/* The frame currently being recorded on this thread, or NULL. A small stack
 * tolerates a host that records several surfaces on one thread. Upload path
 * recording (ADR-0089 1B-2B) uses it to attach an UPLOAD node to the frame the
 * upload belongs to; uploads outside a frame stay frame-independent, which is
 * exactly what optics_gfx_surface_begin_frame's batch flush already guarantees. */
optics_gfx_frame *optics_gfx_frame_current(void);

/* Transition a recording frame out of RECORDING: clears this thread's
 * current-frame entry and decrements the device's recording-frame count.
 * Resize/release call it when they abandon a frame without submit. */
void optics_gfx_frame_leave_recording(optics_gfx_frame *f);

/* Record the managed staging -> image upload as a RenderPlan UPLOAD node.
 * The node states the destination (image, full or sub-rect region) and the
 * staging buffer it reads, and orders itself after any earlier plan writer of
 * the destination. Validated before the copy is recorded; returns an error
 * rather than emitting a write the plan cannot describe. */
optics_gfx_result optics_gfx_frame_plan_upload(optics_gfx_frame *f,
                                               struct optics_gfx_image *destination, int32_t x,
                                               int32_t y, uint32_t width, uint32_t height,
                                               const void *staging);

/* External SYNC_FD semaphore pool used by reusable dma-buf per-frame waits. */
VkSemaphore optics_gfx_dmabuf_acquire_semaphore_take(optics_gfx_device *device);
void optics_gfx_dmabuf_acquire_semaphore_recycle(optics_gfx_device *device, VkSemaphore semaphore);
void optics_gfx_dmabuf_acquire_semaphore_pool_destroy(optics_gfx_device *device);
void optics_gfx_frame_foreign_images_destroy(optics_gfx_surface *surface,
                                             optics_gfx_per_frame *per_frame);

/* Cross-TU bodies shared between the canvas-level
 * optics_gfx_canvas_wait_dmabuf_acquire (src/canvas/dmabuf_acquire.c) and the
 * platform pair src/core/dmabuf.c / dmabuf_stub.c. import_acquire_semaphore
 * imports `fd` as a temporary SYNC_FD payload on a pooled semaphore
 * (OPTICS_GFX_ERROR_UNSUPPORTED from the stub); close_fd releases the caller's
 * sync_file fd after a successful import (no-op off Linux). Keeping the
 * platform fork here leaves the canvas call site free of #ifdef. */
optics_gfx_result optics_gfx_dmabuf_import_acquire_semaphore(optics_gfx_device *d, int fd,
                                                             VkSemaphore *out);
void optics_gfx_dmabuf_close_fd(int fd);

/* ADR-0070: the profile's baked 65³ working-space LUT (R-fastest),
 * or NULL when the profile is parametric-only. */
const float *optics_gfx_icc_profile_lut(const optics_gfx_icc_profile *p, uint32_t *out_size);

/* `image_epoch` sentinel (ADR-0149): this image has never been synchronised
 * with the surface's content image, so the next frame that acquires it must
 * copy the whole extent rather than a write-area union.
 *
 * Defined once, above, in terms of `OPTICS_GFX_DAMAGE_EPOCH_NONE`. A second literal
 * definition here used to shadow it: same value, so nothing broke, but two
 * independent places to change a sentinel that the epoch comparison, the
 * history array sizing and the "never synchronised" test all depend on agreeing
 * on exactly. */

struct optics_gfx_surface {
    atomic_uint ref_count;
    optics_gfx_device *device; /* retained */

    VkSurfaceKHR vk_surface; /* VK_NULL_HANDLE for offscreen surfaces */
    bool owns_vk_surface;    /* true when created from OPTICS_GFX_TYPE_SURFACE_NATIVE_DESC */
    bool vsync;
    bool hdr_preferred;
    bool offscreen; /* ADR-0013: no swapchain, surface-owned images */
    bool readback_supported;
    /* The present mode the swapchain actually uses (ADR-0187). Never a guess:
     * NONE for offscreen surfaces, otherwise the VkPresentModeKHR that was
     * created. */
    optics_gfx_present_mode present_mode;

    VkSwapchainKHR swapchain;
    VkFormat format;
    VkColorSpaceKHR color_space;
    VkExtent2D extent;
    uint32_t image_count;
    uint32_t image_capacity;
    VkImage *images;
    VkImageView *image_views;
    VkImageLayout *image_layouts;
    /* Bindless sampled-image handle per surface image (ADR-0069 canvas
     * LOAD seed); OPTICS_GFX_BINDLESS_INVALID until registered. */
    optics_gfx_bindless_handle *image_bindless;
    /* Exportable offscreen images are released to FOREIGN on export. The host
     * must not let a frame slot be reused until its external consumer has
     * released the dma-buf; begin_frame then records the matching acquire. */
    bool *image_foreign_owned;
    /* Outstanding external image leases per ring slot. begin_frame refuses a
     * slot while this is non-zero; release drops the count back to zero. */
    uint32_t *image_export_leases;
    /* Content epoch the presented pixels of image `i` are up to date with
     * (ADR-0149). `OPTICS_GFX_CONTENT_EPOCH_NONE` means "never synchronised": the
     * image holds nothing this surface's content image would reproduce, so the
     * next frame that acquires it copies the whole extent. */
    uint64_t *image_epoch;
    /* Exportable offscreen images signal one SYNC_FD-capable semaphore per
     * slot. This flag prevents exporting its temporary payload twice before
     * the slot is reacquired and submitted again. */
    bool *image_sync_exported;
    /* Present-wait semaphores are indexed by acquired swapchain image, not by
     * frame slot. Reacquiring an image proves its prior presentation has
     * finished consuming the corresponding semaphore. */
    VkSemaphore *render_finished;
    optics_gfx_vk_alloc *image_allocs; /* offscreen only */
    /* Offscreen dmabuf-export metadata (see ADR-0013 offscreen surface). When
     * offscreen images are created exportable (external-memory + DRM
     * modifier), these record the negotiated modifier so the host can
     * build a matching zwp_linux_buffer_params. exportable == false for
     * windowed surfaces and when the device lacks the needed extensions. */
    bool offscreen_exportable;
#ifdef OPTICS_GFX_HAVE_DMABUF
    int image_memory_fd[OPTICS_GFX_MAX_FRAMES_IN_FLIGHT]; /* owned by the offscreen ring */
#endif
    /* Surface creation was pinned to CPU readback (optics_gfx_surface_readback_desc):
     * never make its offscreen images dma-buf exportable, so read_pixels
     * always works even on a dma-buf-capable device. */
    bool offscreen_require_readback;
    /* Persistent host-visible readback destination. require_readback surfaces
     * fill it every frame; other surfaces allocate and fill it only when the
     * recording frame requests a snapshot. The copy is part of the original
     * graphics command buffer, so readiness is the frame fence and CPU
     * readback needs no second queue submission. */
    optics_gfx_staging_buf *readback_staging;
    /* Region most recently copied into readback_staging. Valid exactly when
     * last_readback_slot != UINT32_MAX. */
    optics_gfx_readback_region last_readback_region;
    uint64_t offscreen_modifier; /* DRM_FORMAT_MOD_* (0 = invalid) */
    uint32_t offscreen_stride;   /* bytes per row of plane 0 */
    /* Optional consumer modifier constraint copied from the surface extension
     * at creation and retained so resize preserves the same contract. */
    uint64_t *offscreen_allowed_modifiers;
    uint32_t offscreen_allowed_modifier_count;
    /* Optional offscreen container constraint copied from
     * optics_gfx_surface_offscreen_format_desc; NULL/0 = transfer-derived
     * defaults. Retained so resize re-negotiates the same contract. */
    optics_gfx_format *offscreen_formats;
    uint32_t offscreen_format_count;
    bool hdr_actual;

    /* ADR-0069: the color space the surface presents in, and the
     * caller's preference list (copied from optics_gfx_surface_color_space_desc;
     * NULL/0 = legacy hdr_preferred mapping). Retained so resize
     * re-negotiates the same contract. */
    optics_gfx_color_space output_color_space;
    optics_gfx_color_space *requested_spaces;
    uint32_t requested_space_count;

    /* What pixels are WRITTEN in (optics_gfx_surface_output_color_desc): the
     * display's actual space on legacy platforms; equals
     * output_color_space when no override was given. The canvas output
     * transform targets this space and the LOAD seed decodes from it. */
    optics_gfx_color_space content_space;
    optics_gfx_color_space output_override; /* valid when has_output_override */
    bool has_output_override;

    /* ADR-0069 HDR presentation (from optics_gfx_surface_hdr_desc).
     * sdr_white_nits == 0 selects the 203 cd/m² default at use sites.
     * hdr_metadata is applied to every (re)created swapchain when
     * hdr_metadata_present and the device has VK_EXT_hdr_metadata. */
    float sdr_white_nits;
    bool hdr_metadata_present;
    VkHdrMetadataEXT hdr_metadata;

    /* Offscreen: slot of the most recently submitted frame, or
     * UINT32_MAX before the first submit. optics_gfx_surface_read_pixels
     * waits on this slot's fence. */
    uint32_t last_submitted_slot;
    /* Slot whose submission most recently copied into readback_staging, or
     * UINT32_MAX when no immutable snapshot is available.
     * `last_readback_completed` latches once that slot's fence retires so
     * reusing the slot for a later non-readback frame never makes the
     * completed capture look pending again. */
    uint32_t last_readback_slot;
    bool last_readback_completed;

    uint32_t frames_in_flight;
    optics_gfx_per_frame frames[OPTICS_GFX_MAX_FRAMES_IN_FLIGHT];
    uint32_t current_frame; /* 0..frames_in_flight-1 */
    uint32_t current_image; /* swapchain image index */

    /* Embedded frame slot returned by optics_gfx_surface_begin_frame so the
     * caller gets a stable pointer without a separate allocation.
     * Surface-owned (not thread-local) so a single thread driving
     * multiple surfaces stays correct. Vulkan permits one in-flight
     * frame per surface, so one slot per surface is enough. */
    struct optics_gfx_frame frame_slot;
    bool frame_active;
    /* Set when a windowed frame fails after acquiring a swapchain image. Such
     * an image/semaphore pair cannot be portably abandoned; resize recreates
     * the swapchain synchronization before recording resumes. */
    bool needs_recreate;

    /* Transient memory ring (host-visible, mapped). */
    optics_gfx_transient_ring transient;

    /* ---- ADR-0149: persistent content image + write-epoch history ------
     *
     * A windowed surface presents a rotation of images. A damage-scoped frame
     * writes only its dirty band, so every image in the rotation must first be
     * brought up to date with the *authoritative* frame. The content image is
     * that authority: one persistent buffer holding the current complete frame,
     * from which each acquired image receives the union of write areas committed
     * since it last presented.
     *
     * Both fields are null/empty on offscreen surfaces, which keep the
     * single-buffer semantics and need no recovery at all. */
    struct {
        VkImage image;
        VkImageView view;
        optics_gfx_vk_alloc alloc;
        optics_gfx_bindless_handle bindless;
        VkImageLayout layout;
        uint32_t width, height;
    } content;
    /* Which frame wrote what, so a reacquired image can be repaired. The policy
     * lives in damage_history.c because the window arithmetic is the part of this
     * mechanism most likely to be wrong, and it is pure — testable without a GPU,
     * which is where it is proven. */
    optics_gfx_damage_history damage_history;
    /* Epoch of the most recent frame that actually reached the display. The
     * difference between this and `damage_history.committed` is the scanout
     * damage: every write the screen has not seen yet, including frames that
     * were submitted and then abandoned before their external flip. */
    uint64_t presented_epoch;
};

optics_gfx_result optics_gfx_transient_ring_init(optics_gfx_transient_ring *r, optics_gfx_device *d,
                                                 VkDeviceSize per_frame);
void optics_gfx_transient_ring_destroy(optics_gfx_transient_ring *r, optics_gfx_device *d);

optics_gfx_result optics_gfx_surface_create_swapchain(optics_gfx_surface *s, uint32_t w,
                                                      uint32_t h);
void optics_gfx_surface_destroy_swapchain(optics_gfx_surface *s);

/* ---- ADR-0149 damage bookkeeping (core/frame.c + core/surface.c) ---------
 *
 * A windowed surface never renders into a swapchain image. It renders into one
 * persistent *content image*, which is a single buffer and therefore
 * accumulates damage-scoped passes exactly like a caller-owned target does;
 * `optics_gfx_surface_sync_content` then copies from it into the acquired image,
 * restricted to the union of write areas committed since that image was last
 * synchronised. Both halves of that are recorded by gfx itself, from the write
 * area of every pass that targets the render image, so a caller cannot
 * under-declare the set by passing a narrow damage scope.
 *
 * `optics_gfx_surface_sync_content` runs from `optics_gfx_frame_submit`, after the last pass
 * and before the command buffer closes: that is the first point at which the
 * frame's full write set is known, and recording the copy there keeps it in the
 * frame's own submission — no second submit, no extra synchronisation object.
 *
 * This is the mechanism ADR-0144 named as its follow-up and explicitly refused
 * to approximate with a per-image flag. */
optics_gfx_result optics_gfx_surface_sync_content(optics_gfx_surface *s, optics_gfx_frame *f);

/* The image and view a frame's default canvas pass renders into: the persistent
 * content image on a windowed surface, the per-slot image on an offscreen one.
 * Accessors rather than direct field reads so the canvas backend and the frame
 * core cannot disagree about which buffer a frame owns. */
VkImage optics_gfx_surface_render_image(const optics_gfx_surface *s);
VkImageView optics_gfx_surface_render_view(const optics_gfx_surface *s);
optics_gfx_bindless_handle optics_gfx_surface_render_bindless(const optics_gfx_surface *s);
VkImageLayout *optics_gfx_surface_render_layout_slot(optics_gfx_surface *s);

struct optics_gfx_sampler;
optics_gfx_device *optics_gfx_sampler_owner(const struct optics_gfx_sampler *sampler);

/* Compile-time guard for #embed-baked SPIR-V byte arrays. */
#define OPTICS_GFX_ASSERT_SPV_SIZE(a)                                                              \
    static_assert((sizeof(a) % sizeof(uint32_t)) == 0 && sizeof(a) >= 20,                          \
                  #a " must be valid 4-byte-aligned SPIR-V")

/* Shared SPIR-V bytecode validation for compute and graphics pipeline factories. */
static inline bool optics_gfx_validate_spirv(const uint32_t *words, size_t count,
                                             const char *stage_name) {
    if (!words || count == 0) {
        OPTICS_GFX_FAILF(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "%s SPIR-V bytecode is null or empty",
                         stage_name);
        return false;
    }
    if (((uintptr_t)words % alignof(uint32_t)) != 0) {
        OPTICS_GFX_FAILF(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                         "%s SPIR-V pointer is not 4-byte aligned", stage_name);
        return false;
    }
    if (count < 5u || words[0] != 0x07230203u) {
        OPTICS_GFX_FAILF(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                         "%s SPIR-V is not a valid SPIR-V module (missing magic/header)",
                         stage_name);
        return false;
    }
    return true;
}

#endif /* OPTICS_GFX_CORE_INTERNAL_H */
