---
id: ADR-0192
title: "One widget paradigm: declarative belongs to the bindings, not the C core"
status: accepted
date: 2026-11-30
scope: [ui, rust]
amends: [ADR-0024]
superseded_by: null
negative_knowledge: true
---

# ADR-0192: One widget paradigm — declarative belongs to the bindings

- Status: Accepted
- Date: 2026-11-30
- Deciders: Optics Architecture Working Group
- Consulted: ui engine, Rust bindings (`crates/optics-ui`), examples
- Informed: Core Engineering
- Amends: [ADR-0024](0024-lens-foundations.md) (the immediate-mode facade is
  reaffirmed as the only C model)

---

## Context and Problem Statement

"Declarative" is on every modern UI checklist, and Optics answers it in two
different places with two different mechanisms:

- **C (`libs/ui`)**: an immediate-mode facade over a retained core. You write
  ordinary C each frame; stable ids reconcile it against retained state
  (`ui.h:1-20`, ADR-0024/0026/0027).
- **Rust (`crates/optics-ui`)**: a declarative retained view tree
  (`VStack`/`HStack`/`ReactiveLabel`/`dyn_button`, `src/view/mod.rs:9,187-199`)
  plus fine-grained `Signal`/`Memo`/`Effect` (`src/reactive/mod.rs:1-8`),
  documented as "build ONCE, no virtual DOM diffing".

A reader can therefore ask the reasonable question: *is the C library
declarative or not?* The answer must be a decision, not an accident of which
binding you read. The risk is concrete: adding a declarative template layer in
C would introduce a second identity system, a second reconciliation rule and a
second state lifetime beside the ones the zero-allocation and damage
invariants are built on.

---

## Decision Drivers

1. **One identity system.** `optics_ui_id` derivation, the id stack, and the
   retained store are the entry key for state, focus, accessibility and damage
   (ADR-0026/0027). A second declarative identity would fork all four.
2. **One steady-state frame.** The zero-allocation invariant is enforced by
   building the same widgets with the same ids (`tests/ui/test_zero_alloc.c`).
   A template diff that changes ids or ordering per frame breaks it by
   construction.
3. **Bindings own ergonomics.** Declaration, reactivity and composition are
   language-level affordances. They belong where the language can express them
   soundly (RAII, ownership, closures), not in the C ABI.
4. **Orthogonality over coverage.** Five libraries, one model each
   (ADR-0170/0174). A second model in `ui` is the same inflation ADR-0174
   removed from `scene`/`material`.

---

## Decision

1. **The C core has exactly one widget model: immediate-mode over a retained
   store.** No virtual DOM, no template language, no render-function diffing,
   no declarative tree type in `<optics/ui.h>`. New widget APIs follow the
   descriptor convention (ADR-0082, `docs/dev/standards/api-design.md`).
2. **Declarative composition and fine-grained reactivity are binding-layer
   features.** `crates/optics-ui` is their sanctioned home; its `View` tree and
   `Signal` graph may evolve without touching the C ABI.
3. **The C core owes the bindings four guarantees, and tests them:**
   stable id derivation, retained per-node state with a defined GC lifetime,
   a damage list that is exact for any frame, and immutable snapshots that can
   outlive their build. A binding may build anything on those four; it may not
   require a fifth.
4. **The Rust declarative layer is not exempt from the invariants.** It must
   keep the same ids across frames for unchanged nodes and must not allocate
   inside the C frame walk; its tests
   (`crates/optics-ui/tests/reactive_tests.rs`) assert update-in-place, and the
   C-side zero-alloc test remains the backstop for anything that reaches
   `optics_ui_begin…end`.
5. **A "declarative C" proposal is rejected by red-line.** Any future attempt
   to add one must first supersede this ADR with evidence that the four
   guarantees are insufficient — not merely that templates are familiar.

---

## Consequences

### Positive

- The question "why isn't there a declarative C API?" has a recorded answer
  with a mechanism behind it (one identity system, one zero-alloc rule).
- Bindings can innovate (signals, builders, view trees) without ABI risk, and
  the C core stays the smallest thing that can carry them.
- The four guarantees become the explicit contract a new language binding must
  meet, which is a better onboarding document than "mirror the C API".

### Negative & Trade-offs

- C applications write imperative build code. That is the intended ergonomics of
  immediate mode; composition helpers exist as ordinary functions and the
  patterns layer (ADR-0188).
- The Rust declarative layer can drift from the C engine's behaviour if its
  tests are weaker. The zero-alloc and snapshot tests are the enforcement; a
  binding that allocates in the walk fails on the C side regardless of language.

---

## Rejected Alternatives & Negative Knowledge

### 1. A declarative template API in C (`optics_ui_view_begin/end` with a diff)

- **Why considered**: parity with the Rust layer, familiar to React/Qt users.
- **Why rejected**: it duplicates identity and reconciliation, doubles the
  state model, and makes the damage walk reason about two trees. It also cannot
  express React-style closures in C without either global state or a
  hand-rolled arena of callbacks — the exact ergonomic problem the binding
  layer solves naturally.

### 2. Delete the Rust declarative layer and expose only the C model

- **Why considered**: one paradigm everywhere, zero drift.
- **Why rejected**: the layer already exists, is tested, and is the reason a
  Rust application can write a UI without manual id plumbing. Removing it would
  reduce the product to prove a point about the C core.

### 3. Make the C core "declarative" by renaming the immediate-mode API

- **Why considered**: zero implementation cost.
- **Why rejected**: vocabulary without mechanism is the "toothless declaration"
  `docs/dev/standards/adr.md` rejects. It would also mislead every reader about
  when the widget tree is evaluated.

---

## Links

- Related ADRs: [ADR-0024](0024-lens-foundations.md),
  [ADR-0026](0026-lens-id-system.md), [ADR-0027](0027-lens-retained-store.md),
  [ADR-0081](0081-lens-unified-fluent-flex-containers-and-component-orthogonality.md),
  [ADR-0170](0170-semantic-module-naming-and-optics-namespace.md),
  [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md),
  [ADR-0188](0188-interaction-patterns-and-navigation-stack.md)
- Implementation: `libs/ui/include/optics/ui.h`,
  `crates/optics-ui/src/view/mod.rs`, `crates/optics-ui/src/reactive/mod.rs`,
  `tests/ui/test_zero_alloc.c`, `crates/optics-ui/tests/reactive_tests.rs`
