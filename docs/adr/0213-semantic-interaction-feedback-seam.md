---
id: ADR-0213
title: "Semantic Interaction Feedback Seam: Bounded UI Feedback Ring and App-Level Sink"
status: accepted
date: 2026-12-24
scope: [ui, app]
superseded_by: null
negative_knowledge: true
---

# 0213. Semantic Interaction Feedback Seam: Bounded UI Feedback Ring and App-Level Sink

- Status: Accepted
- Date: 2026-12-24
- Deciders: Optics Architecture Working Group
- Consulted: `ui`, `app`, `window`, Rust bindings (`optics-ui`, `optics-app`)
- Informed: Core Engineering
- Amends / Supersedes: Extends [ADR-0029](0029-lens-interaction-model.md), [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md), [ADR-0191](0191-capability-truth-and-accessibility-parity.md)

---

## Context and Problem Statement

Optics is intentionally a pure 2D graphics, text, windowing, and UI core ([ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md)): core libraries never embed audio decoders (WAV/OGG/MP3), audio backends (PipeWire, CoreAudio, WASAPI, miniaudio), or platform haptic drivers.

Real applications, however, require non-visual interaction feedback — click sounds, toggle on/off cues, slider detents, keyboard focus ticks, submit confirmations, and disabled-control rejection cues (audio, haptics, or telemetry). Prior to this decision:

1. `optics_ui__interact` resolved hover, press, click, focus, and keyboard/assistive activations and returned them only inside each widget call's `optics_ui_response`.
2. Applications had to scatter `if (r.clicked) play_sfx(...)` checks at every widget site or wrap every widget API.
3. Composite patterns (`menu`, `combobox`, `tab_strip`, `tree_view`, `datagrid`, `palette`, `nav`), keyboard Tab traversal (`optics_ui__focus_tab`), assistive activations (`optics_ui_a11y_activate`), and disabled-control clicks had no unified observation point.

Meanwhile, `ui` and `app` already solved the structurally identical problem for live-region screen-reader announcements ([ADR-0191](0191-capability-truth-and-accessibility-parity.md)): `ui` owns a fixed-capacity, allocation-free ring buffer of semantic events, and `app` drains it once per frame into an optional host callback.

---

## Decision Drivers

1. **Core Purity ([ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md))**: No audio backend, audio format decoder, or OS haptic API may enter `gfx`, `text`, `window`, `ui`, or `app`.
2. **Zero-Alloc Steady-State Frame**: Emitting, resolving, and draining feedback events must never call `malloc`/`calloc`/`realloc`/`free`.
3. **One Semantic Authority**: Every built-in widget, composite pattern, keyboard shortcut, and assistive activation flows through `ui`'s interaction engine and emits consistent semantic events automatically — without double-firing on toggles or text submission.
4. **KISS & Occam's Razor**: One bounded ring in `ui`, one `optics_app_opts.feedback` sink in `app`, and one custom-emission entry point (`optics_ui_emit_feedback`) for domain-specific cues.
5. **Exact Role & Identity Attribution**: Each event carries the widget's stable `optics_ui_id` and its final resolved `optics_ui_role` (including any `optics_ui_a11y()` override), plus a normalized scalar `value` for continuous/stepped controls and a `tag` for custom cues.

---

## Architectural Decisions

### 1. Bounded Value-Type Feedback Channel in `libs/ui`

`libs/ui` defines a closed semantic vocabulary and a pure value-type event struct in `<optics/ui.h>`:

```c
typedef enum optics_ui_feedback_kind : uint32_t {
    OPTICS_UI_FEEDBACK_NONE = 0,
    OPTICS_UI_FEEDBACK_HOVER_ENTER = 1,
    OPTICS_UI_FEEDBACK_PRESS = 2,
    OPTICS_UI_FEEDBACK_CLICK = 3,
    OPTICS_UI_FEEDBACK_SECONDARY_CLICK = 4,
    OPTICS_UI_FEEDBACK_TOGGLE_ON = 5,
    OPTICS_UI_FEEDBACK_TOGGLE_OFF = 6,
    OPTICS_UI_FEEDBACK_VALUE_CHANGE = 7,
    OPTICS_UI_FEEDBACK_FOCUS_MOVE = 8,
    OPTICS_UI_FEEDBACK_SUBMIT = 9,
    OPTICS_UI_FEEDBACK_REJECTED = 10,
    OPTICS_UI_FEEDBACK_CUSTOM = 11,
} optics_ui_feedback_kind;

typedef struct optics_ui_feedback_event {
    optics_ui_feedback_kind kind;
    optics_ui_id id;
    optics_ui_role role;
    uint32_t tag;
    float value;
} optics_ui_feedback_event;
```

- **Storage**: Fixed-capacity ring (`OPTICS_UI_FEEDBACK_SLOTS = 32`) inline in `struct optics_ui`. Queueing and draining are strictly allocation-free.
- **Overflow policy**: When the ring is full, the **oldest** event is dropped so the most recent user interaction is preserved (matching `optics_ui_announce`, [ADR-0191](0191-capability-truth-and-accessibility-parity.md)).
- **Public API**:
  - `optics_ui_emit_feedback(optics_ui *ui, const optics_ui_feedback_opts *opts)`: caller/widget entry point to queue a semantic or custom (`OPTICS_UI_FEEDBACK_CUSTOM` + `.tag`) cue.
  - `optics_ui_take_feedback(optics_ui *ui, optics_ui_feedback_event *out)`: drains one event FIFO; returns `false` when empty.
  - `optics_ui_stats.pending_feedback`: exposes current ring depth for introspection and tests.

### 2. Automatic Emission & Non-Duplication Rules

- **Edge-triggered hover (`HOVER_ENTER`)**: Each retained `optics_ui_node` stores a persistent `bool prev_hovered` bit. `optics_ui__interact` emits `HOVER_ENTER` strictly on the `false -> true` edge (cleared when disabled).
- **Capture edge (`PRESS`)**: Emitted once when `ui->active_id` transitions to the node on left-button press.
- **Activation (`CLICK` / `SECONDARY_CLICK`)**: Emitted on pointer release inside, same-frame fast tap, Return/Space keyboard activation, or `optics_ui_a11y_activate` ([ADR-0062](0062-lens-bidirectional-a11y-action-and-text-changed.md)). Right-button release inside emits `SECONDARY_CLICK`.
- **Semantic upgrade & non-spurious suppression**:
  - `optics_ui_checkbox` (checkbox, switch, radio): when activation mutates `*value`, the node's `CLICK` event in the current frame is upgraded in place to `TOGGLE_ON` or `TOGGLE_OFF`.
  - `optics_ui_textedit`: when single-line Return sets `r.submitted`, the node's `CLICK` event is upgraded in place to `SUBMIT`; non-submit Space/Return typing suppresses spurious `CLICK`.
  - `optics_ui_slider` & `optics_ui_split_handle`: drag controls drop spurious `CLICK` on drag release / Space / Return (`slider` emits `PRESS` + `VALUE_CHANGE`).
  - `optics_ui_button` with non-default `mouse_button` (`RIGHT` / `MIDDLE`): maps `CLICK` strictly to the configured trigger button.
  - Internal DevTools chrome (`optics_ui_devtools`) suppresses feedback emission while building so inspector interactions never leak into the host application's audio/haptics sink.
- **Value changes (`VALUE_CHANGE`)**: `optics_ui_slider` emits `VALUE_CHANGE` with `value = ratio` in `[0, 1]` whenever the scalar value changes (naturally quantized to detents when `step > 0`).
- **Keyboard focus traversal (`FOCUS_MOVE`)**: Resolved once in `optics_ui_end` whenever keyboard modality is active (`ui->focus_visible`) and `ui->focused_id` moved to a different non-zero widget — unifying Tab / Shift+Tab traversal and roving arrow-key navigation in menus, trees, and grids.
- **Disabled rejection (`REJECTED`)**: Pressing left mouse on a `disabled` control that is hit-tested inside its `prev_rect` (respecting scroll clipping and band occlusion, [ADR-0060](0060-lens-single-tree-placement-and-z-bands.md)) emits `REJECTED`.
- **Post-build role resolution**: Widgets frequently call `optics_ui__node_semantics` after `optics_ui__interact`, and callers may refine semantics via `optics_ui_a11y`. During `optics_ui_end` (after `optics_ui__focus_tab`), `ui` resolves `ev->role = node->semantics.role` for each event emitted in the current frame whose `role == OPTICS_UI_ROLE_NONE` and `id != 0`.

### 3. Host Sink in `libs/app` and Rust Parity

- `libs/app` adds `optics_app_feedback_fn` and `optics_app_opts.feedback` to `<optics/app.h>`.
- In `ap_frame` (after `optics_ui_end`), `app` drains `optics_ui_take_feedback` to completion every frame:
  - When `opts->feedback` is non-null, each event is delivered in FIFO order on the main thread.
  - When `opts->feedback` is null, events are still drained and discarded so stale events never accumulate across frames.
- `crates/optics-ui` and `crates/optics-app` expose safe Rust equivalents (`FeedbackKind`, `FeedbackEvent`, `Frame::emit_feedback`, `Ui::take_feedback`, and `optics_app_opts.feedback` wiring) in lockstep ([ADR-0203](0203-identity-rule-typed-frame-diagnostics-and-binding-parity.md)).

---

## Consequences

### Positive
- Applications can attach any audio synthesizer, sample mixer, haptic driver, or interaction logger via a single `optics_app_opts.feedback` callback without touching widget call sites.
- Zero heap allocation in steady-state frames (enforced by `tests/ui/test_zero_alloc.c`).
- Works identically in native windows and headless sessions (`optics_app_headless_*`), enabling deterministic unit tests of interaction cues without an audio device.
- Preserves the five-library DAG (`gfx`, `text`, `window`, `ui`, `app`) with zero new external dependencies.

### Negative & Trade-offs
- Interactions are delivered at frame end (after `optics_ui_end`) rather than synchronously mid-widget-call, trading sub-millisecond mid-build dispatch for exact post-build `optics_ui_role` resolution, non-duplication upgrades, and inclusion of post-build Tab focus moves.
- A burst of more than 32 distinct feedback events within a single frame drops the oldest events; in practice interactive frames produce 1–4 events.

---

## Rejected Alternatives & Negative Knowledge

### 1. Embedding a Platform Audio / Haptics Backend in `libs/window` or `libs/app`
- **Why considered**: Convenience of built-in system click sounds out of the box.
- **Why rejected**: Violates [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md) core purity, drags OS audio daemons (PipeWire/PulseAudio/ALSA/CoreAudio/WASAPI) and codec/resampling complexity into a graphics/UI stack, and cannot satisfy application-specific sound design (spatial audio, custom themes, game mixers, DAWs).

### 2. Per-Widget Sound/Callback Fields on Every `optics_ui_*_opts`
- **Why considered**: Fine-grained control per widget.
- **Why rejected**: Bloats every widget descriptor, fails for composite patterns and Tab navigation, and forces every call site to thread audio pointers through UI build code. The unified ring + `id`/`role` attribution handles both global policy and per-widget overrides cleanly.

### 3. Synchronous Callback Inside `optics_ui__interact`
- **Why considered**: Immediate dispatch during build.
- **Why rejected**: Re-entrancy hazard (callback calling back into `optics_ui` mid-build), `n->semantics.role` is not yet populated when `optics_ui__interact` runs, and widgets like `checkbox` / `textedit` could not upgrade `CLICK` into `TOGGLE_ON` / `SUBMIT` without double-firing.

---

## Links

- Related Standards: [Architecture](../dev/standards/architecture.md), [API Design](../dev/standards/api-design.md), [Invariants](../governance.md#evidence-and-invariants)
- Related ADRs: [ADR-0029](0029-lens-interaction-model.md), [ADR-0174](0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md), [ADR-0191](0191-capability-truth-and-accessibility-parity.md), [ADR-0203](0203-identity-rule-typed-frame-diagnostics-and-binding-parity.md)
- ADR Index: [ADR Index](index.md)
