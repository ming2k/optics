#include "render_plan.h"

#include <math.h>
#include <string.h>

static bool region_valid(const optics_gfx_render_region *region) {
    if (region->full)
        return true;
    if (region->count == 0 || region->count > OPTICS_GFX_RENDER_PLAN_MAX_REGION_RECTS)
        return false;
    for (uint32_t i = 0; i < region->count; ++i) {
        const optics_gfx_rect *r = &region->rects[i];
        if (!isfinite(r->x) || !isfinite(r->y) || !isfinite(r->w) || !isfinite(r->h) || r->w < 0 ||
            r->h < 0)
            return false;
    }
    return true;
}

static bool target_valid(const optics_gfx_render_target *t) {
    if (!t || t->width == 0 || t->height == 0 || !isfinite(t->scale) || t->scale <= 0.0f)
        return false;
    if (t->format == OPTICS_GFX_FORMAT_UNDEFINED)
        return false;
    if (t->sample_count == 0 || (t->sample_count & (t->sample_count - 1u)) != 0 ||
        t->sample_count > 64)
        return false;
    return true;
}

static bool same_resource(const optics_gfx_render_resource *a,
                          const optics_gfx_render_resource *b) {
    return a->kind == b->kind && a->handle == b->handle && a->version == b->version;
}

static bool is_writer(optics_gfx_render_access_mode m) {
    return m == OPTICS_GFX_RENDER_ACCESS_WRITE || m == OPTICS_GFX_RENDER_ACCESS_READ_WRITE;
}
static bool is_reader(optics_gfx_render_access_mode m) {
    return m == OPTICS_GFX_RENDER_ACCESS_READ || m == OPTICS_GFX_RENDER_ACCESS_READ_WRITE;
}

/* One validation can see hundreds of independent texture uploads. Index
 * writers by handle, then compare the full identity on every bucket hit.
 * Links use access index + 1 so only the bucket heads need initialization.
 * Reverse insertion preserves the first offending pair in plan order. */
#define WRITER_BUCKETS 256u
static_assert(OPTICS_GFX_RENDER_PLAN_MAX_ACCESSES <= UINT16_MAX);
typedef struct writer_index {
    uint16_t head[WRITER_BUCKETS];
    uint16_t next[OPTICS_GFX_RENDER_PLAN_MAX_ACCESSES];
    uint8_t node[OPTICS_GFX_RENDER_PLAN_MAX_ACCESSES];
} writer_index;

static uint32_t writer_bucket(const optics_gfx_render_resource *resource) {
    uintptr_t key = (uintptr_t)resource->handle;
    return (key ^ (key >> 8) ^ (key >> 16)) % WRITER_BUCKETS;
}

static void index_writers(const optics_gfx_render_plan *plan, writer_index *writers) {
    memset(writers->head, 0, sizeof(writers->head));
    for (uint32_t i = plan->node_count; i-- > 0;) {
        const optics_gfx_render_node *n = &plan->nodes[i];
        for (uint32_t a = n->access_count; a-- > 0;) {
            uint32_t slot = n->access_begin + a;
            const optics_gfx_render_access *access = &plan->accesses[slot];
            if (!is_writer(access->mode))
                continue;
            uint32_t bucket = writer_bucket(&access->resource);
            writers->node[slot] = (uint8_t)i;
            writers->next[slot] = writers->head[bucket];
            writers->head[bucket] = (uint16_t)(slot + 1);
        }
    }
}

/* Build reachability once per validation. A Canvas can sample every upload
 * in a batch, so walking the graph afresh for each hazard is expensive.
 * Direct edges double as the duplicate check before expansion. */
enum : uint32_t { DEP_WORDS = (OPTICS_GFX_RENDER_PLAN_MAX_NODES + 63u) / 64u };
typedef struct dependency_set {
    uint64_t bits[DEP_WORDS];
} dependency_set;

static bool depends_on(const dependency_set *set, uint32_t target) {
    return (set->bits[target / 64] & (UINT64_C(1) << (target % 64))) != 0;
}

enum visit_state : uint8_t { UNSEEN, ACTIVE, COMPLETE };

static bool expand_dependencies(const optics_gfx_render_plan *plan, uint32_t i,
                                dependency_set *sets, enum visit_state *state,
                                optics_gfx_render_plan_issue *issue) {
    state[i] = ACTIVE;
    const optics_gfx_render_node *node = &plan->nodes[i];
    for (uint32_t d = 0; d < node->dependency_count; ++d) {
        uint32_t dep = node->dependencies[d];
        if (!plan->nodes[dep].dependency_count)
            continue;
        if (state[dep] == ACTIVE) {
            if (issue)
                *issue = (optics_gfx_render_plan_issue){
                    .rule = "dependency cycle", .node = i, .other = dep};
            return false;
        }
        if (state[dep] == UNSEEN && !expand_dependencies(plan, dep, sets, state, issue))
            return false;
        for (uint32_t w = 0; w < DEP_WORDS; ++w)
            sets[i].bits[w] |= sets[dep].bits[w];
    }
    state[i] = COMPLETE;
    return true;
}

#define PLAN_REJECT(code, why, a, b)                                                               \
    do {                                                                                           \
        if (issue)                                                                                 \
            *issue = (optics_gfx_render_plan_issue){.rule = (why), .node = (a), .other = (b)};     \
        return (code);                                                                             \
    } while (0)

optics_gfx_result optics_gfx_render_plan_check(const optics_gfx_render_plan *plan,
                                               optics_gfx_render_plan_issue *issue) {
    if (issue)
        *issue = (optics_gfx_render_plan_issue){
            .rule = nullptr, .node = UINT32_MAX, .other = UINT32_MAX};
    if (!plan || !target_valid(&plan->target))
        PLAN_REJECT(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "invalid render target contract", UINT32_MAX,
                    UINT32_MAX);
    if (plan->node_count > OPTICS_GFX_RENDER_PLAN_MAX_NODES)
        PLAN_REJECT(OPTICS_GFX_ERROR_OUT_OF_RANGE, "too many nodes", UINT32_MAX, UINT32_MAX);

    dependency_set deps[OPTICS_GFX_RENDER_PLAN_MAX_NODES];
    enum visit_state state[OPTICS_GFX_RENDER_PLAN_MAX_NODES];
    uint32_t used = 0;
    size_t total_transient = 0;
    for (uint32_t i = 0; i < plan->node_count; ++i) {
        const optics_gfx_render_node *n = &plan->nodes[i];
        if (n->kind < OPTICS_GFX_RENDER_NODE_UPLOAD || n->kind > OPTICS_GFX_RENDER_NODE_OUTPUT ||
            n->access_begin != used ||
            n->access_count > OPTICS_GFX_RENDER_PLAN_MAX_ACCESSES - used ||
            n->dependency_count > OPTICS_GFX_RENDER_PLAN_MAX_DEPENDENCIES)
            PLAN_REJECT(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "malformed node", i, UINT32_MAX);
        used += n->access_count;
        if ((n->required_capabilities & ~plan->target.capabilities) != 0)
            PLAN_REJECT(OPTICS_GFX_ERROR_UNSUPPORTED, "node needs a capability the target lacks", i,
                        UINT32_MAX);
        if (n->transient_bytes > SIZE_MAX - total_transient)
            PLAN_REJECT(OPTICS_GFX_ERROR_OUT_OF_RANGE, "transient budget overflow", i, UINT32_MAX);
        total_transient += n->transient_bytes;
        for (uint32_t a = 0; a < n->access_count; ++a) {
            const optics_gfx_render_access *access = optics_gfx_render_plan_access(plan, n, a);
            if (access->resource.kind != OPTICS_GFX_RENDER_RESOURCE_IMAGE &&
                access->resource.kind != OPTICS_GFX_RENDER_RESOURCE_BUFFER)
                PLAN_REJECT(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                            "access names an unknown resource kind", i, UINT32_MAX);
            if (!access->resource.handle || !region_valid(&access->region))
                PLAN_REJECT(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                            "access has no handle or a bad region", i, UINT32_MAX);
            if (access->mode < OPTICS_GFX_RENDER_ACCESS_READ ||
                access->mode > OPTICS_GFX_RENDER_ACCESS_READ_WRITE)
                PLAN_REJECT(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "access has an unknown mode", i,
                            UINT32_MAX);
        }
        deps[i] = (dependency_set){};
        state[i] = n->dependency_count ? UNSEEN : COMPLETE;
        for (uint32_t d = 0; d < n->dependency_count; ++d) {
            uint32_t dep = n->dependencies[d];
            if (dep >= plan->node_count || dep == i)
                PLAN_REJECT(OPTICS_GFX_ERROR_INVALID_STATE, "dependency out of range or on itself",
                            i, dep);
            if (depends_on(&deps[i], dep))
                PLAN_REJECT(OPTICS_GFX_ERROR_INVALID_STATE, "duplicate dependency", i, dep);
            deps[i].bits[dep / 64] |= UINT64_C(1) << (dep % 64);
        }
    }
    if (plan->target.transient_budget_bytes &&
        total_transient > plan->target.transient_budget_bytes)
        PLAN_REJECT(OPTICS_GFX_ERROR_OUT_OF_RANGE, "transient budget exceeded", UINT32_MAX,
                    UINT32_MAX);

    for (uint32_t i = 0; i < plan->node_count; ++i)
        if (state[i] == UNSEEN && !expand_dependencies(plan, i, deps, state, issue))
            return OPTICS_GFX_ERROR_INVALID_STATE;

    writer_index writers;
    index_writers(plan, &writers);

    /* Cycle detection and ordering:
     *   - a reader and a writer of one version need a dependency path in one
     *     direction or the other: the reader after the writer consumes it
     *     (read-after-write), the writer after the reader overwrites it only
     *     once the read is done (write-after-read). With neither path the
     *     pair is unordered;
     *   - two writers of one version need an ordering path;
     *   - a cycle is a dependency path back to itself.
     *
     * The reader-writer rule used to demand a path from every reader to every
     * writer. That rejected any image a later pass overwrote after an effect
     * had read it — a scratch image reused across effects in one frame — even
     * though the overwrite was ordered after the read. */
    for (uint32_t i = 0; i < plan->node_count; ++i) {
        for (uint32_t a = 0; a < plan->nodes[i].access_count; ++a) {
            const optics_gfx_render_access *read =
                optics_gfx_render_plan_access(plan, &plan->nodes[i], a);
            if (!is_reader(read->mode))
                continue;
            for (uint16_t link = writers.head[writer_bucket(&read->resource)]; link;
                 link = writers.next[link - 1]) {
                uint32_t j = writers.node[link - 1];
                const optics_gfx_render_access *write = &plan->accesses[link - 1];
                if (j == i || !same_resource(&read->resource, &write->resource))
                    continue;
                if (depends_on(&deps[i], j))
                    continue;
                if (!depends_on(&deps[j], i))
                    PLAN_REJECT(OPTICS_GFX_ERROR_INVALID_STATE,
                                "read and write of one image are unordered", i, j);
            }
        }
    }
    for (uint32_t i = 0; i < plan->node_count; ++i) {
        for (uint32_t a = 0; a < plan->nodes[i].access_count; ++a) {
            const optics_gfx_render_access *wa =
                optics_gfx_render_plan_access(plan, &plan->nodes[i], a);
            if (!is_writer(wa->mode))
                continue;
            for (uint16_t link = writers.head[writer_bucket(&wa->resource)]; link;
                 link = writers.next[link - 1]) {
                uint32_t j = writers.node[link - 1];
                const optics_gfx_render_access *wb = &plan->accesses[link - 1];
                if (j <= i || !same_resource(&wa->resource, &wb->resource))
                    continue;
                if (!depends_on(&deps[j], i))
                    PLAN_REJECT(OPTICS_GFX_ERROR_INVALID_STATE,
                                "two writes of one image are unordered", j, i);
            }
        }
    }
    return OPTICS_GFX_OK;
}

#undef PLAN_REJECT

optics_gfx_result optics_gfx_render_plan_validate(const optics_gfx_render_plan *plan) {
    return optics_gfx_render_plan_check(plan, nullptr);
}

void optics_gfx_render_plan_init(optics_gfx_render_plan *plan,
                                 const optics_gfx_render_target *target) {
    if (!plan)
        return;
    plan->node_count = 0;
    plan->indexed = false;
    plan->target = target ? *target : (optics_gfx_render_target){};
}

/* Derive the high water mark from the last live node so rejecting an
 * appended node also releases its slice when node_count rolls back. */
static uint32_t access_end(const optics_gfx_render_plan *plan) {
    if (!plan->node_count)
        return 0;
    const optics_gfx_render_node *last = &plan->nodes[plan->node_count - 1];
    return last->access_begin + last->access_count;
}

optics_gfx_result optics_gfx_render_plan_add_node(optics_gfx_render_plan *plan,
                                                  const optics_gfx_render_node_desc *desc,
                                                  uint32_t *out_index) {
    if (!plan || !desc)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (plan->node_count >= OPTICS_GFX_RENDER_PLAN_MAX_NODES)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    uint32_t begin = access_end(plan);
    if (begin > OPTICS_GFX_RENDER_PLAN_MAX_ACCESSES ||
        desc->access_count > OPTICS_GFX_RENDER_PLAN_MAX_ACCESSES - begin ||
        desc->effect.output_count > 2u ||
        desc->dependency_count > OPTICS_GFX_RENDER_PLAN_MAX_DEPENDENCIES ||
        (desc->access_count && !desc->accesses) || (desc->dependency_count && !desc->dependencies))
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    optics_gfx_render_node *node = &plan->nodes[plan->node_count];
    memset(node, 0, sizeof(*node));
    node->kind = desc->kind;
    node->label = desc->label;
    node->transient_bytes = desc->transient_bytes;
    node->required_capabilities = desc->required_capabilities;
    node->effect_record = desc->effect.record;
    node->effect_params = desc->effect.params;
    node->effect_output_count = desc->effect.output_count;
    if (node->effect_output_count)
        memcpy(node->effect_outputs, desc->effect.outputs,
               (size_t)node->effect_output_count * sizeof(*node->effect_outputs));
    node->access_begin = begin;
    node->access_count = desc->access_count;
    if (node->access_count)
        memcpy(&plan->accesses[begin], desc->accesses,
               (size_t)node->access_count * sizeof(*desc->accesses));
    node->dependency_count = desc->dependency_count;
    for (uint32_t i = 0; i < node->dependency_count; ++i) {
        if (desc->dependencies[i] >= OPTICS_GFX_RENDER_PLAN_MAX_NODES)
            return OPTICS_GFX_ERROR_OUT_OF_RANGE;
        node->dependencies[i] = (uint8_t)desc->dependencies[i];
    }
    if (out_index)
        *out_index = plan->node_count;
    plan->node_count++;
    return OPTICS_GFX_OK;
}

uint32_t optics_gfx_render_plan_last_writer(const optics_gfx_render_plan *plan,
                                            const void *handle) {
    if (!plan || !handle)
        return UINT32_MAX;
    for (uint32_t i = plan->node_count; i-- > 0;) {
        const optics_gfx_render_node *node = &plan->nodes[i];
        for (uint32_t a = 0; a < node->access_count; ++a) {
            const optics_gfx_render_access *access = optics_gfx_render_plan_access(plan, node, a);
            if (is_writer(access->mode) &&
                access->resource.kind == OPTICS_GFX_RENDER_RESOURCE_IMAGE &&
                access->resource.handle == handle)
                return i;
        }
    }
    return UINT32_MAX;
}

optics_gfx_result optics_gfx_render_plan_node_add_read(optics_gfx_render_plan *plan,
                                                       uint32_t node_index,
                                                       const optics_gfx_render_access *access,
                                                       uint32_t producer) {
    if (!plan || !access || access->mode != OPTICS_GFX_RENDER_ACCESS_READ ||
        node_index >= plan->node_count || plan->node_count > OPTICS_GFX_RENDER_PLAN_MAX_NODES)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_render_node *node = &plan->nodes[node_index];
    const uint32_t end = access_end(plan);
    if (end >= OPTICS_GFX_RENDER_PLAN_MAX_ACCESSES)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    if (node->access_begin > end || node->access_count > end - node->access_begin)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    const optics_gfx_render_access read = *access;
    optics_gfx_result result =
        optics_gfx_render_plan_node_add_dependency(plan, node_index, producer);
    if (result != OPTICS_GFX_OK)
        return result;
    /* All fallible checks precede the insertion. */
    const uint32_t pos = node->access_begin + node->access_count;
    if (pos < end)
        memmove(&plan->accesses[pos + 1], &plan->accesses[pos], (end - pos) * sizeof(read));
    for (uint32_t i = node_index + 1; i < plan->node_count; ++i)
        plan->nodes[i].access_begin++;
    plan->accesses[pos] = read;
    node->access_count++;
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_render_plan_node_add_dependency(optics_gfx_render_plan *plan,
                                                             uint32_t node_index,
                                                             uint32_t dependency) {
    if (!plan || node_index >= plan->node_count)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (dependency >= plan->node_count || dependency == node_index)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    optics_gfx_render_node *node = &plan->nodes[node_index];
    for (uint32_t i = 0; i < node->dependency_count; ++i)
        if (node->dependencies[i] == dependency)
            return OPTICS_GFX_OK;
    if (node->dependency_count >= OPTICS_GFX_RENDER_PLAN_MAX_DEPENDENCIES)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    node->dependencies[node->dependency_count++] = (uint8_t)dependency;
    return OPTICS_GFX_OK;
}
