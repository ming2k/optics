---
id: ADR-0230
title: "Pointer modality, direct-manipulation scroll physics, and Android host services"
status: accepted
date: 2026-12-29
scope: [window, ui, app, optics-window, optics-ui, optics-app, docs]
amends: [ADR-0075, ADR-0107, ADR-0229]
superseded_by: null
negative_knowledge: false
---

# 0230. Pointer modality, direct-manipulation scroll physics, and Android host services

- Status: Accepted
- Date: 2026-12-29
- Decider: Project maintainer
- Decision record: On 2026-12-29 the maintainer directed solving pointer
  modality (mouse/touch/pen), direct touch scroll physics, Android system
  accessibility preferences, and Rust Android bindings from first principles
  while strictly preserving Optics' subsystem boundaries.

## Context and problem statement

Real-device application integration on Android exposed four structural gaps
across `window`, `ui`, `app`, and the Rust bindings:

1. **Anonymous pointer emulation caused ghost hover and stuck tooltips**:
   `optics_window_input` and `optics_ui_input` carried a single cursor without
   distinguishing mouse, direct touch, and pen input. After a finger lifted,
   the emulated pointer remained parked on the tapped widget, keeping hover
   highlights active, raising `OPTICS_UI_CURSOR_POINTER` on rich-text link
   spans, and arming desktop hover tooltips
   ([ADR-0229](0229-unified-single-tree-tooltips-and-placement-physics.md)) on
   touch screens. Meanwhile Wayland tablet input did not mark pen modality.
2. **Scroll areas lacked direct touch dragging and momentum fling**:
   `optics_ui_scroll_begin` / `optics_ui_scroll_end` only scrolled via wheel
   deltas or dragging the scrollbar thumb. On touch displays users expect
   direct content dragging, dominant-axis touch-slop disambiguation (so
   horizontal drags inside vertical scroll views do not hijack child controls),
   inner-to-outer nested scroll claiming, suppression of right-edge scrollbar
   track page-jumps on touch taps, and smooth post-release momentum decay
   within the zero-allocation steady-state contract
   ([`[INV-ARCH-ARENA]`](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/docs/dev/standards/architecture.md#steady-state-ui-allocation)).
3. **Android lacked an `a11y_prefs` backend**:
   Android linked the Linux/stub `a11y_prefs` files, ignoring Android's
   `Configuration.fontScale` (`sp` text scaling),
   `Settings.Global.animator_duration_scale` (`reduced_motion`), and
   `Settings.Secure.high_text_contrast_enabled` (`high_contrast`) under
   [ADR-0075](0075-system-accessibility-preferences.md).
4. **Missing Rust Android window bindings**:
   `optics-window-sys` and `optics-window` did not expose
   `<optics/window/android.h>` for `target_os = "android"`.

## Decision

Amend [ADR-0075](0075-system-accessibility-preferences.md),
[ADR-0107](0107-iris-pre-lens-event-seam.md), and
[ADR-0229](0229-unified-single-tree-tooltips-and-placement-physics.md) while
preserving the one-way five-library graph (`gfx`, `text`, `window`, `ui`,
`app`) and every existing cross-platform threading invariant:

1. **First-class pointer modality (`window/host.h`, `ui.h`, `app.c`, `input.c`, `tree.c`, `label.c`, `platform_input.c`, `wayland/tablet.c`)**:
   - Introduce `optics_window_pointer_kind` (`MOUSE = 0`, `TOUCH = 1`,
     `PEN = 2`) and the matching `optics_ui_pointer_kind` enum, pinned with
     `static_assert` in `libs/app/src/app.c`. Zero-initialization defaults to
     `MOUSE`, preserving every existing desktop and headless caller.
   - Touch emulation in `libs/window/src/android/touch.h` stamps
     `pointer_kind = OPTICS_WINDOW_POINTER_TOUCH`. Wayland tablet proximity in
     `libs/window/src/wayland/tablet.c` stamps
     `pointer_kind = OPTICS_WINDOW_POINTER_PEN`. At the end of
     `optics_window_input_drain`, when `pointer_kind == TOUCH` and no primary
     button remains held, `window` parks the accumulator cursor off-screen
     (`-1e9, -1e9`) so the release frame resolves `clicked` cleanly and the
     following frame leaves zero residual hover state.
   - In `libs/ui/src/input/input.c`, `libs/ui/src/layout/tree.c`, and
     `libs/ui/src/widgets/label.c`, `OPTICS_UI_POINTER_TOUCH` suppresses
     `OPTICS_UI_STATE_HOVERED`, `OPTICS_UI_FEEDBACK_HOVER_ENTER`,
     `out_hovered_span` / `OPTICS_UI_CURSOR_POINTER` on interactive link spans,
     and visual hover tooltip arming while preserving press/click/focus and
     accessibility descriptions (`n->semantics.description`).
   - Expose `PointerKind` and `Input::pointer_kind` / `Input::set_pointer_kind`
     in `crates/optics-ui`.

2. **Direct-manipulation touch scroll and momentum fling (`libs/ui/src/layout/scroll.h`, `widgets/scroll.c`, `layout/solve.c`, `internal.h`, `core/frame.c`)**:
   - Store fixed POD touch-scroll and fling velocity fields inside the existing
     node-owned `optics_ui_scroll_state` (zero heap allocations in steady
     state).
   - On `OPTICS_UI_POINTER_TOUCH`, mouse scrollbar thumb/track clicks are
     ignored so tapping near the edge of a touch viewport never page-jumps.
   - Finger down inside an unoccluded scroll container cancels active fling
     immediately without consuming `mouse_pressed[LEFT]` (preserving zero-frame
     child tap latency). Tracking is claimed inner-to-outer in
     `optics_ui_scroll_end` via a per-frame `touch_scroll_claimed_axes` X/Y
     bitmask, so nested scroll areas claim only unclaimed scrollable axes
     (nested vertical-in-vertical scrolls only the inner container; horizontal
     carousels inside vertical lists each claim their own axis).
   - Before engaging drag, single-axis scroll containers apply dominant-axis
     slop disambiguation (8 logical px) and abandon tracking if travel commits
     past slop along the perpendicular axis, preventing vertical scroll views
     from hijacking horizontal sliders or swipes.
   - Once engaged, the scroll container steals `ui->active_id` so child widgets
     do not fire `clicked` on release, tracks filtered velocity, and keeps the
     auto-hiding scrollbar visible. On release with sufficient speed, it coasts
     with exponential friction decay (`expf(-dt * 4.5f)`), sets
     `ui->anim_pending = true` until settled or clamped against content bounds
     in `scroll_clamp_node`, and disables coasting immediately when
     `ui->reduced_motion` is active.

3. **Thread-safe Android `a11y_prefs` implementation (`libs/window/src/android/a11y_prefs.c`, `android/run.c`, `libs/window/meson.build`)**:
   - Replace the Linux/stub `a11y_prefs` files on Android with an Android
     implementation reading all three [ADR-0075](0075-system-accessibility-preferences.md)
     preferences via JNI on the owning `ANativeActivity`:
     `Configuration.fontScale` (`text_scale`, sanitized to `[0.5, 3.0]`,
     fallback `1.0`), `Settings.Global.animator_duration_scale == 0`
     (`reduced_motion`), and `Settings.Secure.high_text_contrast_enabled != 0`
     (`high_contrast`).
   - Protect cached state and watcher slots with a mutex so
     `optics_window_a11y_prefs_query()` is safe from any thread, seed
     `optics_window__ui_set_a11y_prefs` at startup, and dispatch live changes
     on resume and `APP_CMD_CONFIG_CHANGED`.

4. **Rust Android bindings (`crates/optics-window-sys`, `crates/optics-window`)**:
   - Include `<optics/window/android.h>` in `optics-window-sys/wrapper.h` under
     `#ifdef __ANDROID__` and publish `optics_window::android` (`BindOpts`,
     `SaveStateCallback`, `bind`, `unbind`, `content_rect`) under
     `#[cfg(target_os = "android")]`, preserving parity with the C
     `optics_window_android_opts` descriptor (`save_state`, `user`,
     `recover_device`).

5. **Consistent window-thread affinity for `request_animation_frame` (`window/loop.h`, `crates/optics-app/src/lib.rs`)**:
   - Keep `optics_window_request_animation_frame` / `Application::request_frame`
     strictly window-thread-affine across all four backends (Wayland, Win32,
     Cocoa, Android) and explicitly document `optics_window_post_to_main_thread`
     (`Application::post(Application::request_frame)`) as the single
     cross-thread wakeup mechanism.

## Alternatives and evidence

- **Suppressing tooltips only in individual Android applications**: Rejected.
  Every shared widget using `box.tooltip` would remain broken on touch screens
  and require duplicating mobile vs. desktop chrome solely to strip tooltips.
- **Handling touch scrolling in Android-specific window code by synthesizing
  wheel deltas**: Rejected. `window` has no knowledge of `ui`'s scroll
  containers, nested scroll bounds, or child widget click capture (`active_id`),
  so it cannot cancel child clicks after touch slop, lock axes, or clamp fling
  at scroll edges without breaking the `window` ⊥ `ui` boundary.
- **Adding `OPTICS_WINDOW_EVENT_BACK` and `optics_window_android_set_back_intercept`
  to `window` / `OpticsActivity`**: Rejected (retracted during boundary audit).
  Navigation stack depth and Predictive Back-to-Home transitions are
  application routing policy tied to Android's Activity lifecycle, not generic
  window input; unlike desktop `CLOSE`, no desktop platform has an equivalent
  system back-gesture interception contract. Android embedders subclassing
  `OpticsActivity` own their route stack and register API 33+
  `OnBackInvokedCallback` dynamically when their own navigation depth is
  non-empty, waking Optics via `Application::post(Application::request_frame)`.
- **Making `optics_window_request_animation_frame` cross-thread on Android alone**:
  Rejected. Wayland, Win32, and Cocoa all enforce window-thread affinity for
  `optics_window_request_animation_frame` and route foreign-thread wakeups
  through `optics_window_post_to_main_thread`. Making Android silently tolerate
  foreign-thread calls would create a platform-only trap for portable hosts.
- **Adding a separate `optics_window_system_text_scale()` API**: Rejected.
  `optics_window_a11y_prefs.text_scale` and `app.c`'s `ap_set_a11y_prefs`
  already model OS text scaling cleanly under [ADR-0075](0075-system-accessibility-preferences.md).

## Consequences

- Shared UI code (including tooltips, interactive text spans, and nested scroll
  areas) behaves naturally across mouse, touch, and pen input without
  application-side workarounds.
- Android hosts automatically honor OS font scaling, reduced motion, and high
  contrast settings through the standard `a11y_prefs` contract and can bind
  from Rust without writing raw FFI glue.
- Application routing policy (including Android Predictive Back interception)
  and domain-specific Android services (Keystore, SAF document URIs, custom
  Intent routing) remain cleanly in the embedder's `Activity` subclass, keeping
  `window` small and cross-platform.

## References

- [ADR-0075: System accessibility preferences](0075-system-accessibility-preferences.md)
- [ADR-0107: Pre-fold event seam](0107-iris-pre-lens-event-seam.md)
- [ADR-0225: Android NativeActivity and Vulkan presentation](0225-android-native-vulkan.md)
- [ADR-0229: Unified single-tree tooltips, placement physics, and presented-state damage](0229-unified-single-tree-tooltips-and-placement-physics.md)
- [Android integration guide](../how-to/run-on-android.md)
- [ADR index](index.md)
