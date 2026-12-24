---
id: ADR-0203
title: "Widget identity follows meaning, frame diagnostics are typed, and bindings cannot drift"
status: accepted
date: 2026-12-08
scope: [ui, text, crates/optics-ui, crates/optics-text, tests, examples]
amends: [ADR-0026, ADR-0034, ADR-0060]
superseded_by: null
negative_knowledge: true
---

# ADR-0203: Widget identity follows meaning, frame diagnostics are typed, and bindings cannot drift

- Status: Accepted
- Date: 2026-12-08
- Deciders: Optics Architecture Working Group
- Consulted: `libs/ui` (identity, store linking, place, scroll, label, replay,
  diagnostics), `crates/optics-ui`, a downstream agent-workbench application
  built on the Rust bindings
- Informed: Core Engineering
- Amends: [ADR-0026](0026-lens-id-system.md) (how an id is derived),
  [ADR-0034](0034-lens-text-measurement.md) (where `"##"` is interpreted),
  [ADR-0060](0060-lens-single-tree-placement-and-z-bands.md) (place descriptor shape)
- Related: [ADR-0027](0027-lens-retained-store.md),
  [ADR-0042](0042-lens-virtualized-table.md),
  [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md),
  [ADR-0190](0190-layer-composition-bounded-layers-and-transient-surfaces.md),
  [ADR-0204](0204-styled-text-spans.md)

---

## Context and Problem Statement

A modern agent workbench — icon-only toolbars, data-driven Markdown, styled
popovers, modals and a follow-the-end transcript — was built on the Rust
bindings. Every workaround it needed traced back to one of four defects.

1. **Identity collided on content.** ADR-0026 keyed every widget by its label.
   That is right for a control ("the Save button" keeps its focus and press
   state when siblings move) and wrong for everything else:
   - two label-less widgets — icon-only buttons, id-less text fields — both
     hashed to the one empty-label sentinel and collided;
   - every separator hashed the constant `"##sep"`, so two separators in one
     parent *always* collided;
   - display text was keyed by its content, so two equal paragraphs ("Done.",
     two `0` cells in a grid row) collided and the second silently vanished.
   The collision rule turned data into identity.
2. **`"##"` was stripped from all text.** The `"##key"` suffix is an id
   convention for controls, but replay, text-fit, measurement and the
   accessibility name all cut *every* string at `"##"` — so the Markdown
   heading `## Setup`, or code `a ## b`, rendered and announced truncated.
3. **Diagnostics could not name their cause.** `optics_ui_overflowed` was one
   bool raised by 27 sites across six unrelated causes. Its C header said
   "arena", its Rust doc said "retained store"; both were partially wrong.
   `optics_ui_has_duplicate_ids` said a collision happened but not where. And
   snapshot compilation refused the *whole frame* on any overflow bit — a
   too-deep style scope, which drops nothing that was recorded, made the frame
   unpresentable.
4. **The Rust bindings drifted from C.** The Rust mirrors were hand-written
   subsets: `LayoutOpts` hard-coded `align = START` (main-axis distribution was
   unreachable, and a doc comment claimed "the main axis always packs from the
   start"), dropped the box `style`, `tooltip`, `disabled` and per-item
   overrides; `PlaceOpts` zeroed its box; `popup_menu` hard-coded the width and
   row height C exposes; `scroll_to` / `scroll_offset` and `optics_ui_get_stats`
   were not wrapped; icon registration took raw `sys` command arrays. The C
   side invited part of this: `optics_ui_place_opts` and
   `optics_ui_pressable_opts` carried **two** boxes (`box` and `layout.box`)
   merged field by field.

---

## Decision Drivers

1. Identity must never depend on data a widget displays.
2. State that matters (focus, press, animation, caret) must still follow a
   control across sibling reorders.
3. A diagnostic names its cause and its remedy.
4. A binding mirror must fail to compile, not silently lose a field, when C
   grows.
5. One box per descriptor.

---

## Architectural Decisions

### 1. The identity rule

A widget's id is derived, in order, from (`optics_ui__gen_id`, `core/id.c`):

1. its explicit `box.id` — keyed, `(scope, id)`;
2. the label that **names an interactive widget** — button, checkbox,
   slider, selectable — keyed, `(scope, label)`, including any `"##key"`
   suffix;
3. otherwise its position — `(scope, kind, sibling sequence)`.

Content — labels, separators, icons, images, id-less text fields and
scroll areas, places without an id — never passes a name, so it is
positional. Consequences:

- Two siblings collide **only** when they share an explicit id or an
  interactive label. That remains a caller error, reported (§3).
- The empty-label sentinel is gone. An empty key names nothing:
  `optics_ui_current_id(ui, "")` returns 0, and place open/close/toggle/is-open
  with an empty id are no-ops (an empty key would hash to the enclosing
  container's own id).
- Content that must be addressed by name (tests, custom skins) takes an
  explicit `box.id`, which is what ADR-0026 already recommended for data.

### 2. `"##"` is interpreted once, by the widgets that own a key

`optics_ui__key_label` reduces a keyed widget's label to its visible prefix
right after the id is derived. Everything downstream — measurement
(`optics_ui__text_measure`), draw commands, text-fit, replay and accessibility
names — treats text literally. Content text containing `"##"` is drawn and
announced verbatim (`tests/ui/test_skin.c`).

### 3. Typed frame diagnostics

`optics_ui_overflowed` and `optics_ui_has_duplicate_ids` are removed.
`optics_ui_stats` carries:

- `overflow` — `optics_ui_overflow` bits: `ARENA`, `MEMORY`, `ID_STACK`,
  `CONTAINER_STACK`, `STYLE_STACK`, `CLIP_STACK`, each documented with its
  remedy; the nesting limits are public (`OPTICS_UI_*_DEPTH_MAX`). Every
  raising site passes its cause to the single writer
  `optics_ui__flag_overflow`, which in debug builds prints one line per cause.
- `duplicate_count`, `duplicate_id`, `duplicate_parent_id` — the first
  collision; the surviving node is `optics_ui_find(ui, duplicate_id)`.

Only `ARENA` makes a frame unpresentable: it is the only cause that leaves
recorded draw data incomplete. Stack overflows drop a push and keep every
command, so the frame compiles (`render/replay.c`).

### 4. One box per descriptor

`optics_ui_place_opts` and `optics_ui_pressable_opts` lose their outer `box`.
The container's identity, geometry and style live in `layout.box`, as for every
other container; `layout` is the first member, so the header's "a descriptor's
box is at offset 0" static asserts hold unchanged (`layout.box` is at 0).
`optics_ui__merge_box` is deleted.

### 5. Bindings are mirrors the compiler checks

Rust mirrors of C descriptors convert through **exhaustive** struct literals
or destructuring patterns (no `..Default::default()`, no `mem::zeroed()`), so
a field added to the C struct breaks the Rust build until it is mirrored:

- `LayoutOpts` mirrors `optics_ui_layout_opts` *and* its `optics_ui_box`
  (flattened; only the borrowed `id` / `tooltip` strings travel beside it),
  including `align`, per-item `self_align` / `self_cross`, `style`,
  `disabled` and `error`. Its `Default` is explicit — children start-packed and
  cross-stretched — instead of inheriting Rust's `Align::default()`.
- `PlaceOpts`, `Stats` (`Ui::stats`, with a typed `Overflow`) likewise.

The same pass closes the gaps found: `FlexBuilder::{align, self_align, style,
tooltip, disabled, error}`; `Frame::{scroll_offset, scroll_to}`;
`ScrollBuilder::anchor` (§6); `patterns::PopupMenu` with `width` /
`item_height` replacing the `popup_menu` function; `key::char` for printable
shortcuts; a typed `IconId` and a safe `IconPath` / `VectorIcon` builder
replacing raw-`sys` registration, plus `Frame::register_icon` (registration
is a context operation and valid during a frame; unregistering is not).

### 6. Scroll areas can hold their end

`optics_ui_scroll_opts.anchor = OPTICS_UI_SCROLL_ANCHOR_END` keeps a view that
rests at the end on the end while content grows or shrinks; a user move this
frame (wheel, drag, `scroll_to`, focus reveal) detaches it, and returning to
the end re-attaches. A new area starts at the end. The decision is made in the
post-layout clamp, which already re-shifts the laid-out subtree, so following
costs no extra layout pass (`tests/ui/test_scroll.c`).

---

## Consequences

### Positive

- Data-driven UIs (Markdown, logs, grids, toolbars) no longer need id scopes
  to avoid silent node loss; separators and icon buttons simply work.
- A diagnostic says which resource ran out and which widget collided.
- A style- or clip-depth overflow no longer blanks the frame.
- C additions surface as Rust compile errors instead of silent behaviour gaps.

### Negative

- Content identity is positional: inserting a label before another changes the
  latter's node, so its cached text layout is rebuilt once. Content has no
  user-visible state, so nothing observable is lost.
- Source breaks: `optics_ui_overflowed`, `optics_ui_has_duplicate_ids`,
  `place_opts.box`, `pressable_opts.box`; Rust `Ui::overflowed`,
  `Ui::has_duplicate_ids`, `patterns::popup_menu`, the raw `register_icon`.
  Tests that found labels by their text now give them an explicit `box.id`.

---

## Alternatives Considered

- **Keep label identity; document "scope your content".** Rejected: the
  failure is silent node loss in data-driven content, and the collision that
  forces it (two separators, two equal strings) is not a mistake a caller can
  reasonably foresee.
- **Positional identity for everything.** Rejected: ADR-0026's reason stands —
  a control's focus and press state must survive sibling reorders.
- **A per-parent occurrence counter appended to colliding keys** (Dear ImGui's
  workaround). Rejected: it hides real caller errors (two "Save" buttons) and
  makes identity depend on order exactly where keys were meant to avoid that.
- **Global (unscoped) place ids**, so a deeply nested button can open a root
  modal by name. Rejected: per-row popovers rely on scoping (two rows' "menu"
  are different places). Place ids stay ordinary scoped ids; the contract is
  now written on `optics_ui_place_opts` and pinned by tests.
- **One visibility model for every overlay** (host-owned `bool *open` on
  `place`, as the palette uses). Rejected for now: id-owned open state is what
  menus, combobox and tooltips are built on (ADR-0190); patterns may wrap it
  in a host-owned flag, as the palette does.
- **Keep the bool queries next to the typed stats.** Rejected: two ways to ask
  the same question, one of them lossy.
- **Generate the Rust mirrors.** Rejected for now: the exhaustive-literal rule
  gets the same compile-time guarantee with hand-written, documented setters.

---

## Verification

- Identity rule and diagnostics: `tests/ui/test_id.c`,
  `tests/ui/test_audit_fixes.c`, Rust
  `crates/optics-ui/tests/identity_and_diagnostics.rs`.
- Typed overflow causes: `tests/ui/test_stress.c` (container stack, arena),
  `tests/ui/test_clipboard.c`, `tests/ui/test_icon_runtime.c`,
  `tests/ui/test_store_fault.c` (memory), Rust `overflow_is_typed`.
- Literal `"##"`: `tests/ui/test_skin.c`.
- Scroll anchoring: `tests/ui/test_scroll.c`, Rust
  `end_anchored_scroll_follows_growth`.
- Binding parity: the build itself; layout `align` and place geometry through
  Rust in `identity_and_diagnostics.rs`.
