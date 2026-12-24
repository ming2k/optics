---
id: ADR-0130
title: "Leak coverage is a mechanical gate: no resource kind ships without a drain assertion"
status: accepted
date: 2026-11-02
amended: 2026-12-05
scope: [tools, tests, gfx, text, ui, scene, material, window, bindings]
amends: [ADR-0098, ADR-0126]
superseded_by: null
negative_knowledge: true
---

# ADR-0130: Leak coverage is a mechanical gate

- Status: Accepted
- Date: 2026-11-02
- Amended: 2026-12-05 — the decision stands; the *mechanism* in §1 was written
  against a `tools/gate` CLI that does not exist in this tree and was never
  built. The guardrail is `tools/check_leaks.py` in the meson `lint` suite.
  See *Amendment* below for why that is the right shape rather than a
  compromise, and what the inventory found.
- Deciders: Optics Architecture Working Group
- Consulted: CI, `tools/gate`
- Informed: Core Engineering
- Depends on: [ADR-0129](0129-observation-plane-and-resource-ledger.md)
- Amends: [ADR-0098](0098-developer-tooling-and-architecture-guardrails.md)
  (adds a guardrail domain), [ADR-0126](0126-developer-tooling-domain-modularization-and-unified-optics-cli.md)
  (adds a CLI target)

---

## Context and Problem Statement

The project's own doctrine is mechanism over exhortation
(`docs/dev/standards/invariants.md`): if a rule has neither a compiler proof
nor an automated assertion, it is an aspiration. Leak coverage today is an
aspiration. The evidence:

- Seven test files reference `live_allocations`. All seven live under
  `tests/flux/`. `tests/lens/` has sixty test files and zero allocation
  assertions; `tests/iris/` has twelve and zero.
- Leak tests that do exist are written from memory and drift toward tolerance
  constants (`<= baseline + 2`).
- `tools/config/abi-supprs.abignore` already demonstrates the correct pattern
  for "a rule with reviewed exceptions": every suppression carries a written
  justification and is diffed in CI. There is no equivalent for leak
  coverage, so adding a new resource kind silently adds an uncovered kind.

The failure mode is not "nobody writes leak tests". It is "nobody can *tell*
whether a kind is covered", so coverage is re-derived by reading test files
during review, and the reader is the same person who is short of time.

## Decision Drivers

1. Coverage must be *enumerable* from the tree, not from a wiki page.
2. Adding a resource kind must be possible only by also declaring its drain
   point, exactly as adding a struct type requires appending to
   `flux_struct_type` (`static_assert` guards, append-only).
3. Exemptions must be written down with a reason, auditable, and rare.

## Architectural Decisions

### 1. `tools/check_leaks.py` is a guardrail in the `lint` suite

*(Amended: this section originally specified a `tools/gate` CLI with domain
modules. No such CLI exists in this tree — `tools/gate.py` and
`tools/guardrails/` were never built — so the decision had no mechanism behind
it while the status document claimed one. The gate is now
`tools/check_leaks.py`, registered as `leak_coverage` in the meson `lint` suite
next to `library_purity`, `canvas_pipeline_parity` and `gpu_object_ledger`.)*

It performs three independent checks:

**(a) Inventory.** Enumerate every public `optics_<mod>_<kind>_create` across
`libs/*/include/`. The inventory is derived from the headers, so it cannot go
stale. Each kind must map to a declared leak lane in
`tools/config/leak-lanes.toml`:

```toml
[kind.optics_gfx_image_create]
lane = "tests/gfx/integration/test_resource_leak.c::lane_image"
```

A kind with no lane is a hard failure. A lane path that does not exist is a
hard failure. So is a lane whose `::symbol` does not resolve, or whose function
never calls **both** the constructor and its release — a lane is a claim about a
function, not about a file. The file must also be built by a meson.build that
registers a `test(`, because a test that never runs is not coverage.

`_retain` and `_acquire` are deliberately *not* inventoried. A retain bumps the
refcount of an existing kind and cannot introduce one; `_acquire` is the ledger
macro, not public API. A kind is created once, by one constructor, so `_create`
is the complete inventory — and the gate additionally requires every kind to
have a release twin (or an exemption that says why it has none), so "created but
unreleasable" is caught for free.

**(b) Exemption ledger.** `tools/config/leak-exempt.toml` follows
`abi-supprs.abignore` in shape and philosophy: every exemption states *why*
the kind cannot leak and *what* replaces the assertion. An exemption without a
`reason` field is a hard failure.

**(c) Capability gating.** Given a build directory, verify that the observer
capability gates actually gate. The observable is exact: the static
`name_render` helper exists in the compiled `observe.c` object only when
`-Dobserve_attribution=true`. The gate reads
`meson-info/intro-buildoptions.json` and the object's symbol table, so it fails
both ways — machinery present in a configuration that says it is off (a
debug-only capability shipped in release), and absent in one that says it is on
(the option stopped reaching the compiler). `--build-dir` is required rather than
optional: silently skipping a check is how a gate reads green for the wrong
reason.

### 2. One surviving invariant, and one retired tag

*(Amended.)* This section originally minted `[INV-ARCH-LEDGER]` and
`[INV-ARCH-SCOPEDRAIN]` as tags in `docs/dev/standards/invariants.md`. The
standards have since retired the first one explicitly — its
*Note on Retired Pseudo-Invariants* names `[INV-ARCH-LEDGER]` as exactly the
bureaucracy the policy exists to prevent, and prescribes the replacement shape:
a plain lint script, not a tag. Re-adding the tag would have re-introduced the
defect, so:

| Invariant | Status | Enforcement |
|---|---|---|
| `[INV-ARCH-SCOPEDRAIN]` | **live** in `invariants.md` | `optics_gfx_observe_frame_drain_check` at the frame boundary + `tests/gfx/integration/test_resource_leak.c` |
| `[INV-ARCH-LEDGER]` | **retired, not revived** | the *substance* ships as `tools/check_leaks.py` (`lint`, self-tested) — a plain script, which is what the retirement note asks for |

The distinction matters for the reason the note gives: a tag suggests a rule
that is maintained by naming it, while a script fails the build. The rule this
ADR wanted — "every public kind has a declared drain" — is now enforced by the
script, and the vocabulary of tags is one entry smaller.

### 3. Coverage is per *kind*, not per *file*

The inventory unit is a resource kind (`flux_image`, `wl_buffer`,
`VkSurfaceKHR`), not a source file and not a library. Per-file coverage
metrics invite tests that touch files without touching lifetimes; per-library
metrics hide the one uncovered kind behind nine covered ones. Kind-level
granularity is the only unit at which "did we test this thing's release?" is
well-posed.

### 4. The gate is additive, not blocking-on-legacy

The inventory lands with every currently-covered kind mapped, and every
currently-uncovered kind either given a lane in the same change or entered in
`leak-exempt.toml` with a reason. Asterisking the whole tree into a blanket
exemption at introduction would defeat the purpose, so `leak-exempt.toml`
opens with at most the kinds that are structurally unownable (e.g.
`flux_icc_profile` is process-scoped immutable data with no device
affinity) — each with its reason written down.

## Amendment (2026-12-05): what actually landed, and what it found

The decision was right and had no mechanism for a year: `tools/gate.py`,
`tools/guardrails/leaks.py`, `tools/config/leak-lanes.toml` and
`tests/optics/test_leaks_guardrail.py` were all absent while
`docs/dev/architecture-implementation-status.md` recorded the ADR as *Landed* and
*restored by ADR-0173*. A gate cannot police a claim when the gate itself is the
claim. The mechanism now exists as `tools/check_leaks.py` and immediately paid
for itself twice.

**It is a `lint` script, not a `tools/gate` domain.** Building a CLI dispatcher
that only this check would use is infrastructure for its own sake; the tree's
actual convention is one script per tree-level check, wired into the meson
`lint` suite, which already supplies timeouts, parallelism and CI visibility.
That is the shape `library_purity`, `canvas_pipeline_parity` and
`gpu_object_ledger` use. Rejected alternative: `tools/gate.py` with pluggable
domains — see *Negative Knowledge*.

**The inventory found the debt the ledger had been hiding.** Four kinds were
declared in `<optics/gfx/observe.h>` and recorded by nothing: `vk_cmd`,
`vk_fence`, `vk_surface`, `vk_shader`. Resolving them was not paperwork:

- `vk_cmd` (command pools) and `vk_fence` (fences and semaphores) are now
  recorded through one typed pair each in `src/core/device.c`, with every
  `vkCreate*`/`vkDestroy*` call site routed through them — 14 constructions and
  39 destructions across `surface.c`, `oneshot.c`, `frame.c`, `dmabuf.c`,
  `image.c`, `effect.c`, `dmabuf_acquire.c`, `dmabuf_stub.c` — plus the query
  pool and the swapchain, which are the same shape.
- `vk_surface` is a **window** row, not a gfx one: the `VkSurfaceKHR` is created
  and destroyed by the backends. It is now recorded there, in both the Wayland
  and Win32 paths, and `fd_observe.h`'s process-scope helpers lost their
  `wl_` prefix and `window/wayland` owner string because they serve both
  backends.
- `vk_shader` was **removed from the vocabulary.** A `VkShaderModule` lives for
  microseconds inside the factory that uploads it, so a drain row could never
  fire meaningfully. Its create/destroy pairing is now a `temporary`
  classification in `tools/check_gpu_object_ledger.py`, which fails the build if
  the two ends ever stop sharing a function — a stronger guarantee than a row,
  at zero runtime cost. This required inlining `make_module` in the canvas
  renderer, because a helper that *returns* a module breaks the property; the
  code was changed to fit the guarantee rather than the guarantee weakened to fit
  the code.

Two more rows were added by the same rule, because leaving them out would have
made the ledger inconsistent with itself: `vk_query` (one query pool per frame
slot, destroyed two lines from the command pool that *was* counted) and
`vk_swapchain` (recreated on every reconfigure, which is where a leaked old
swapchain hides). The boundary is now stated in `observe.h`: a row is for objects
whose lifetime spans a drain point the caller can get wrong — per frame slot, per
surface reconfigure, per pipeline swap — while an object created once at bring-up
and destroyed once at teardown a few lines later (the pipeline cache, the debug
messenger) is covered by the classification gate's same-file destroy rule.

**Declared gap.** `vk_query` and `vk_cmd` are mutation-checked: leaking either in
`destroy_per_frame` fails the suite with the row named. `vk_swapchain` and
`vk_surface` are *not* exercised dynamically, because a headless CI surface has
neither; their rows are verified by the static pairing rule and would fire at the
next drain emit in a windowed run. That is written down rather than implied — a
row that no test can drive is exactly the kind of claim this ADR exists to stop
making silently.

New lanes in `tests/gfx/integration/test_resource_leak.c` cover the kinds that
had none (`surface`, `canvas`, `blur_filter`, `shadow_filter`), and
`test_pipeline_swap.c` now asserts that surface teardown returns `vk_fence` to
zero and drops `vk_cmd` by at least a slot. Both assertions are mutation-checked:
leaking one pool in `destroy_per_frame` fails with `vk_cmd=2`, and skipping one
fence destroy in `oneshot.c` fails with `vk_fence != 0`.

## Negative Knowledge

### A `tools/gate` CLI with pluggable guardrail domains

- **Why considered**: one entry point (`tools/gate check`) for every tree-level
  rule, with shared `--fix` plumbing and exit-code conventions (ADR-0126).
- **Why rejected**: it does not exist, and building it for one consumer inverts
  Occam. Four guardrails already live as scripts in the `lint` suite with zero
  shared code and no dispatcher; the meson suite *is* the dispatcher, and it also
  records per-check names, timeouts and results. A `tools/gate.py` would add a
  second, weaker registry that has to be kept in sync with meson — the exact
  duplicate-bookkeeping failure this repository keeps deleting.
- **Cost accepted**: a check is run by `meson test -C build --suite lint` rather
  than `tools/gate check`, and the fix for "which guardrails exist" is
  `meson test --list --suite lint`.

### Enumerating `_retain` and `_acquire` alongside `_create`

- **Why considered**: the original §1 said to inventory all three, because a
  retain also raises a live count.
- **Why rejected**: a retain operates on a kind that already exists, so it can
  never introduce an uncovered kind — the property the gate exists to protect.
  Including it would produce duplicate rows for one kind and make the config a
  transcription exercise. The release twin check catches the real hazard
  instead: a kind whose constructor has no releaser.

## Alternatives Considered

### 1. Convention: "write a leak test when you add a resource"
- **Why considered**: zero tooling cost.
- **Rejected**: this is the current state, and the current state is the
  problem. Discipline that cannot be verified is not discipline.

### 2. LSan-only coverage
- **Why considered**: `-Db_sanitize=leak` already works and is documented
  (`docs/dev/testing.md:78`).
- **Rejected as sufficient**: LSan cannot see `VkDeviceMemory`, descriptors,
  or `wl_proxy` handles — none of them are libc allocations. It also does not
  catch "released too late" or "released into the wrong pool", both of which
  the ledger sees. LSan stays as a complementary lane, not the gate.

### 3. Coverage matrix in `docs/dev/architecture-implementation-status.md`
- **Why considered**: the project already tracks implementation status there.
- **Rejected as the gate**: a hand-maintained matrix is exactly as current as
  the last person who remembered to update it. The status document records
  *progress*; the guardrail establishes *fact*.

## Consequences

### Positive
- "Is `glyph_atlas_page` leak-covered?" becomes a machine answer.
- The exemption ledger makes debt explicit and diff-visible, so review sees a
  decision instead of an absence.
- Symbol-absence checking retires a recurring class of "debug path leaked into
  release" regressions.
- The guardrail is one script in the `lint` suite, like every other tree-level
  check, so it inherits the suite's timeouts, parallelism and CI visibility.

### Negative & Trade-offs
- Header scanning must be syntax-aware enough not to match comments; the
  `boundary.py` / `stdout_purity.py` precedent already solves this and the
  same stripping helpers are reused rather than reimplemented.
- The gate will fail on the first run after introduction, by design. Landing
  it requires writing the initial inventory and the initial exemption ledger
  in the same change — real work, not a tooling formality.
- A legitimate new resource kind now costs a lane. That friction is the
  point.

## Acceptance Criteria

1. `tools/check_leaks.py` fails when a public constructor has no lane and no
   exemption — demonstrated by four tree mutations (new constructor, lane
   pointing at a function that never releases, exemption with an empty reason,
   and a build whose option record contradicts its compiled object) and by
   `--self-test`, which drives the matchers over synthetic sources.
2. The gate passes on the tree: 18 public kinds, 11 laned, 7 exempted.
3. The rule is enforced by a script rather than a revived tag
   (`[INV-ARCH-LEDGER]` stays retired, per `invariants.md`), and
   `[INV-ARCH-SCOPEDRAIN]` keeps the enforcement path it names.
4. `meson test -C build --suite lint` is green.

## Links

- Related Standards: [Invariants](../governance.md#evidence-and-invariants),
  [Workflow](../dev/guides/contributing.md),
  [Architecture](../dev/standards/architecture.md)
- ADR Index: [ADR Index](index.md)
- Predecessors: [ADR-0098](0098-developer-tooling-and-architecture-guardrails.md),
  [ADR-0126](0126-developer-tooling-domain-modularization-and-unified-optics-cli.md),
  [ADR-0129](0129-observation-plane-and-resource-ledger.md)
