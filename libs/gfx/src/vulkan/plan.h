/*
 * plan.h — the frame's deferred pass plan (ADR-0147).
 *
 * Recording an effect used to mean recording its compute dispatches, in
 * order, into the frame's main command buffer. That made every effect call
 * unconditional GPU work: the engine had no way to know that nothing would
 * ever sample the result, because the sample is emitted later by an
 * unrelated module — or never.
 *
 * A pass is now *registered* instead of recorded. Registration is pure
 * bookkeeping: the caller receives its output image handle immediately and
 * every input/output is retained by the frame exactly as before. Dispatches
 * are built into a secondary command buffer only when a consumer requires
 * the output, and only passes that reached a consumer are ever executed.
 *
 * The ordering rule is one sentence: **build on require, execute on flush,
 * and flush only at a pass boundary.** Vulkan forbids compute inside a
 * render pass, so a boundary is the only place a secondary may be executed;
 * it is also, by construction, before any later pass can sample the result.
 * A consumer that needs the pixels while it records its own compute (a
 * material filter) calls optics_gfx_frame_materialize_image, which requires and
 * flushes at its own boundary — so the producer is always ahead of the
 * consumer in the command stream.
 *
 * Pruning is decided by absence of readers, never by a heuristic: a pass no
 * consumer required cannot affect a presented pixel, so its body is never
 * built and its secondary never executed. Nothing is allocated for it beyond
 * the slot record itself.
 *
 * Everything lives on the frame: fixed-capacity pass slots plus a bump arena
 * for parameters, with secondaries coming from the frame slot's own command
 * pool (reset by begin_frame after that slot's fence was waited). No heap
 * allocation and no graph compilation on the hot path.
 */
#ifndef OPTICS_GFX_CORE_PLAN_H
#define OPTICS_GFX_CORE_PLAN_H

#include <stdalign.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan.h>

#include "../core/render_plan.h"

struct optics_gfx_image;
struct optics_gfx_per_frame;

/* Deferred passes one frame can hold. Effects compose in ones and twos per
 * surface (a backdrop capture blur, then a custom effect that samples it); the
 * ceiling exists so the plan is a fixed array rather than a growable one. */
#define OPTICS_GFX_PLAN_MAX_PASSES 64u

/* Images one pass may declare as read / written. */
#define OPTICS_GFX_PLAN_MAX_PASS_INPUTS 8u
#define OPTICS_GFX_PLAN_MAX_PASS_OUTPUTS 2u

/* Bump arena for pass parameters, paid once per frame. Sized for the largest
 * descriptor a pass copies (a layered backdrop: 16 base plates plus 64 glass
 * groups) with headroom. */
#define OPTICS_GFX_PLAN_ARENA_BYTES (48u * 1024u)

/* Generational pass token (ADR-0147).
 *
 * Carrying the epoch prevents ABA aliasing across frame slot recycling: a
 * token from 3 frames ago (same slot index, same pass array address) carries
 * an older epoch and is rejected as stale rather than silently aliasing this
 * frame's pass. */
struct optics_gfx_deferred_token {
    uint32_t pass_index;
    uint64_t epoch;
};

/* Builds the pass's dispatches into its own command buffer. Must leave every
 * output readable by a compute sampling stage; barriers land in the same
 * submission, so the caller needs no extra synchronisation. */
typedef void (*optics_gfx_plan_record_fn)(void *params, VkCommandBuffer cmd);

/* What the caller hands to optics_gfx_plan_register. */
typedef struct optics_gfx_plan_pass_desc {
    optics_gfx_plan_record_fn record;
    void *params;      /* lives in the plan arena (optics_gfx_plan_alloc_params) */
    const char *label; /* debug label for the frame's pass scope */

    /* Images this pass reads, each with the explicit token of the pass that
     * writes it (nullptr for an image no pass produces). The token is stated
     * rather than inferred from the image pointer so a pass can order itself
     * after an unrelated pass, and so two passes writing one image cannot
     * silently claim each other's output. */
    struct optics_gfx_image *inputs[OPTICS_GFX_PLAN_MAX_PASS_INPUTS];
    const struct optics_gfx_deferred_token *input_tokens[OPTICS_GFX_PLAN_MAX_PASS_INPUTS];
    uint32_t input_count;

    struct optics_gfx_image *outputs[OPTICS_GFX_PLAN_MAX_PASS_OUTPUTS];
    uint32_t output_count;
} optics_gfx_plan_pass_desc;

typedef struct optics_gfx_plan {
    struct optics_gfx_render_plan *render_plan;
    struct optics_gfx_deferred_token tokens[OPTICS_GFX_RENDER_PLAN_MAX_NODES];
    uint32_t pass_count;
    uint64_t epoch;

    struct optics_gfx_device *device; /* for debug labels; not retained */
    VkDevice vk_device;
    struct optics_gfx_per_frame *slot;
    uint32_t segments_used;

    alignas(16) unsigned char arena[OPTICS_GFX_PLAN_ARENA_BYTES];
    size_t arena_used;

    uint32_t executed_total; /* read by optics_gfx_frame_plan_stats */
    uint32_t fallback_total; /* passes that fell back to eager execution */
} optics_gfx_plan;

/* Empty the plan and adopt the frame slot's command pool. Called by
 * begin_frame after that slot's fence was waited and its pool reset, so no
 * secondary the previous plan allocated is still executing. */
void optics_gfx_plan_reset(optics_gfx_plan *p, struct optics_gfx_render_plan *render_plan,
                           struct optics_gfx_device *device, struct optics_gfx_per_frame *slot);

/* Discard unsubmitted work and retire outstanding deferred writes. */
void optics_gfx_plan_destroy(optics_gfx_plan *p);

/* Copy pass parameters out of caller stack memory into the plan's arena.
 * Returns nullptr when the arena is exhausted, so the caller can fall back
 * to recording eagerly instead of registering a pass it cannot rebuild. */
void *optics_gfx_plan_alloc_params(optics_gfx_plan *p, size_t bytes, size_t alignment);

/* Register a pass and return its index, or UINT32_MAX when the plan is full.
 * Nothing touches the command buffer here: the body is built on require. */
uint32_t optics_gfx_plan_register(optics_gfx_plan *p, const optics_gfx_plan_pass_desc *desc);

/* optics_gfx_render_plan_validate that, on rejection, leaves the rule and
 * the nodes it names (index and label) in the thread's last-error slot. Every
 * gfx call site that gates on the plan uses this, so a rejected pass is never
 * a bare INVALID_STATE. */
optics_gfx_result optics_gfx_render_plan_validate_reported(const optics_gfx_render_plan *plan);

/* A pass is about to overwrite the image `handle`. Every deferred pass that
 * reads it and has not executed yet is required now, so the flush at this
 * boundary runs it against the contents it was registered to read. Without
 * this a pass materialized after the overwrite would read the new pixels:
 * deferral would change the result, which pruning must never do. */
void optics_gfx_plan_require_readers(optics_gfx_plan *p, const void *handle);

/* Mark a pass required by index without sampling anything — the seam for a host
 * that consumes an output by drawing it. Idempotent. */
void optics_gfx_plan_require_index(optics_gfx_plan *p, uint32_t index);

/* Translate a pass index into the opaque token handed to callers, and back.
 * The token *is* the slot address, so no side table is needed and a stale token
 * from a previous frame cannot silently address a different pass. */
struct optics_gfx_deferred_token *optics_gfx_plan_token(optics_gfx_plan *p, uint32_t index);
uint32_t optics_gfx_plan_token_index(const optics_gfx_plan *p,
                                     const struct optics_gfx_deferred_token *token);

/* Mark every producer `image` depends on as required and build their bodies.
 * Idempotent. Returns false only when a required pass could not be built.
 * Does not execute: execution belongs to optics_gfx_plan_flush, at a boundary. */
bool optics_gfx_plan_require_image(optics_gfx_plan *p, struct optics_gfx_image *image);

/* True when `image` is a registered pass output that has not been executed
 * yet. Draw paths use it to reject sampling an unwritten image rather than
 * presenting stale or blank pixels. */
bool optics_gfx_plan_image_pending(const optics_gfx_plan *p, const struct optics_gfx_image *image);

/* Execute every required, built, not-yet-executed pass in registration order
 * at the given boundary. Idempotent, so repeated flushes cost one array
 * scan. Must be called with no render pass active. */
void optics_gfx_plan_flush(optics_gfx_plan *p, VkCommandBuffer cmd);

/* Flush, then count the passes that never reached a consumer. Returns the
 * number pruned this frame. Called at submit, after the last boundary. */
uint32_t optics_gfx_plan_finalize(optics_gfx_plan *p, VkCommandBuffer cmd);

#endif /* OPTICS_GFX_CORE_PLAN_H */
