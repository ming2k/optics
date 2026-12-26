#ifndef OPTICS_GFX_VULKAN_MEMORY_H
#define OPTICS_GFX_VULKAN_MEMORY_H

#include "../core/platform.h"
#include <optics/gfx/vulkan.h>
#include <stdatomic.h>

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
    VkDeviceSize size;          /* Exact dedicated size or padded pool range. */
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

optics_gfx_result optics_gfx_transient_ring_init(optics_gfx_transient_ring *r, optics_gfx_device *d,
                                                 VkDeviceSize per_frame);
void optics_gfx_transient_ring_destroy(optics_gfx_transient_ring *r, optics_gfx_device *d);

#endif /* OPTICS_GFX_VULKAN_MEMORY_H */
