---
id: ADR-0205
title: "Window presenters record their damage in the gfx ledger; the WSI is the only compositor damage channel"
status: accepted
date: 2026-12-09
scope: [window, gfx, tools, tests]
amends: [ADR-0149]
superseded_by: null
negative_knowledge: true
---

# ADR-0205: Window presenters record their damage in the gfx ledger

- Status: Accepted
- Date: 2026-12-09
- Deciders: Optics Architecture Working Group
- Consulted: `libs/window` (Wayland, Win32 and Cocoa presenters, frame
  mailbox), `libs/gfx` (frame damage ledger, incremental present)
- Informed: Core Engineering
- Amends: [ADR-0149](0149-damage-scoped-windowed-frames.md) (§7 "the Wayland
  paths additionally damage the compositor for each rectangle written", and
  "Incremental Vulkan presentation": "the caller continues to submit the same
  frame damage descriptor")

---

## Context and Problem Statement

ADR-0149 gave each gfx surface a damage ledger. `optics_gfx_surface_begin_frame`
takes the frame's damage in its descriptor and commits it to the epoch history
at submit. Three things derive from that history: the repaint scope
(`optics_gfx_frame_repaint_scope`), the present-time content copy, and the
damage the swapchain present hands the compositor through
`VkPresentRegionsKHR` (`optics_gfx_surface_scanout_damage`). A null descriptor
keeps the conservative contract: full damage.

No window presenter used that contract. All six begin-frame call sites passed
`nullptr`: two each in the Wayland, Win32 and Cocoa backends, covering the
mailbox presenter thread and the single-threaded path. Each one fed the
packet's damage straight into the canvas pass. The pass was correctly scoped,
but the ledger recorded every frame as full. So `frame_present_rectangles`
never found a region to send, and the WSI damaged the whole buffer on every
commit. On Wayland that was visible in the protocol stream:

```text
-> wl_surface.damage_buffer(542, 436, 384, 62)        # window backend
-> wl_surface.damage_buffer(556, 638, 538, 52)
-> wl_surface.damage_buffer(0, 0, 2147483647, 2147483647)   # Mesa WSI
-> wl_surface.commit()
```

The backend's own per-rectangle `wl_surface_damage_buffer` (ADR-0149 §7) was a
second damage channel. Wayland damage accumulates, so the WSI's full-buffer
damage always won. The compositor re-composited the whole window on every
frame. On a 120 Hz laptop panel whose GPU is held near 600–1150 MHz by a
platform power limit, that composite overran the vblank. The compositor's
flips then landed two vblanks after commit, and because a Wayland client is
paced by the compositor's frame callbacks, optics ran at 60 Hz. The trace
showed `cb_dt` ≈ `gap` ≈ 16.6 ms while optics' own build-plus-present took
under 0.5 ms.

The bug was invisible to every existing test. The gfx ledger is correct and
`test_frame_damage` proves it. The failure was entirely at the call sites,
which never told the ledger anything.

---

## Decision Drivers

1. One damage authority. What the pass writes, what the image copy repairs and
   what the compositor is told must come from one record, or they diverge
   silently.
2. The WSI owns the swapchain surface's commits. Anything else that damages
   that surface can only widen what the compositor repaints, never narrow it.
3. Mechanisms over exhortations. ADR-0149 already said "the caller continues to
   submit the same frame damage descriptor", and no caller did.

---

## Architectural Decisions

### 1. Presenters begin frames through one window-internal entry point

`libs/window/src/frame_mailbox.h` owns the presenter side of the contract:

- `optics_window_present_damage(state, pkt)`: the packet's device-pixel set, or
  the full extent when the surface no longer holds the packet's baseline
  (superseded packet, failed present, clear-colour change, never presented).
- `optics_window_frame_begin_desc(dmg)`: the `optics_gfx_frame_begin_desc` that
  records `dmg`. A set naming no rectangle is recorded as full, never as
  "nothing changed" (ADR-0149 negative knowledge).
- `optics_window_frame_begin(surface, dmg, &frame)`: the only begin-frame call
  under `libs/window`.
- `optics_window_frame_pass_scope(frame)`: the canvas pass's scope, read back
  from gfx's repaint scope. It is not the presenter's raw set. For a
  content-backed surface the two are equal; for a surface without a content
  image the scope also covers the history the acquired image missed, which the
  raw set never did.

A presenter computes its damage before begin. The single-threaded paths
therefore resolve the surface extent, clear colour and `has_host_content`
before acquiring an image. They are all known by then. If begin recreates the
swapchain, the ledger is reset and the frame repaints in full regardless.

### 2. The WSI is the only compositor damage channel

`wp_present_frame` no longer calls `wl_surface_damage_buffer`. The WSI commits
the buffer and damages it from `VkPresentRegionsKHR`, which gfx fills from the
ledger's history since the last successful present. That history includes
abandoned submissions, which per-frame damage never could. Without
`VK_KHR_incremental_present` the WSI damages the whole buffer, which is the
correct fallback, not a loss.

### 3. Enforced by the build

- `tools/check_library_purity.py` rule 6, run by `meson test` in the `lint`
  suite. Under `libs/window`, `optics_gfx_surface_begin_frame(` may appear only
  in `frame_mailbox.c`, and `wl_surface_damage(_buffer)(` may not appear at
  all. `--self-test` pins the matchers. Against the pre-ADR tree the rule
  reports 3 begin-frame calls and 2 damage calls in `app_wayland.c` alone.
- `tests/window/integration/test_present_damage.c` drives the presenter entry
  points on a headless gfx surface. It asserts that the pass scope covers the
  declared set and that the scanout damage after submit equals the declared
  set exactly, across the image rotation. It fails when the entry point
  passes a null descriptor (verified by reverting the call).
- `tests/window/test_frame_mailbox.c`
  (`test_present_damage_reaches_the_ledger_descriptor`) pins the pure
  descriptor resolution: set preserved, superseded baseline full, empty set
  full.

---

## Consequences

### Positive

- The compositor receives optics' real damage. On the Wayland session that
  exposed the bug, the protocol stream now carries
  `damage_buffer(168, 1572, 128, 54)` per frame instead of the whole buffer,
  and only the first frame is full. With the same example running, tessera's
  `commit_to_flip` went from 10–16 ms (flip interval 16 667 µs) to about 7 ms
  (8 333 µs). These numbers are field observations on one machine, not a CI
  measurement. The CI-checked property is the one `test_present_damage`
  asserts.
- The pass scope, the image repair and the compositor damage come from one
  record and cannot disagree.
- Win32 and Cocoa now feed the ledger as well, so their present-time content
  copy is scoped to the damage instead of the full extent.

### Negative & Trade-offs

- A presenter's damage must be known before an image is acquired. Every
  current input to it is, but a future presenter that wants to compute damage
  from the acquired image has to do so through gfx's repaint scope, not by
  rewriting the recorded damage.
- Compositor damage now depends on the driver honouring
  `VK_KHR_incremental_present`. Where it is absent the compositor receives
  full damage. That is what it effectively received before, so nothing
  regresses, but nothing improves either.

---

## Rejected Alternatives & Negative Knowledge

### 1. Keep the backend's `wl_surface_damage_buffer` alongside the WSI
- **Why considered**: it already existed, and it is the Wayland-native way to
  describe damage.
- **Why rejected**: the backend does not own the commit. Wayland damage
  accumulates until commit, so a WSI that damages the whole buffer defeats it
  unconditionally, and a WSI that sends regions makes it a duplicate. It is a
  second channel that can only ever widen.
  **Never damage a surface whose commits another component owns.**

### 2. Fix it in gfx: make a null begin descriptor mean "use the pass damage"
- **Why considered**: one change instead of six, and no call site can forget.
- **Why rejected**: the ledger records damage at begin. The image repair and
  the repaint scope are computed there, before any pass exists, and a frame can
  run several passes into different destinations. Inferring the frame's
  damage from its passes would make the frame describe itself after
  the fact. A pass's scope is per destination (ADR-0149 §5), so the passes of
  one frame do not even define a single answer. The null descriptor's
  full-damage contract is what keeps one-off callers (examples, tests) correct.

### 3. Collapse the damage set to a bounding box for the present
- **Why considered**: `VkPresentRegionsKHR` and some compositors handle few
  rectangles best.
- **Why rejected**: ADR-0143, and ADR-0149's rejected alternative 3. The box of
  two distant bands is
  nearly the whole surface. gfx already sends the disjoint set, rounded
  outward and clipped.

### Negative knowledge

- **A correct ledger proves nothing about its callers.** `test_frame_damage`
  passed throughout while every real presenter bypassed it. Pin the property
  at the boundary the user sees, here the damage a present reports.
- **When a client is paced by compositor frame callbacks, its frame rate is the
  compositor's flip rate.** A client-side trace showing `cb_dt == gap` with a
  sub-millisecond build means the time is spent in the compositor. Look at
  what the client asks the compositor to do (its damage) before tuning the
  client's own pacing.
