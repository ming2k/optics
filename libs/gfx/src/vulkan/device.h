#ifndef OPTICS_GFX_VULKAN_DEVICE_H
#define OPTICS_GFX_VULKAN_DEVICE_H

#include "../core/internal.h"
#include "../core/observe_internal.h"
#include "objects.h"
#include "upload.h"
#include <optics/gfx/profile.h>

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
    uint32_t guaranteed;  /* fallback if the preferred set layout is unsupported */
    uint32_t free_top;    /* count of indices currently free */
    uint32_t *free_stack; /* indices available for allocation */
    /* Occupancy bitmap, one bit per slot, 1 = live (ADR-0131). The free
     * stack alone cannot detect a duplicated release: pushing an already
     * free slot leaves the stack non-full, so the old guard passed and the
     * heap then handed the same index to two resources. Capacity bits at
     * default sizes is 3 KiB per device; the alternatives are either a
     * shader-visible ABI break (generational handles) or silent aliasing. */
    uint64_t *allocated;
    uint64_t *retiring; /* subset of allocated, owned by the retire queue */
    uint32_t live;      /* popcount of `allocated`; counted under the heap lock */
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
    bool sampler_anisotropy_enabled;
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
    PFN_vkGetSemaphoreFdKHR pfn_get_semaphore_fd; /* only with external semaphore FD support */

    VkPhysicalDevice physical_device;
    VkPhysicalDeviceProperties props;
    VkPhysicalDeviceMemoryProperties mem_props;

    VkDevice device;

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

    /* Held by live indexed textures. module_state_lock protects the page
     * list and its free slots, never descriptor updates or GPU work. */
    struct optics_gfx_vk_texture_page *indexed_pages;
};

/* The public factory uses just the bindless set. Indexed passes can add
 * per-instance attributes, a sampled depth map and a depth-only pass. */
typedef struct optics_gfx_vk_pipeline_bindings {
    VkDescriptorSetLayout layouts[2];
    uint32_t layout_count;
    const optics_gfx_vertex_binding *instances;
    bool depth_only;
} optics_gfx_vk_pipeline_bindings;

optics_gfx_result optics_gfx_vk_pipeline_with_bindings(
    optics_gfx_device *d, const optics_gfx_graphics_pipeline_desc *desc,
    const optics_gfx_vk_pipeline_bindings *bindings, optics_gfx_graphics_pipeline **out);
optics_gfx_result optics_gfx_vk_target_create(optics_gfx_device *d,
                                              const optics_gfx_target_desc *desc, bool sampled,
                                              optics_gfx_target **out);

optics_gfx_result optics_gfx_bindless_heap_init(optics_gfx_device *d);
void optics_gfx_bindless_heap_destroy(optics_gfx_device *d);
void optics_gfx_vk_bindless_reclaim(optics_gfx_device *d, optics_gfx_bindless_handle h);

optics_gfx_result optics_gfx_vk_bindless_register_raw_buffer(optics_gfx_device *d, VkBuffer buffer,
                                                             VkDeviceSize offset,
                                                             VkDeviceSize range,
                                                             optics_gfx_bindless_handle *out);

/* External SYNC_FD semaphore pool used by reusable dma-buf per-frame waits. */
void optics_gfx_dmabuf_acquire_semaphore_recycle(optics_gfx_device *device, VkSemaphore semaphore);
void optics_gfx_dmabuf_acquire_semaphore_pool_destroy(optics_gfx_device *device);

struct optics_gfx_sampler;
optics_gfx_device *optics_gfx_sampler_owner(const struct optics_gfx_sampler *sampler);

#endif /* OPTICS_GFX_VULKAN_DEVICE_H */
