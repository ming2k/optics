---
id: ADR-0198
title: "Retained state has a destructor, and navigation reports the routes it can reach"
status: accepted
date: 2026-12-04
scope: [ui, crates/optics-ui, examples, tests]
amends: [ADR-0038, ADR-0188]
superseded_by: null
negative_knowledge: true
---

# ADR-0198: Retained state has a destructor, and navigation reports the routes it can reach

- Status: Accepted
- Date: 2026-12-04
- Deciders: Optics Architecture Working Group
- Consulted: `libs/ui` (retained store, node escape hatch, navigation stack),
  `crates/optics-ui` (nav builder), `examples/showcase/widget_gallery`
- Informed: Core Engineering
- Amends: [ADR-0038](0038-lens-node-state-gc.md) (what reaping a node does),
  [ADR-0188](0188-interaction-patterns-and-navigation-stack.md) (what the
  navigation stack tells its host)
- Related: [ADR-0027](0027-lens-retained-store.md),
  [ADR-0078](0078-lens-ghost-replay-leave-surface.md),
  [ADR-0130](0130-leak-coverage-mechanical-gate.md)

---

## Context and Problem Statement

When a view is replaced, three kinds of resource are at stake, and they have
different owners:

| Tier | Examples | Owner |
| --- | --- | --- |
| Widget state | hover curves, scroll offset, text-edit buffer, focus | `ui`, per node |
| Screen model | view models, loaded data, in-flight work, per-page GPU images | the host, per route |
| Shared caches | glyph atlas, icon registry, decoded images | budgeted caches |

The first and third tiers were already sound. The retained store reaps a node
after the leave grace (ADR-0038), freeing its state and cached display list and
clearing any stale focus, active or scroll-hot id. The glyph cache is a bounded
LRU, images are caller-owned, and icons have an explicit unregister. Navigation
correctly keeps the second tier out of `ui`: "durability belongs to the host
model" (ADR-0188).

Two seams between the tiers were missing.

1. **Retained state could not own anything.** Reap freed `optics_ui_node_state`
   as raw bytes. A custom widget that kept a heap buffer, a gfx object or a host
   handle in its state leaked it, silently, the moment its view left. The only
   defence was a comment, and comments are not mechanisms.
2. **The host could not tell when a route's model was dead.** The history lives
   in the nav scope's retained state, out of the host's sight, and the host got
   only `out_changed`, `out_back` and `out_forward`. "Keep a screen's model
   while some back/forward entry can reach it, then drop it" is the rule every
   mature navigation system uses (Android scopes a ViewModel to its back-stack
   entry). It could not be written here without the host re-deriving the stack
   it had just handed to `ui`.

---

## Decision Drivers

1. **No silent leaks.** A resource the state owns is released on every path a
   node can die by: reap and context teardown.
2. **Occam.** One function signature and one report struct; no new subsystem,
   no clock, no host callback registry.
3. **Level over edge.** A disposal signal the host can miss, or that some
   sequence of commands can skip, is a leak with extra steps. The host must be
   able to reconcile against the whole answer every frame.
4. **Zero-alloc steady state.** Nothing here may allocate on a frame that
   builds the same widgets as the last.
5. **Bindable.** The Rust surface must be sound even when `Ui` is borrowed
   (app-hosted), where no Rust object owns the context.

---

## Decision

### 1. A node's state type is its size and its destructor

```c
typedef void (*optics_ui_node_release_fn)(void *state);

void *optics_ui_node_state(optics_ui_node *n, size_t bytes,
                           optics_ui_node_release_fn release);
```

This is a clean signature break; there is no two-argument form.

- The first call binds `bytes` and `release` together as the node's one fixed
  state type. A later call naming a different size *or a different release*
  returns `nullptr`, the same refusal ADR-0027 already gave a size mismatch.
  A destructor is never silently swapped.
- `release` runs **exactly once per allocation, immediately before the bytes
  are freed**: when the node is reaped after its grace, or when
  `optics_ui_release` tears down the store. Re-entering within the grace runs
  nothing.
- Both paths go through one function, `optics_ui__node_free` in
  `libs/ui/src/store/store.c`. A destructor cannot run on one death path and be
  skipped on the other.
- **Red-line:** a release must not call any `optics_ui_*` function, because it
  runs inside `optics_ui_end`'s reap or inside `optics_ui_release`. The
  signature enforces most of this by construction: it receives only the state,
  never the context.
- **Teardown order.** `optics_ui_release` destroys the store immediately
  after dropping the frame's references, and before the icon registry, ghosts,
  text context and device. Node state is created during frames, after all of
  those, so its destructors run while all of them are still alive. That is
  reverse order of creation. (Before this ADR the store went last but one,
  after the text context.)
- **GPU safety.** A release may drop gfx objects:
  - The device outlives the store.
  - A display list recorded with an image holds its own reference
    (`canvas_record_retain_image`, `libs/gfx/src/canvas/record.c`), so a
    published snapshot keeps its images alive.
  - An image whose last reference drops while the GPU may still sample it is
    parked on the device retire queue (`image_retire_resources`,
    `libs/gfx/src/canvas/image.c`), not destroyed.
- **Thread.** A release runs on the thread that calls `optics_ui_end` or
  `optics_ui_release`, which is the build thread (ADR-0124).
- **App shell.** The context is released after the host's `stop` on every
  backend, so anything a destructor reaches must outlive `stop`
  (`<optics/app.h>`).
- Plain-data state passes `nullptr`. Every built-in widget does, because none
  keeps heap memory outside its state bytes.

### 2. The navigation stack reports the routes it can still reach

```c
typedef struct optics_ui_nav_reachable {
    uint32_t count;
    uint32_t routes[OPTICS_UI_NAV_MAX_DEPTH];
} optics_ui_nav_reachable;

/* optics_ui_nav_opts */
optics_ui_nav_reachable *out_reachable; /* optional; written by optics_ui_nav_end */
```

- **Definition.** The distinct routes of the history once `optics_ui_nav_end`
  runs: the current route plus every back and forward entry, each once, oldest
  history position first.
- **The host's rule:** keep what you hold per route while its route is listed,
  and dispose it once it is not. Read the report only when the scope opened.
- **A level, not an event.** The whole answer arrives every frame. That makes
  the rule correct for any sequence of commands, including a redirect (push
  `R`, `R`'s build calls `replace(S)`): `R` was built, so its model exists, and
  it is not listed, so the model is disposed. It is also self-healing: a frame
  the host skipped loses nothing.
- **Two events, kept apart.** `out_changed` means a route left the *screen*:
  cancel its work and start a transition, but keep its data. Leaving
  `out_reachable` means it left the *history*: dispose.
- **Not reported:** the death of the nav scope itself. There is no later
  `nav_end` to report through, and the host that stopped building the scope
  knows it did. After a route-table change the history restarts from the
  current route alone; the host changed the table and drops models keyed by
  old indices itself.
- **Bounded by construction.** The history has at most
  `OPTICS_UI_NAV_MAX_DEPTH` entries, so the fixed array cannot overflow. The
  dedupe is O(depth²) over at most 16 entries and allocates nothing. The nav
  state gains no field beyond the frame-scoped output pointer.
- **Rust:** `NavResult::reachable() -> &[u32]`, a plain value with no closure
  lifetime to manage.

### 3. The grace window stays in frames

The leave grace is not changed. ADR-0078 already settled this: `ui` owns no
clock, the frame counter is its only time base, and leave animations are host
driven through ghost replay. A wall-clock grace would also make the moment a
destructor runs depend on scheduling, which no test could pin down.

---

## Consequences

### Positive

- State can own resources. A custom widget's buffer, image or handle is
  released when its view's nodes are reaped, without host bookkeeping.
- Hosts get back-stack-scoped disposal with one field and one loop. The widget
  gallery unregisters the controls page's runtime icon once that page is no
  longer reachable (`examples/showcase/widget_gallery/main.c`). That is the
  first caller outside the tests.
- Mechanically enforced:
  - `tests/ui/test_store.c` (`test_state_release`) checks that nothing runs
    within the grace and the destructor runs exactly once after it. At teardown
    of a node still in its grace it runs exactly once, while the icon registry
    and text context are still alive. It also checks that a new incarnation is
    zeroed and that a destructor mismatch is refused.
  - `tests/ui/test_zero_alloc.c` navigates on every measured frame,
    alternating `back()` with a truncating `push()`. Commands, focus
    save/restore and a four-route reachable report all run on the alloc-free
    gate, and every reported set must equal the history.
  - `tests/ui/store_model.h` gives every model node destructor-carrying state.
    Across all randomized churn, and in the fuzz harness that shares the model,
    each state must be released exactly at the reap the model predicts, and
    once at teardown.
  - `tests/ui/test_nav.c` (`test_reachable_routes`) checks the exact set after
    pushes, back, forward-tail truncation, replace, a host write, a duplicate
    route, the redirect, a route-table change and the depth-cap drop.
  - Mutation checks: deleting the destructor call fails both store tests, and
    restoring the old teardown order fails `test_store`.
- Status, by the [evidence requirements](../dev/standards/architecture.md#enforced-invariants): the reachable report
  has landed (the gallery calls it). The state destructor is **scaffolding**: it is
  a public contract for custom widgets, but every built-in state is plain data,
  so no non-test caller in this tree passes a destructor yet.

### Negative & Trade-offs

- **Source break.** Every `optics_ui_node_state` call gains a third argument.
  Pre-1.0 policy (full-version SONAME) makes the binary break loud.
- A destructor cannot reach the `ui` context. State that must undo a
  context-level registration (an icon, say) does so through the host instead,
  as the gallery does with its reachable report.
- Nav-scope death is unreported by design. A host that conditionally builds a
  whole nav scope must dispose that scope's per-route models itself when it
  stops building it.

---

## Rejected Alternatives & Negative Knowledge

### 1. A separate setter, `optics_ui_node_on_release(n, fn)`

- **Why considered**: no break for the existing two-argument calls.
- **Why rejected**: it splits one type across two calls. The state is live
  between them, so it can be borrowed with no destructor bound, and nothing
  stops a later call from replacing it. The size and the destructor describe
  one type and are bound once, together.

### 2. An edge report of released routes (`out_released`)

- **Why considered**: it was the first implementation. `nav_end` diffed the
  history at frame start against the history at the end and listed the routes
  that had left. It is an event, like Android's `onCleared`.
- **Why rejected**: an edge is only as complete as the diff that produces it.
  A route that entered and left within one frame is in neither snapshot. The
  first version assumed such a route "was never on screen", and a redirect
  disproves that: push `R`, the host builds `R` and creates its model, then
  `R`'s guard calls `replace(S)`. `R` is never reported, and its model leaks
  for the life of the process. Covering it means recording every arrival,
  which is unbounded within one frame. The level report is complete, bounded,
  needs less state (no frame-start snapshot, no table-reset flag), and
  survives a frame the host did not read. Found while documenting the host
  pattern, before release.

### 3. A host callback for released routes (`on_release(route, user)`)

- **Why considered**: the shape of Android's `onCleared`, and it could also
  fire when the nav scope dies.
- **Why rejected**: the callback and its `user` pointer would have to outlive
  every frame, every reap and `optics_ui_release`. In the app shell
  `optics_ui_release` runs after the host's `stop`, so the most natural host
  code would call into freed memory at exit. In Rust, an app-hosted `Ui` is
  borrowed, so no object owns the closure. A report read after `nav_end` has
  neither problem.

### 4. Report the previous route (`out_previous`)

- **Why considered**: tells the host which page just left the screen.
- **Why rejected**: the host already has it. `route` is the host's own in-out
  variable, so a copy before `optics_ui_nav_begin` is the previous route.
  Leaving the screen is not the disposal signal anyway; leaving the history is.

### 5. A query, `optics_ui_nav_holds(ui, route)`

- **Why considered**: lets the host ask about a route instead of receiving a
  report.
- **Why rejected**: it is legal only inside the open scope, so the host must
  reconcile mid-build. It also costs one call per held model per frame, where
  one 16-entry report answers every question at once.

### 6. A wall-clock leave grace

- **Why considered**: eight frames is 133 ms at 60 Hz but 33 ms at 240 Hz.
- **Why rejected**: ADR-0078 decided this. `ui` owns no clock, and leave
  animations are host-driven ghosts, not the grace window. See Decision 3.

---

## Links

- Related Standards: [API Design](../dev/standards/api-design.md),
  [Invariants](../governance.md#evidence-and-invariants), [Testing](../dev/guides/testing.md)
- Related ADRs: [ADR-0027](0027-lens-retained-store.md),
  [ADR-0038](0038-lens-node-state-gc.md),
  [ADR-0078](0078-lens-ghost-replay-leave-surface.md),
  [ADR-0130](0130-leak-coverage-mechanical-gate.md),
  [ADR-0188](0188-interaction-patterns-and-navigation-stack.md)
- ADR Index: [ADR Index](index.md)
