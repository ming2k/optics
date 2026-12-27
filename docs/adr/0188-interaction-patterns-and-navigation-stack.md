---
id: ADR-0188
title: "The interaction-patterns layer and a navigation stack with focus restoration"
status: accepted
date: 2026-11-30
scope: [ui, docs]
amends: [ADR-0081, ADR-0082]
superseded_by: null
negative_knowledge: true
---

# ADR-0188: The interaction-patterns layer and a navigation stack

- Status: Accepted
- Date: 2026-11-30
- Deciders: Optics Architecture Working Group
- Consulted: ui layout, ui interaction, patterns, Rust bindings
- Informed: Core Engineering
- Amends: [ADR-0081](0081-lens-unified-fluent-flex-containers-and-component-orthogonality.md), [ADR-0082](0082-lens-minimal-orthogonal-components-and-single-descriptor-api.md)
- Amended by: [ADR-0198](0198-retained-state-destructors-and-reachable-routes.md)
  (`out_reachable`: the routes the history can still reach, so the host keeps
  what it holds per route while listed and disposes it once not)

---

## Context and Problem Statement

`<optics/ui/patterns.h>` ships seven compound patterns — segmented control,
virtual-grid math, tab strip, split pane, data grid, tree view, menu — each
cited as `ADR-Pattern-001` … `ADR-Pattern-007`. **None of those identifiers
resolves**: `grep -r "ADR-Pattern" docs/` returns nothing. The layer that
carries the most interaction semantics in the UI engine therefore has no
decision record at all, which violates the clean-epistemic-lineage rule in
`docs/dev/standards/adr.md`.

The layer is also incomplete in exactly one place that every desktop
application hits: **navigation**. Applications switch between pages by
hand — `examples/showcase/widget_gallery/main.c:257` is a `switch (page)`
inside the build callback — and nothing saves or restores focus across the
swap, bounds the history, or tells the host a route change happened. The
primitives to do it correctly already exist (stable ids, `optics_ui_set_focus`,
`optics_ui_scroll_to`, per-frame arena, band-localized damage), but they are
not assembled, so each application re-derives the same bug-prone loop.

---

## Decision Drivers

1. **One owner for interaction semantics.** A compound pattern that decides
   hit zones, keyboard traversal and damage must be a library contract, not
   copy-pasted host code.
2. **No URL router.** `ui` is headless and has no notion of a document, a URL,
   or a process. Deep links are the host's mapping from its own identifiers to
   a route index; a router in the engine would invent a second identity system.
3. **Focus is the accessibility contract.** A page swap that loses focus
   silently strands keyboard and screen-reader users. Restoration is part of
   the pattern, not an application courtesy.
4. **Damage stays localized.** A route swap must repaint the page area, not
   the window, and must reuse the existing ABS-subtree damage rule
   (ADR-0143) rather than inventing a second invalidation channel.

---

## Architectural Decisions

### 1. The patterns layer is ADR-0188, and its citations resolve

`<optics/ui/patterns.h>` is the sanctioned home for compound interaction
models. Its header citations become a single reference to this ADR; the twelve
patterns it defines are:

| Pattern | API | Contract |
|---|---|---|
| Segmented control | `optics_ui_segmented_control` | exclusive choice, unified frame |
| Virtual grid math | `optics_ui_virtual_grid_calc` | column/row/padding plan, no drawing |
| Tab strip | `optics_ui_tab_strip` | select/close/new/move actions |
| Split pane | `optics_ui_split_handle` | clamped interactive divider |
| Data grid | `optics_ui_datagrid` | sortable columns, virtualization; ROLE_TABLE of content-named ROLE_ROWs |
| Tree view | `optics_ui_tree_view` | expand/collapse, keyboard traversal, stable per-item ids; ROLE_TREE of ROLE_TREEITEMs |
| Menu / menubar | `optics_ui_popup_menu`, `optics_ui_menubar` | overlay band placement; ROLE_MENU of ROLE_MENUITEMs, items outside the tab sequence |
| Combobox | `optics_ui_combobox`, `optics_ui_search_select` | A ROLE_DISCLOSURE trigger opens an anchored transient. Up/Down skips disabled rows, Enter commits, Escape dismisses. |
| Toast queue | `optics_ui_toast_push`, `optics_ui_toast` | bounded host-owned queue, dt-aged, bottom-right BAND_NOTIFY stack with per-card dismissal |
| Command palette | `optics_ui_palette` | modal substring-filtered list, query field, Up/Down/Enter/Escape, scroll-follow; ROLE_DIALOG with a caller-set accessible name |
| Progress | `optics_ui_progress` | determinate and indeterminate bar; ROLE_PROGRESS with the percentage (or "in progress") as its value, never a slider |
| Badge | `optics_ui_badge` | filled/outlined status pill as a styled label; ROLE_LABEL |

All twelve obey the same shape (identity seed first, caller-owned in-out state
pointers, `0` = theme default), which is what lets the Rust `patterns` module
mirror them one-to-one.

Searchable choices keep the query local to one opening. The field receives
focus, and only visible result rows plus overscan enter layout. Filtering
retains original indices and disables no additional items. A trailing icon
can show a host-provided sample. The Rust builder exposes this behavior
through `ComboBox::searchable`.

### 2. Navigation is a stack of opaque route indices

```c
#define OPTICS_UI_NAV_MAX_DEPTH 16

typedef struct optics_ui_nav_opts {
    const char *id;          /* identity seed; nullptr = "nav" */
    uint32_t route_count;    /* size of the host's route table */
    uint32_t *route;         /* required, in-out: current route index */
    bool *out_back;          /* optional: history available behind */
    bool *out_forward;       /* optional: history available ahead */
    bool *out_changed;       /* optional: a route change landed this frame */
} optics_ui_nav_opts;

OPTICS_UI_API bool optics_ui_nav_begin(optics_ui *ui, const optics_ui_nav_opts *opts);
OPTICS_UI_API void optics_ui_nav_end(optics_ui *ui);
OPTICS_UI_API bool optics_ui_nav_push(optics_ui *ui, uint32_t route);
OPTICS_UI_API bool optics_ui_nav_replace(optics_ui *ui, uint32_t route);
OPTICS_UI_API bool optics_ui_nav_back(optics_ui *ui);
OPTICS_UI_API bool optics_ui_nav_forward(optics_ui *ui);
```

Rules:

- **The route space belongs to the host.** `ui` stores only indices in
  `[0, route_count)`; an out-of-range request is refused (`false`) and the
  current route is unchanged. There is no string parsing, no pattern matching,
  no serialization.
- **The stack lives in the nav node's retained state**
  (`optics_ui_node_state`), not in the host struct: depth cap
  `OPTICS_UI_NAV_MAX_DEPTH`, push past the cap drops the oldest entry, a new
  push after `back` truncates the forward tail (browser semantics).
- **Focus is per entry.** On a route change the departing entry stores
  `ui->focused_id`; the arriving entry restores it when that id is still a
  live node, and otherwise clears focus, so keyboard users are never
  stranded on a dead id (the next Tab starts from the top of the page).
- **Scroll is not serialized.** Scroll offsets live in each scroll node's
  retained state; a route revisited inside the 8-frame leave grace keeps them,
  a route evicted beyond it does not. Hosts that need durable scroll restore
  call `optics_ui_scroll_to` on entry — a documented, one-call contract rather
  than a hidden second store.
- **`out_changed` is edge-triggered** for exactly one frame, so a host can
  start its own transition animation or issue a one-shot accessibility
  announcement.
- **`replace` carries no focus.** The replaced entry is gone, so the new
  page starts unfocused rather than inheriting the old page's focus id.
- **Scopes nest.** `nav_begin` remembers the enclosing scope and `nav_end`
  restores it, so commands after an inner scope closes act on the outer one.

### 3. Damage and identity

The nav scope is an ordinary container (`optics_ui_column_begin` semantics)
with `box.id` = the nav id. A route change therefore marks the container's
child sequence changed, and ADR-0143's rules report **the page rect only**;
leaving children report themselves through the leaving-node scan. No new
damage channel, no full-viewport fallback.

### 3a. One convention for every pattern (amended 2026-12-01)

Every pattern scopes its parts under its `id` on the id stack
(`optics_ui_push_id`), never by string concatenation, and keeps retained
state in a dedicated state node (`optics_ui__store_touch` on a child id), never
on a widget node whose single `optics_ui_node_state` slot another subsystem may
own. Floating surfaces (menu, combobox popup, toast, palette) cast
`theme.shadow_overlay`; status colours come from `theme.color_success` /
`color_warning` / `color_error`. A pattern that paints a surface is a
container (only containers paint `box.style` surface atoms), and the caller's
own style atoms override the pattern's defaults.

### 4. Tests are the contract

`tests/ui/test_nav.c` (registered in `tests/ui/meson.build`) asserts:
push/replace/back/forward transitions and return values; the depth cap and
forward-tail truncation; focus save/restore across a swap including the
dead-id fallback; that `replace` clears focus; that nested scopes hand
commands back to the outer scope; `out_changed` edge behaviour; and that a
route swap with a fixed layout reports damage bounded by the page rect (never
the viewport).

---

## Consequences

### Positive

- Every `ADR-Pattern-00N` citation now resolves, and the layer's contracts are
  auditable.
- Applications stop re-deriving navigation, and keyboard/AT users keep focus
  across page swaps by default.
- The engine stays document-free: no URL/route-string identity leaks into a
  headless UI library; deep links remain a host concern.

### Negative & Trade-offs

- A fixed 16-entry depth is a policy choice; deeper histories return `false`
  rather than growing a heap allocation. Hosts with a longer history keep
  their own stack and call `optics_ui_nav_replace`.
- Route subtrees that stay away longer than the leave grace lose their scroll
  state. This is the same lifecycle every ui node has (ADR-0038); durability
  belongs to the host model. ADR-0198 gives that model its disposal signal:
  `out_reachable` lists every route the history can still reach, and anything
  kept for a route not listed is disposable.

---

## Rejected Alternatives & Negative Knowledge

### 1. A URL router inside `ui`

- **Why considered**: one obvious way to express "where am I", and every web
  developer knows it.
- **Why rejected**: it would put string parsing, pattern matching and a
  document identity system inside a headless UI engine, duplicate the host's
  own routing model, and make the Rust bindings carry a second identity.
  `ui` cannot know what a URL means; the host can.

### 2. Keep navigation in application code

- **Why considered**: zero API surface, zero risk.
- **Why rejected**: it is what exists today, and it demonstrably loses focus
  and re-implements history per application. Focus restoration is an
  accessibility requirement, not an application preference; leaving it
  unowned is how it gets dropped.

### 3. Render every route and hide inactive ones to preserve state

- **Why considered**: state preservation for free.
- **Why rejected**: layout and memory would scale with history depth, every
  hidden page would keep participating in the zero-allocation steady-state
  walk, and interaction scoping would need a second visibility mechanism.

---

## Links

- Related Standards: [API Design](../dev/standards/api-design.md),
  [ADR Standards](../governance.md#decisions), [Testing](../dev/guides/testing.md)
- Related ADRs: [ADR-0026](0026-lens-id-system.md),
  [ADR-0027](0027-lens-retained-store.md),
  [ADR-0038](0038-lens-node-state-gc.md),
  [ADR-0143](0143-regional-damage-rect-lists-and-paint-bounds-localization.md)
- Implementation: `libs/ui/src/patterns/nav.c`,
  `libs/ui/include/optics/ui/patterns.h`, `tests/ui/test_nav.c`
