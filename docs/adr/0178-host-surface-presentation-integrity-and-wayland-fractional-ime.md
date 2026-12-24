---
id: ADR-0178
title: "Host-Surface Presentation Integrity, Atomic Wayland Commits, Native Fractional Scaling, and Custom-Surface IME"
status: accepted
date: 2026-11-29
scope: [window, ui, app, rust]
amends: [ADR-0124, ADR-0127, ADR-0149, ADR-0057]
superseded_by: null
negative_knowledge: true
---

# ADR-0178: Host-Surface Presentation Integrity, Atomic Wayland Commits, Native Fractional Scaling, and Custom-Surface IME

- Status: Accepted
- Date: 2026-11-29
- Deciders: Optics Architecture Working Group
- Consulted: Platform shell (`window`), UI engine (`ui`), Application shell (`app`), Rust bindings
- Informed: Core Engineering
- Amends: [ADR-0124](0124-dual-thread-ui-and-presentation-pipeline.md), [ADR-0127](0127-decoupled-host-canvas-recording-and-pull-driven-presentation-pacing.md), [ADR-0149](0149-damage-scoped-windowed-frames.md), [ADR-0057](0057-paste-drain-and-caret-rect-for-app-surfaces.md)

---

## Context and Problem Statement

Real-world desktop applications combining `optics-ui` chrome with a host-recorded `optics-gfx` display list (such as a custom document editor canvas) exposed four structural defects in the dual-thread presentation and Wayland shell paths:

1. **Localized UI damage clipped away host canvas updates**: In the decoupled presenter path (`pl.has_presenter_thread`), all three backends (`app_wayland.c`, `app_win32.c`, `app_cocoa.m`) copied `pkt->force_paint = surface_forced` without accounting for `has_host_content` (unlike the single-threaded path's `localize = !surface_forced && !has_host_content`). Any minor UI chrome change (e.g., a status-bar word counter incrementing on every keystroke) yielded a small non-empty `optics-ui` damage rect, scissoring the entire Vulkan pass and `wl_surface_damage_buffer` to the status bar while silently discarding all host canvas updates until a later frame with zero UI damage (such as a caret blink flip) fell back to full-extent painting.
2. **Wayland cross-thread `wl_surface` race and misaligned `wl_surface.frame` commits**: In `app_wayland.c`, the UI thread called `wp_request_pulse` + `wl_surface_commit(pl.surface)` immediately after posting `present_sem`, racing with the presenter thread's `wl_surface_damage_buffer` + `optics_gfx_frame_present` (`vkQueuePresentKHR`) on the same `wl_surface` and attaching `wl_surface.frame` to an empty commit instead of the presented buffer.
3. **Custom editing surfaces could not activate Wayland IME**: `optics_ui_set_caret_rect` recorded only caret geometry while leaving `ui->text_context.utf8 == nullptr`. Because `im_frame_update` gated `zwp_text_input_v3_enable` on `pl->kb_focused && ctx.utf8 != nullptr`, custom canvas editors could never activate CJK/IME composition on Wayland; furthermore, `im_frame_update` emitted redundant `zwp_text_input_v3_set_cursor_rectangle` + `commit` pairs on every frame even when the caret was stationary.
4. **Integer-rounded HiDPI on fractional Wayland outputs**: `app_wayland.c` bound `wp_fractional_scale_v1` but rounded `scale / 120.0f` to an integer `buffer_scale`, blurring or mis-sizing applications on 1.25× / 1.5× / 1.75× displays.

---

## Decision Drivers

1. **Zero silent frame drops for host-recorded canvases** across all windowing backends and threading modes.
2. **Thread-safe, atomic Wayland surface commits** with zero priority inversion on the lockless mailbox handoff.
3. **First-class IME parity** between built-in `optics-ui` text widgets and host-owned editing canvases, with zero steady-state heap allocations.
4. **Pixel-sharp native fractional scaling** on Wayland compositors advertising `wp_fractional_scale_v1` + `wp_viewporter`.

---

## Architectural Decisions

### 1. Opaque Host Content Unconditionally Forces Full-Extent Damage
- `optics_window_frame_packet_damage()` in `libs/window/src/frame_mailbox.c` treats `pkt->host_list != nullptr` identically to `pkt->force_paint`, returning `dmg.full = true` regardless of `pkt->damage_count`.
- All three backends (`app_wayland.c`, `app_win32.c`, `app_cocoa.m`) set `pkt->force_paint = surface_forced || has_host_content` and skip redundant `optics_window__ui_damage_rects` walks when `pkt->force_paint` is true.
- Verified by `test_host_list_forces_full_damage` in `tests/window/test_frame_mailbox.c`.

### 2. Serialized Wayland Surface Mutation & Single-Commit Frame Pacing
- `wp_platform` owns a dedicated `surface_mutex` serializing `wl_surface_*` mutations between the UI thread and presenter thread.
- In decoupled presenter mode, the UI thread arms `wl_surface.frame` (`wp_request_pulse`) under `surface_mutex` **before** posting `present_sem` and does **not** issue a bare `wl_surface_commit`. The presenter thread applies `wl_surface_damage_buffer` and calls `optics_gfx_frame_present` under `surface_mutex`, committing buffer, damage, and frame callback atomically in one compositor transaction.
- Every `wl_surface.frame` grant gets a monotonic token (`wp_platform.pulse_token`), and each published packet records the token its commit delivers (`optics_window_frame_packet.pulse_token`; set under `surface_mutex`, so a grant requested by an earlier coalesced or failed packet rides with the next one). The presenter publishes the newest committed token on success and the stranded token on failure.
- If presentation aborts before commit (e.g., `OPTICS_GFX_ERROR_SURFACE_LOST`), the presenter posts a main-thread wakeup (`wp_presenter_on_present_aborted`) that cancels the pending grant **only if** it is still that exact grant and no later packet has committed it meanwhile (`optics_window_pulse_abort_applies`, a pure predicate in `frame_mailbox.h`). An unconditional cancel would race a newer packet that already delivered the grant and drop a live pulse, stalling the cadence instead of rescuing it. Verified by `test_pulse_abort_targets_only_the_stranded_grant` in `tests/window/test_frame_mailbox.c`.

### 3. Public Host IME Text Context (`optics_ui_set_text_context`) & Cursor Memento
- Add public `optics_ui_text_context_opts` and `optics_ui_set_text_context(optics_ui *, const optics_ui_text_context_opts *)` in `<optics/ui.h>` (mirrored as `Frame::set_text_context` in `optics-ui`).
- The UTF-8 slice is copied into the per-frame arena, keeping steady-state frames zero-allocation while ensuring host stack strings remain valid through `im_frame_update`. On arena exhaustion the context is dropped entirely (and the frame reports `optics_ui_overflowed`): reporting `len` over a shorter fallback buffer would send the platform IME reading past its end.
- `im_frame_update` memoizes the last sent integer cursor rectangle (`im_cursor_x/y/w/h`) and emits `zwp_text_input_v3_set_cursor_rectangle` + `commit` only on change.
- Verified by `test_host_set_text_context` and `test_host_set_text_context_arena_exhaustion` in `tests/ui/test_clipboard.c`.

### 4. Native Wayland Fractional Scaling via `wp_viewporter`
- Bind `wp_viewporter` alongside `wp_fractional_scale_v1` in `libs/window/meson.build` and `app_wayland.c`.
- Replace integer `wp_platform.buffer_scale` with floating-point `wp_platform.scale`.
- When both globals are present, keep `wl_surface_set_buffer_scale(surface, 1)`, set `wp_viewport_set_destination(viewport, width, height)`, and size the swapchain to `lroundf(width * scale) × lroundf(height * scale)`. Fall back cleanly to integer `wl_surface_set_buffer_scale` when `wp_viewporter` is absent, with the buffer exactly `logical × buffer_scale`.
- **Surface geometry is committed only with the buffer it describes.** Buffer scale, viewport destination, and opaque region are double-buffered `wl_surface` state applied by the next commit, whatever buffer that commit carries. The event loop therefore never stages them when a scale or size changes. It only updates its own state. The geometry is derived from the size, scale, and viewport mode the packet was rendered for (`optics_window_frame_packet.fractional_viewport` travels with `width`, `height`, `scale`). It is reconciled against the swapchain extent actually acquired, and staged under `surface_mutex` immediately before that buffer's present (`wp_present_frame`, used by the presenter thread and the single-thread fallback alike). Unchanged geometry is not re-sent. A buffer-less pacing commit first restores the geometry of the buffer that is still attached (`wp_commit_without_buffer`) if a staged geometry never reached the compositor. The value rules live in `libs/window/src/surface_geometry.h` and are verified by `tests/window/test_surface_geometry.c`, including an exhaustive sweep showing that the reconciled geometry legally describes every extent.

### 5. Demand-Driven Host Wakeups (`optics_window_schedule_wake_ms`) & Overlay Query (`optics_ui_has_open_overlay`)
- Add `optics_window_schedule_wake_ms(uint32_t delay_ms)` across all three backends (`app_wayland.c`, `app_win32.c`, `app_cocoa.m`) and `optics_window::schedule_wake_ms(u32)` in Rust so fully quiescent single-scene apps (0% idle CPU) can still arm exact one-shot deadlines for host-owned caret blink flips or debounced autosave timers without falling back to a continuous `RecordHost` idle tick.
- The deadline rules live once, as pure helpers in `libs/window/src/display_pacer.h` (`optics_window_wake_merge`, `optics_window_wake_clamp`, `optics_window_wake_take_due`, `optics_window_wake_ns_to_ms_ceil`) shared by all three backends: the earliest request wins, a zero delay is raised to `OPTICS_WINDOW_WAKE_MIN_NS` (1 ms) so the loop never polls without blocking, an indefinite wait is bounded by the deadline, and a reached deadline runs exactly one build before it is cleared. Verified by `test_host_wake_deadline` in `tests/window/test_display_pacer.c`.
- Add `optics_ui_has_open_overlay(const optics_ui *)` (and `Frame::has_open_overlay()` in Rust) so custom viewports never intercept keyboard or pointer input while a popup menu or modal dialog is open. Verified by `test_has_open_overlay` in `tests/ui/test_compositional_cmds.c`.

---

## Consequences

### Positive
- Eliminates the multi-hundred-millisecond input batching / delayed appearance bug in hybrid `optics-ui` + `record` applications.
- Eliminates cross-thread Wayland `wl_surface` races and misaligned empty commits.
- Enables full Wayland CJK/IME composition on custom editor canvases without per-frame protocol spam.
- Produces native crisp rendering on 1.25×, 1.5×, and 1.75× Wayland outputs.

### Negative & Trade-offs
- Hybrid `optics-ui` + `record` frames currently repaint full extent whenever `record` is active; future work may introduce explicit host-supplied damage rects on `RecordHost` if profiling warrants it.
- Acquiring `surface_mutex` on Wayland serializes only the brief `wl_surface_*` marshaling around present/resize; the triple-buffered mailbox remains wait-free.

---

## Rejected Alternatives & Negative Knowledge

### 1. Ask host applications to suppress UI chrome changes while typing
- **Why considered**: Avoiding UI damage during typing would incidentally make `damage_count == 0`, triggering full-extent fallback.
- **Why rejected**: Broken by construction — any UI indicator (word count, modified dot, cursor hover) would break host canvas rendering again. Damage localization must never under-cover pixels the UI layer does not own.

### 2. Re-issue `wl_surface_frame` from the presenter thread
- **Why considered**: Avoids coordinating `wl_surface.frame` between UI and presenter threads.
- **Why rejected**: `wl_callback_add_listener` on a surface attached to the main thread's default event queue races with `wl_display_dispatch_pending` on the main thread unless a separate proxy wrapper queue is maintained. Arming the callback on the main thread before `sem_post` keeps all listener registration single-threaded while letting `vkQueuePresentKHR` perform the sole commit.

### 3. Keep `optics_ui_set_caret_rect` implicitly setting an empty `text_context`
- **Why considered**: Activates Wayland IME without adding a new API.
- **Why rejected**: Conflates caret geometry with surrounding-text ownership and breaks IMEs that rely on `set_surrounding_text` and `multiline` content hints. Explicit `optics_ui_set_text_context` matches the single-descriptor contract and supplies full IME context.

### 4. Apply the new buffer scale / viewport destination when the scale or size changes
- **Why considered**: The obvious place: the event loop learns the new scale (or configure size) and immediately calls `wl_surface_set_buffer_scale` / `wp_viewport_set_destination` (+ `wl_surface_commit`).
- **Why rejected (negative knowledge)**: The buffer on screen, and any packet still in flight on the presenter, was rendered at the old geometry. In fractional mode the compositor showed it stretched to the new destination for a frame. In integer mode, committing a buffer of `1001×701` under `buffer_scale = 2` is a fatal `wl_surface` `invalid_size` protocol error on the v6 interface Optics binds, which disconnects the client. The state must travel with the buffer it describes, and is reconciled against the real swapchain extent rather than skipping the present, so a recreation clamped to another size can never stall presentation.

---

## Links

- Related ADRs: [ADR-0124](0124-dual-thread-ui-and-presentation-pipeline.md), [ADR-0127](0127-decoupled-host-canvas-recording-and-pull-driven-presentation-pacing.md), [ADR-0149](0149-damage-scoped-windowed-frames.md), [ADR-0057](0057-paste-drain-and-caret-rect-for-app-surfaces.md)
- ADR Index: [ADR Index](index.md)
