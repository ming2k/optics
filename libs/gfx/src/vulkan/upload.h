#ifndef OPTICS_GFX_VULKAN_UPLOAD_H
#define OPTICS_GFX_VULKAN_UPLOAD_H

#include "memory.h"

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

/* A batch may outlive a cancelled frame, including its surface.
 * Slot and batch fences therefore own independent references. */
#define OPTICS_GFX_UPLOAD_BATCH_MAX_IMAGES 64u
#define OPTICS_GFX_IMAGE_SHADER_STAGES                                                             \
    (VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT)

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
                                       * freed on recycle (see optics_gfx_vk_recycle_transient_cmd) */
    VkCommandBuffer pool2_cmd;        /* same for `pool2` */
    VkSemaphore sem;                  /* QFOT handoff semaphore; usually NULL */
    optics_gfx_staging_buf *stagings; /* returned to the staging cache on recycle */
    uint64_t serial;                  /* graphics submission serial; 0 for non-graphics batches */
    bool compute;                     /* bounded compute submissions share the same fence sweep */
    struct optics_gfx_upload_pending *next;
} optics_gfx_upload_pending;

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
/* Takes ownership of pool and cmd on successful submission only. */
[[nodiscard]] VkResult optics_gfx_vk_submit_compute(optics_gfx_device *d, VkCommandPool pool,
                                                    VkCommandBuffer cmd);
/* Park a pending upload batch and tag each pool with its queue family
 * so the recycle path returns it to the transient pool cache instead of
 * destroying it. Pass UINT32_MAX for an unknown/unused family.
 * pool_cmd/pool2_cmd are the command buffers allocated from the pools
 * (VK_NULL_HANDLE when none); the recycle path frees them before the
 * pools return to the cache, because a reset pool keeps its allocated
 * command buffers alive and re-allocation then grows driver memory
 * without bound on some drivers (see optics_gfx_vk_recycle_transient_cmd). */
void optics_gfx_vk_upload_pending_park_families(optics_gfx_device *d, VkFence fence,
                                                VkCommandPool pool, uint32_t pool_family,
                                                VkCommandBuffer pool_cmd, VkCommandPool pool2,
                                                uint32_t pool2_family, VkCommandBuffer pool2_cmd,
                                                VkSemaphore sem, optics_gfx_staging_buf *stagings,
                                                uint64_t serial);

/* Upload batch internals (public entry points are optics_gfx_uploads_begin /
 * optics_gfx_uploads_flush). Upload helpers record into the batch while
 * d->upload_batch_open (guarded by upload_lock). */
[[nodiscard]] VkResult optics_gfx_vk_ensure_batch_cmd(optics_gfx_device *d);
void optics_gfx_vk_flush_batch_images(optics_gfx_device *d);
void optics_gfx_vk_upload_pending_sweep(optics_gfx_device *d);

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

/* Shared command-pool lifecycle. Never recycle an in-flight submission. */
[[nodiscard]] optics_gfx_result optics_gfx_vk_submit_result(VkResult vr);
void optics_gfx_vk_recycle_transient_cmd(optics_gfx_device *d, VkCommandPool pool, uint32_t family,
                                         VkCommandBuffer cmd);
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

#endif /* OPTICS_GFX_VULKAN_UPLOAD_H */
