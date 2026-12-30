#ifndef OPTICS_GFX_VULKAN_OBJECTS_H
#define OPTICS_GFX_VULKAN_OBJECTS_H

#include "memory.h"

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
    VkImage image_chroma;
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
 * zombie_park in objects.c). Sized so normal operation — a few frames
 * in flight times the per-frame release churn of pools and atlases —
 * never reaches it; only a frozen watermark (host stops submitting
 * while still releasing, or the GPU is wedged) can, and then the
 * forced full drain is the intended behaviour. */
#define OPTICS_GFX_RETIRE_MAX_PENDING 4096u

/* Graphics submission ordering for the retire queue (bodies in objects.c).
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
    VkImage image_chroma;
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

/* Images and views can belong to wrappers, swapchains or imported storage.
 * Publish only successful handles so all partial cleanup paths are safe.
 * The owner accounts for the resource independently of its raw handles. */
[[nodiscard]] static inline VkResult
optics_gfx_vk_create_image(VkDevice device, const VkImageCreateInfo *info, VkImage *out) {
    VkImage handle;
    VkResult result = vkCreateImage(device, info, nullptr, &handle);
    *out = result == VK_SUCCESS ? handle : VK_NULL_HANDLE;
    return result;
}

[[nodiscard]] static inline VkResult
optics_gfx_vk_create_image_view(VkDevice device, const VkImageViewCreateInfo *info,
                                VkImageView *out) {
    VkImageView handle;
    VkResult result = vkCreateImageView(device, info, nullptr, &handle);
    *out = result == VK_SUCCESS ? handle : VK_NULL_HANDLE;
    return result;
}

/* ------------------------------------------------------------------ */
/*  Vulkan object ledger (ADR-0129, ADR-0197 §6c)                      */
/* ------------------------------------------------------------------ */
/* A factory returns one accounted handle on success, VK_NULL_HANDLE on
 * failure. Destruction accepts a null handle for partial initialization.
 * A parked pipeline remains accounted until the retire queue destroys it. */
[[nodiscard]] VkResult
optics_gfx_vk_create_graphics_pipeline(optics_gfx_device *d,
                                       const VkGraphicsPipelineCreateInfo *info, VkPipeline *out);
[[nodiscard]] VkResult
optics_gfx_vk_create_compute_pipeline(optics_gfx_device *d, const VkComputePipelineCreateInfo *info,
                                      VkPipeline *out);
void optics_gfx_vk_pipeline_object_destroyed(optics_gfx_device *d, VkPipeline pipeline);

[[nodiscard]] VkResult optics_gfx_vk_create_pipeline_layout(optics_gfx_device *d,
                                                            const VkPipelineLayoutCreateInfo *info,
                                                            VkPipelineLayout *out);
void optics_gfx_vk_layout_object_destroyed(optics_gfx_device *d, VkPipelineLayout layout);

[[nodiscard]] VkResult optics_gfx_vk_create_command_pool(optics_gfx_device *d,
                                                         const VkCommandPoolCreateInfo *info,
                                                         VkCommandPool *out);
void optics_gfx_vk_cmd_object_destroyed(optics_gfx_device *d, VkCommandPool pool);

[[nodiscard]] VkResult optics_gfx_vk_create_fence(optics_gfx_device *d,
                                                  const VkFenceCreateInfo *info, VkFence *out);
void optics_gfx_vk_fence_object_destroyed(optics_gfx_device *d, VkFence fence);

[[nodiscard]] VkResult optics_gfx_vk_create_semaphore(optics_gfx_device *d,
                                                      const VkSemaphoreCreateInfo *info,
                                                      VkSemaphore *out);
void optics_gfx_vk_semaphore_object_destroyed(optics_gfx_device *d, VkSemaphore semaphore);

[[nodiscard]] VkResult optics_gfx_vk_create_query_pool(optics_gfx_device *d,
                                                       const VkQueryPoolCreateInfo *info,
                                                       VkQueryPool *out);
void optics_gfx_vk_query_object_destroyed(optics_gfx_device *d, VkQueryPool pool);

[[nodiscard]] VkResult optics_gfx_vk_create_swapchain(optics_gfx_device *d,
                                                      const VkSwapchainCreateInfoKHR *info,
                                                      VkSwapchainKHR *out);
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

/* vkDeviceWaitIdle serialised against concurrent queue submissions via
 * queue_lock. Every wait-idle in the library must go through this helper
 * (see the queue_lock comment in optics_gfx_device). */
VkResult optics_gfx_vk_wait_idle(optics_gfx_device *d, uint64_t *completed);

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

#endif /* OPTICS_GFX_VULKAN_OBJECTS_H */
