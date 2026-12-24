---
id: ADR-0184
title: "Presenter-side surface continuity and theme-background damage integrity"
status: accepted
date: 2026-11-29
scope: [ui, window, tests]
amends: [ADR-0149, ADR-0124]
superseded_by: null
negative_knowledge: true
---

# ADR-0184: Presenter-side surface continuity and theme-background damage integrity

- Status: Accepted
- Date: 2026-11-29
- Deciders: Optics Architecture Working Group
- Consulted: `libs/ui` (context, snapshot activation, repaint tracking), `libs/window` (Wayland, Win32, Cocoa hosts and frame mailbox)
- Informed: Core Engineering
- Amends: [ADR-0149](0149-damage-scoped-windowed-frames.md), [ADR-0124](0124-dual-thread-ui-and-presentation-pipeline.md)

---

## Context and Problem Statement

ADR-0149 established damage-scoped rendering on windowed surfaces: the UI engine
emits a regional damage rect list describing the visual delta between the
previously presented frame and the newly built frame, and the host passes those
rects to the canvas pass.

In practice, two classes of stale-pixel artifacts escaped ADR-0149's invariants:

1. **Broken presenter-side continuity in the dual-thread mailbox (ADR-0124).**
   Regional damage in a `optics_window_frame_packet` is a delta from
   `sequence - 1` against that frame's `clear_color`. When the triple-buffered
   mailbox supersedes an intermediate packet before the presenter consumes it,
   when a previous present fails or loses the surface, when the surface resizes,
   or when `clear_color` changes, the persistent surface content no longer
   matches the baseline the delta was computed against. Applying partial damage
   to that surface leaves unupdated pixels from an older state.
2. **Unpainted background transitions and quiesced theme/a11y wakes.**
   Hosts clear the surface to `theme.color_bg`, which no widget draw command
   paints. Changing the theme background (or mutating the theme mid-frame via
   `optics_ui_set_theme`) did not invalidate uncovered background pixels, and
   Wayland's asynchronous color-scheme and accessibility-preference callbacks
   could update UI state while the main loop remained quiesced in `poll()`.

---

## Decision Drivers

1. **Zero stale-pixel artifacts across all backends**: Wayland, Win32, and Cocoa
   must enforce identical continuity rules on both dual-thread and single-thread
   presentation paths.
2. **Preserve regional damage in the steady state**: Continuous frames with an
   unchanged clear colour must keep narrow damage rects rather than reverting to
   unconditional full-frame repaints.
3. **Mechanically verifiable invariants**: Continuity decisions and background
   damage transitions must be isolated in pure helpers covered by deterministic
   unit tests.

---

## Architectural Decisions

### 1. Presenter-Side Surface Continuity (`optics_window_present_state`)

`libs/window/src/frame_mailbox.h` defines `optics_window_present_state`, owned
exclusively by the presentation thread on Wayland, Win32, and Cocoa:

- `optics_window_present_needs_full(state, pkt)` returns `true` (upgrading the
  pass to full-extent repaint) whenever:
  - no frame has been presented yet (`!state->has_presented`);
  - an intermediate packet was dropped or superseded
    (`pkt->sequence != state->last_sequence + 1`);
  - `pkt->has_clear` is set and the clear colour differs from the last presented
    clear colour (`!state->has_clear || pkt->clear_color != state->last_clear_color`).
- Any surface resize or `OPTICS_GFX_ERROR_SURFACE_LOST` recovery resets
  `present_state` to `{}` so the next presented frame is guaranteed full-extent.
- `optics_window_present_record(state, pkt)` advances `present_state` only after
  a frame is successfully presented.
- Single-thread presentation paths enforce the same rule by tracking
  `has_presented_clear` and `last_presented_clear` and resetting on resize.
- `optics_window_damage_from` folds a single damage rect covering the entire
  surface extent into `full = true` so the canvas pass takes the whole-extent
  clear path.

### 2. UI Background & Theme-Change Damage Integrity

- `optics_ui_scene_snapshot` captures `bg_color = ui->theme.color_bg` at
  snapshot creation (`libs/ui/src/render/replay.c`).
- `optics_ui_snapshot_activate` records `ui->presented_bg = snapshot->bg_color`
  and `ui->has_presented_bg = true`, so damage computation compares the new
  frame's background against what is actually on screen.
- `optics_ui_set_theme` sets `ui->theme_changed_this_frame = true` when called
  while `ui->building` is active and the normalized theme differs from the
  current theme.
- On Wayland (`libs/window/src/app_wayland.c`), `wp_on_color_scheme_changed` and
  `wp_on_a11y_prefs` set `pl->animation_frame_requested = true`, and the quiesce
  guard checks `!pl.animation_frame_requested` before returning to `poll()`.

---

## Consequences

- **Positive**: Dropped mailbox frames, surface resizes, present failures, and
  dark/light theme switches can never leave partial-damage ghost pixels on
  Wayland, Win32, or Cocoa.
- **Negative / Trade-off**: A superseded mailbox packet pays one full-extent
  frame to re-establish surface continuity before resuming regional damage.
- **Verification**:
  - `tests/window/test_frame_mailbox.c` (`test_frame_mailbox`) verifies sequence
    continuity, superseded-frame full upgrade, clear-colour change detection,
    and full-extent rect folding.
  - `tests/ui/test_repaint.c` (`test_repaint`) verifies background-colour and
    mid-frame theme-change damage reporting across snapshot activation.
