---
id: ADR-0187
title: "Presentation timing: one pulse contract, real sources, and an honest degradation"
status: accepted
date: 2026-11-30
scope: [gfx, window]
superseded_by: null
negative_knowledge: true
---

# ADR-0187: Presentation timing — one pulse contract, real sources

- Status: Accepted
- Date: 2026-11-30
- Deciders: Optics Architecture Working Group
- Consulted: gfx present path, window backends, pacer tests
- Informed: Core Engineering
- Supersedes: [ADR-0122](0122-compositor-driven-presentation-pacing.md)

---

## Context and Problem Statement

ADR-0122 is the pacing authority, and several of its load-bearing claims are
not true of the code:

| ADR-0122 claim | Code reality |
|---|---|
| A `iris_vsync_pulse` callback carrying `target_presentation_ns` and `display_refresh_hz` | No such type. The pacer is a pure pull state machine: `optics_window_pacer_tick(inputs) -> decision` (`display_pacer.h:82-208`). |
| macOS integrates `CAMetalDisplayLink`/`CVDisplayLink` (INV-PACE-02) | Neither symbol exists in `libs/`. Cocoa passes `have_pulse_source = false` (`app_cocoa.m:1957,2026`): timer-driven wall clock. |
| Windows uses a `DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT` | No DXGI swapchain exists; presentation is Vulkan WSI. `DwmFlush()` after present is the only VBlank coupling (`app_win32.c:1946-1955`), and `have_pulse_source = false`. |
| Animations integrate against the projected moment photons leave the glass (INV-PACE-04) | `sim_time_ns` is the compositor's **last** `wl_callback.done` timestamp (Wayland) or plain wall clock (Win32/Cocoa). There is no present-timing source at all: `VK_KHR_present_wait`, `VK_KHR_present_id`, `VK_GOOGLE_display_timing` and `VK_EXT_present_timing` are never queried (`grep` over `libs/`: zero hits). |
| `wl_surface.frame` synchronizes presentation | It gates the **paint decision**; the actual present is on a `MAILBOX`/`IMMEDIATE` swapchain (`vsync = false` in all three backends; `surface.c:353-381`). The display never gates `vkQueuePresentKHR`. |

What is real and good: the pacer's no-spin invariant
(`wait_timeout_ns >= 1`), refresh discovery from `wl_output.mode` /
`EnumDisplaySettings` / `CGDisplayModeGetRefreshRate`, Wayland pulse-driven
cadence, and the zero-render skip. The defect is not the scheduler — it is the
**claim of hardware lockstep** and the absence of a present-timing source that
could ever justify it.

---

## Decision Drivers

1. **Never claim a projected present time without a source.** Animation
   correctness depends on what `dt` means; the pacer must know, and so must the
   reader.
2. **One pulse contract, three honest implementations.** A backend either
   delivers real pulses or declares `have_pulse_source = false` and runs the
   display-aligned timer. There is no third state and no half-claim.
3. **Present completion is a gfx capability, not a window guess.** Only the
   layer that owns the swapchain and the queue can wait for a present id.
4. **The display is allowed to be the authority.** FIFO at the swapchain is the
   floor; `present_wait` + `present_id` is the ceiling; the timer is the
   fallback.

---

## Architectural Decisions

### 1. The pacer is a scheduler; its clock is named

`optics_window_pacer_tick` keeps its pull shape. The meaning of
`sim_time_ns` becomes explicit in the API and in `display_pacer.h`:

- `pulse_fired` ⇒ `sim = pulse_time_ns` (the compositor's last presented/clocked
  instant);
- otherwise `sim = now_ns`.

A new input field records the source so tests and the inspector can distinguish
them:

```c
typedef enum optics_window_time_source : uint32_t {
    OPTICS_WINDOW_TIME_WALL = 0,       /* monotonic clock */
    OPTICS_WINDOW_TIME_COMPOSITOR = 1, /* wl_surface.frame / display pulse */
    OPTICS_WINDOW_TIME_PRESENT = 2,    /* actual presented timestamp */
} optics_window_time_source;

/* in optics_window_pace_inputs */
optics_window_time_source time_source;
int64_t presented_time_ns; /* 0 = unknown; the last completed present */
bool present_dropped;      /* the backend observed a dropped/duplicated frame */
```

INV-PACE-04 is restated truthfully: **animations integrate against the best
available instant, and the pacer names which one it used.** "Projected scanout"
is only claimed when `time_source == PRESENT` and the backend has a projected
time (`next_expected_ns`, below).

### 2. gfx exposes present completion and timing as an optional capability

New optional semantic feature (same mechanism as dma-buf,
`core.h:667-679`, `device.c:742-749`):

```
OPTICS_GFX_DEVICE_FEATURE_PRESENT_TIMING
  bundle: VK_KHR_present_id + VK_KHR_present_wait
          (+ VK_GOOGLE_display_timing when advertised)
```

No public present-id, present-wait or timing entry point exists until the
feature does (amended 2026-12-01). Stage 1 shipped three such functions that
could only degrade — `optics_gfx_frame_present_ex` (which also broke the
descriptor rule's ban on `_ex` variants), `optics_gfx_surface_wait_present`
and `optics_gfx_surface_present_timing` — and they were deleted with
descriptor tag 56 retired. A function whose only behaviour is "unsupported"
is the no-op field this ADR rejects (Rejected Alternatives 1 and 5).

The stage-2 surface is designed and landed together with the device feature
and its windowed test, under these rules:

- Presenting with an id or a deadline is a **field of a descriptor taken by
  `optics_gfx_frame_present`** itself, never a suffixed variant
  (`docs/dev/standards/api-design.md`).
- Waiting for a present id and sampling timing are gfx calls on the surface;
  a device without the feature refuses them by name
  (`OPTICS_GFX_ERROR_UNSUPPORTED`), never by a silent immediate return.
- `present_id` is monotonic per surface and never reused; waiting on an id
  that has not been submitted is `OPTICS_GFX_ERROR_OUT_OF_RANGE`.
- Timestamps are on the `CLOCK_MONOTONIC` timebase that
  `optics_window_now_ns` reads, so pacer inputs and present feedback compare
  directly.

What stage 1 keeps: the chosen present mode is in `optics_gfx_surface_info`
(`present_mode`) so a host can see that `vsync = false` produced MAILBOX and
therefore that "FIFO blocking" is not the pacing source.

### 3. Window backends: real source or declared fallback

- **Wayland (real, upgraded).** `wp_presentation_feedback.presented` already
  carries `tv_sec_hi/tv_sec_lo/tv_nsec/seq/flags`
  (`app_wayland.c:2138-2149`) and currently discards all but `refresh`. It
  now records `presented_time_ns`, the sequence delta as `dropped_count`, and
  feeds `time_source = PRESENT` when a feedback associated with the presented
  frame arrives. `wl_surface.frame` remains the paint-decision pulse.
- **Win32.** `have_pulse_source = false` stays until either `present_wait`
  (when the device advertises it) or a VBlank wait exists. `DwmFlush` is
  documented as a post-present CPU block, not a pulse. When
  `PRESENT_TIMING` is enabled, the presenter thread waits on the stage-2
  present-id wait (§2) for the frame it just submitted and feeds
  the resulting timestamp back as `presented_time_ns`.
- **Cocoa.** Same rule via MoltenVK: `have_pulse_source = false` until
  `present_wait` is available; no `CVDisplayLink` claim until a display-link
  implementation exists and is tested on the macOS lane.
- **Uniform rule.** `have_pulse_source == true` requires a real event that
  arrives once per display interval **and** a test naming it. Otherwise the
  timer runs and the ADR says so.

### 4. Capability surface

`OPTICS_WINDOW_CAP_PRESENT_TIMING` is appended (never inserted) to
`optics_window_capability`. Degradation: `optics_window_supports` answers `0`;
the host uses `OPTICS_WINDOW_TIME_WALL` and treats `present_timing` as unknown.
The inspector's Frame panel renders unknown as "n/a" (ADR-0189).

### 5. Implementation status (checkable)

**Stage 1 landed** (2026-11-30, amended 2026-12-01):

- `optics_gfx_surface_info.present_mode` reports the mode the swapchain was
  actually created with (`NONE` for offscreen), so `vsync = false` no longer
  implies "MAILBOX" without evidence. Verified by
  `tests/gfx/integration/test_offscreen.c`.
- The pacer's `time_source` / `presented_time_ns` / `present_dropped` inputs
  and the decision's echoed `time_source` name the clock actually used
  (COMPOSITOR/PRESENT only with a real pulse, WALL otherwise). Verified by
  `tests/window/test_display_pacer.c`.
- One monotonic clock, `optics_window_now_ns` (`libs/window/src/time.c`),
  replaces the three per-backend copies; every pacing deadline and the app
  shell's build timing read it. Verified by `tests/window/test_clock.c`.
- The degraded-only present entry points from the first stage-1 landing are
  deleted (§2).

**Stage 2 pending:**

- `OPTICS_GFX_DEVICE_FEATURE_PRESENT_TIMING` (VK_KHR_present_id +
  VK_KHR_present_wait, + VK_GOOGLE_display_timing when advertised), a present
  id counter per surface, a real wait, and the public surface of §2.
- Wayland `wp_presentation_feedback.presented` timestamps captured instead of
  discarded (`app_wayland.c`), feeding `presented_time_ns` with
  `time_source = PRESENT`.
- Win32/Cocoa present-wait pacing; until then their tables keep
  `have_pulse_source = false` and the timer path.

The gating lane is headless weston (`weston --backend=headless`) supplying a
real `vk_surface_khr`: reproducible in CI with no display hardware. No status
document may claim stage 2 before that lane and its tests exist.

---

## Consequences

### Positive

- The pacing document stops asserting hardware lockstep the code does not have,
  and every backend states which clock it actually uses.
- Present completion and projected timing become a first-class gfx capability
  (stage 2) instead of a window-layer guess, and until then the public header
  promises nothing the code cannot do.
- Stage 2 makes deadlines expressible, which is the prerequisite for media
  cadence and low-latency pen input.

### Negative & Trade-offs

- Present-timing extensions are unevenly supported (MoltenVK, some compositors,
  some drivers); hosts must handle `UNSUPPORTED` on every path.
- `present_wait` blocks a thread; it belongs on the presentation thread, never
  the UI thread, which the API documents.
- Adding `present_mode` to `surface_info` is an ABI append; zero-init callers
  are unaffected.

---

## Rejected Alternatives & Negative Knowledge

### 1. Keep ADR-0122 and add the missing types as no-ops

- **Why considered**: least churn.
- **Why rejected**: a no-op `target_presentation_ns` is worse than no field —
  it invites animation code to trust a deadline nobody computes, which is the
  same class of failure as the capability lie in ADR-0191.

### 2. Emulate present timing with `vkQueuePresentKHR` return time

- **Why considered**: works everywhere without extensions.
- **Why rejected**: the return time is when the driver accepted the submission,
  not when the display consumed it; queued frames make it arbitrarily wrong,
  and it would reintroduce the phase drift ADR-0122 was written to remove.

### 3. Turn `vsync = true` on and let FIFO block the presenter thread

- **Why considered**: the oldest trick in the book.
- **Why rejected**: it serializes the present thread against the display and
  destroys the dual-thread pipeline's pipelining (ADR-0124); it also cannot
  report a timestamp. The right source is a present id, not a blocking present.

### 4. Claim `CVDisplayLink` on Cocoa without implementing it

- **Why considered**: ADR-0122 already claims it.
- **Why rejected**: that is precisely the defect being retired. A claim without
  a symbol is negative knowledge, not a plan.

### 5. Ship the present-timing entry points before the feature

- **Why considered**: callers could be written against the final shape early,
  and the degradation contract would be tested from day one.
- **Why rejected** (tried in the first stage-1 landing, then deleted): no
  device enabled the feature, so every call was a pass-through or a refusal.
  The functions froze an ABI that no implementation had validated, and the
  pass-through needed an `_ex` variant the descriptor rule forbids. The
  degradation contract is only meaningful next to the path that does not
  degrade.

---

## Links

- Related ADRs: [ADR-0122](0122-compositor-driven-presentation-pacing.md)
  (superseded), [ADR-0124](0124-dual-thread-ui-and-presentation-pipeline.md),
  [ADR-0168](0168-exported-dmabuf-image-leases.md),
  [ADR-0189](0189-introspection-contract-and-runtime-inspector.md)
- External: `VK_KHR_present_wait`, `VK_KHR_present_id`,
  `VK_GOOGLE_display_timing`, Wayland `wp_presentation`
- Implementation: `libs/gfx/src/core/frame.c`, `libs/gfx/src/core/surface.c`,
  `libs/window/src/display_pacer.h`, `libs/window/src/app_wayland.c`,
  `libs/window/src/app_win32.c`, `libs/window/src/app_cocoa.m`,
  `tests/window/test_display_pacer.c`
