#ifndef OPTICS_GFX_VULKAN_FRAME_H
#define OPTICS_GFX_VULKAN_FRAME_H

#include "../core/damage_history.h"
#include "../core/damage_rect.h"
#include "device.h"
#include "plan.h"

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
    /* On cancellation a retained target returns to its pre-recording layout. */
    VkImageLayout *target_layout;
    VkImageLayout initial_layout;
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

/* Write-history depth and the never-synchronised sentinel live with the policy
 * that consumes them (ADR-0149); re-exported here so the surface layout below can
 * size its arrays from one definition. */
#define OPTICS_GFX_CONTENT_EPOCH_HISTORY OPTICS_GFX_DAMAGE_HISTORY_DEPTH
#define OPTICS_GFX_CONTENT_EPOCH_NONE OPTICS_GFX_DAMAGE_EPOCH_NONE

struct optics_gfx_frame {
    optics_gfx_present_trace *present_trace;
    optics_gfx_surface *surface; /* not retained — surface owns the frame slot */
    uint32_t slot;               /* 0..frames_in_flight-1; matches per_frame[] */
    optics_gfx_frame_state state;
    optics_gfx_result target_error; /* First failure of the void prepare_target command. */
    bool pass_active;               /* true between hardware begin_pass and end_pass */
    bool canvas_pass_active;        /* true between deferred canvas begin and end */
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
[[nodiscard]] optics_gfx_result optics_gfx_frame_track_image_target(optics_gfx_frame *frame,
                                                                    optics_gfx_image *target);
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
void optics_gfx_frame_leave_recording(optics_gfx_frame *f, bool submitted);

/* Record the managed staging -> image upload as a RenderPlan UPLOAD node.
 * The node states the destination (image, full or sub-rect region) and the
 * staging buffer it reads, and orders itself after any earlier plan writer of
 * the destination. Validated before the copy is recorded; returns an error
 * rather than emitting a write the plan cannot describe. */
optics_gfx_result optics_gfx_frame_plan_upload(optics_gfx_frame *f,
                                               struct optics_gfx_image *destination, int32_t x,
                                               int32_t y, uint32_t width, uint32_t height,
                                               const void *staging);

void optics_gfx_frame_foreign_images_destroy(optics_gfx_surface *surface,
                                             optics_gfx_per_frame *per_frame);

/* Shared by canvas/dmabuf_acquire.c and vulkan/dmabuf.c on Linux. */
optics_gfx_result optics_gfx_dmabuf_import_acquire_semaphore(optics_gfx_device *d, int fd,
                                                             VkSemaphore *out);
void optics_gfx_dmabuf_close_fd(int fd);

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
    VkSurfaceTransformFlagBitsKHR pre_transform;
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

    /* ADR-0069: negotiated presentation space and the caller's preference
     * list, copied for renegotiation on resize. */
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
    bool acquire_suboptimal;
    /* A failed acquisition, submission or presentation can invalidate the
     * image/semaphore pair or the native surface itself. Block further
     * acquisitions until a new swapchain or surface has been created. */
    optics_gfx_result wsi_error;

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

/* ---- ADR-0149 damage bookkeeping (frame.c + surface.c) ---------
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

#endif /* OPTICS_GFX_VULKAN_FRAME_H */
