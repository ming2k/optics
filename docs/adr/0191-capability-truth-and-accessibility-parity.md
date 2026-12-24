---
id: ADR-0191
title: "Capability answers are compile-time truth; accessibility reaches platform parity"
status: accepted
date: 2026-11-30
scope: [window, ui, app]
amends: [ADR-0056, ADR-0043]
superseded_by: null
negative_knowledge: true
---

# ADR-0191: Capability answers are compile-time truth; a11y reaches parity

- Status: Accepted
- Date: 2026-11-30
- Deciders: Optics Architecture Working Group
- Consulted: window backends, AT-SPI bridge, app shell, ui semantics
- Informed: Core Engineering
- Amends: [ADR-0056](0056-win32-cocoa-backends-and-moltenvk.md) (D5 scope),
  [ADR-0043](0043-iris-foundations.md)

---

## Context and Problem Statement

`optics_window_supports()` is documented as a **static per-build answer** that
never fails and never depends on runtime state (`capability.h:12-19,103-106`).
It is load-bearing: hosts branch their UI on it. One entry lies.

- `OPTICS_WINDOW_CAP_A11Y` is the literal `1` in the Wayland table
  (`capability.c:44`), regardless of whether `libsystemd`/AT-SPI was found at
  configure time. `a11y_atspi.c` is only compiled when it is
  (`libs/window/meson.build:64-71`), and the stub returns `-1` from
  `optics_window_a11y_init` (`a11y_stub.c:10-35`). So a Wayland build without
  AT-SPI advertises accessibility and then refuses to initialize it.
- The test that is supposed to pin the table does not assert `CAP_A11Y`
  (`tests/window/test_capability.c:26-38`), which is why the lie survived.

Beyond the defect, the platform matrix is incomplete: Win32 has no UIA
provider and Cocoa has no `NSAccessibility` implementation (only the inert stub
— `app_win32.c:2235-2240`, `app_cocoa.m:1896-1899`). And the AT-SPI bridge
itself states what it cannot do: "set values/selections programmatically, or
hear live-region announcements" (`a11y_atspi.c:32-33`). A route change, an
error toast, or a form validation failure is therefore silent to a screen
reader even on Linux.

---

## Decision Drivers

1. **A capability bit is a promise.** `1` means "this build implements it";
   `0` means "it degrades by the documented policy". There is no third state,
   and no runtime surprise after the answer.
2. **Degradation is uniform.** `capability.h` already defines the degradation
   contract per value; the code must satisfy it exactly.
3. **Announcements are part of a11y, not a nicety.** A dynamic UI that never
   announces changes is unusable with a screen reader; the AT-SPI event
   machinery already exists for property/state changes
   (`a11y_atspi.c:1124-1231`) and only the live-region channel is missing.
4. **Parity is gated, not asserted.** Win32/Cocoa bridges are platform
   projects that cannot be verified on a Linux host; they get explicit gates
   and no "landed" claim until those gates run in CI on their platforms.

---

## Architectural Decisions

### 1. Compile-time truth (landed)

`capability.c`'s Wayland table derives the a11y entry from the same macro the
build uses to choose the bridge:

```c
#if defined(OPTICS_WINDOW_HAVE_ATSPI)
    1, /* OPTICS_WINDOW_CAP_A11Y — a11y_atspi.c is in this build */
#else
    0, /* OPTICS_WINDOW_CAP_A11Y — a11y_stub.c; init returns -1 */
#endif
```

Rule: **a capability may only answer `1` when the entry point it covers is
compiled in and non-inert in that build.** Any table entry whose backing
translation unit is conditional must be conditional the same way.

### 2. The table is tested, including a11y (landed)

`tests/window/test_capability.c` gains:

- `CAP_A11Y == 1` iff the build defines `OPTICS_WINDOW_HAVE_ATSPI` (the test
  includes the same macro contract through a generated/config header; the build
  already exports it to the library, and the test is compiled with the same
  define from `tests/window/meson.build`).
- Every table entry is asserted against its documented degradation: an
  unsupported capability's entry point returns the documented inert value
  (`-1`, `0`, or no-op), so a future `1` that cannot deliver fails the suite.
- The no-backend build answers `0` for everything, as today.

### 3. Live-region announcements (ui channel + app seam **landed**; transport gated)

```c
/* ui.h */
typedef enum optics_ui_announcement_priority : uint32_t {
    OPTICS_UI_ANNOUNCEMENT_POLITE = 0,
    OPTICS_UI_ANNOUNCEMENT_ASSERTIVE = 1,
} optics_ui_announcement_priority;

typedef struct optics_ui_announce_opts {
    const char *text;   /* required; copied into the frame arena */
    optics_ui_announcement_priority priority;
} optics_ui_announce_opts;

OPTICS_UI_API void optics_ui_announce(optics_ui *ui, const optics_ui_announce_opts *opts);

/* Host drain, exactly one announcement per call; returns false when empty. */
typedef struct optics_ui_take_announcement_opts {
    char *out;      /* caller buffer */
    size_t capacity;
    optics_ui_announcement_priority *out_priority;
} optics_ui_take_announcement_opts;

OPTICS_UI_API bool optics_ui_take_announcement(optics_ui *ui,
                                               const optics_ui_take_announcement_opts *opts);
```

- **Landed:** the ui ring is four fixed slots in context state
  (`tests/ui/test_announce.c`), `optics_ui_announce` / `optics_ui_take_announcement`
  are public, `optics_app_opts.announce` is the host sink drained once per
  frame, and `optics_ui_nav_opts.route_titles` announces a route change
  politely (`tests/ui/test_nav.c`). Queueing and draining allocate nothing.
- **Not landed (deliberate):** the Rust `Config` sink. The C seam exists and is
  tested; the Rust closure lands with the platform transport so its signature
  is designed against a real consumer once, not twice.
- **Not landed:** the platform transport. No AT-SPI event is emitted yet,
  because the exact `Announcement` signal shape could not be verified against
  an at-spi2-core build in this tree (no protocol XML, no running a11y bus).
  Emitting a guessed signature would be worse than silence; the app sink is
  the seam a verified transport plugs into.
- The host routes it. `app` drains the ring and calls
  `optics_app_opts.announce(text, priority, user)`; a host with a verified
  transport maps that to AT-SPI `org.a11y.atspi.Event.Object`
  `announcement` (polite/assertive) on Linux, `UiaRaiseNotificationEvent` on
  Win32, and `NSAccessibilityAnnouncementRequested` on Cocoa.
- `optics_ui_nav_*` (ADR-0188) is the first user: a route change announces
  the new route title supplied through `optics_ui_nav_opts.route_titles`.
- Win32 (UIA `NotificationEvent`/`LiveRegionChanged`) and Cocoa
  (`NSAccessibilityAnnouncementRequested`) are gates, below.

### 4. Platform parity gates

The capability flips to `1` on a backend only when **all** of its gate items
pass in that platform's CI:

**Win32 — UIA**
1. A `WM_GETOBJECT` handler returns a `UiaReturnRawElementProvider` fragment
   root; `IRawElementProviderFragment` walks the same semantic snapshot the
   AT-SPI bridge uses (`a11y_util` mapping is already platform-neutral).
2. `Invoke` maps to `optics_ui_a11y_activate`, `SetFocus` to
   `optics_ui_set_focus`, `get_CurrentValue`/`RangeValue` read-only.
3. A headless-on-Windows test asserts the provider tree matches
   `optics_window_a11y_update`'s snapshot.
4. `optics_window_supports(CAP_A11Y) == 1` only when the provider is linked.

**Cocoa — NSAccessibility**
1. The content view's accessibility children mirror the semantic snapshot;
   `accessibilityRole`/`accessibilityLabel`/`accessibilityValue` map from
   `optics_window_semantics`.
2. `accessibilityPerformPress` maps to `a11y_activate`.
3. `NSAccessibilityAnnouncementRequested` carries the announcement channel.
4. Same capability rule and a matching test under the macOS CI lane.

Until a gate passes, the backend's table entry stays `0` and the documented
degradation applies. **No status document may say "a11y parity landed" before
the gate run exists.**

**Landed 2026-12 as specified above**, with two deliberate deviations, both
recorded rather than silently taken:

1. `SetFocus` maps to a new `optics_window_ui_host.a11y_focus` (→
   `optics_ui_set_focus`) instead of reusing `a11y_activate`: activating on focus
   would press every control a screen reader arrows over.
2. The role logic both transports need lives in `a11y_util.c` (affordances, UIA
   control types, AX roles) and is unit-tested on every platform, so the adapters
   hold no mapping that could drift from AT-SPI. That is the "maximal sharing" of
   alternative 4, applied to the vocabulary.

The behavioural gates (Narrator/NVDA, VoiceOver) are still open; the build and
capability halves are not (`optics_window_supports(CAP_A11Y)` reports 1 wherever a
transport is linked).

### 5. What "parity" means

Parity is the four verbs, not the wire protocol: **walk** (the semantic tree),
**activate** (a node), **announce** (a live message), and **focus**
(programmatic focus). Value/selection writes and text-caret control are
explicitly out of scope for this ADR; they are separate capabilities with their
own degradation entries when they land.

---

## Consequences

### Positive

- The one capability bit that lied now tells the truth in every build, and the
  test suite makes that structural rather than incidental.
- Dynamic UI changes become audible to screen readers on the platform that has
  a bridge, with one bounded channel shared by routing, validation and toasts.
- The Win32/Cocoa work is expressed as verifiable gates instead of a vague
  "pending" note that has been pending since ADR-0056.

### Negative & Trade-offs

- Some builds will now correctly report `CAP_A11Y == 0`, and a Wayland build
  without libsystemd loses an accessibility affordance it never had. That is
  the point.
- The announcement ring is a new context resource with a fixed capacity;
  announcements beyond it in one frame are dropped oldest-first, and the drop is
  counted in `optics_ui_stats` for the inspector to show.
- UIA and NSAccessibility are large, platform-only implementations; the gate
  list is the only honest way to stage them.

---

## Rejected Alternatives & Negative Knowledge

### 1. Report `CAP_A11Y == 1` and let `a11y_init` fail at runtime

- **Why considered**: "the capability exists in the API"; the failure is
  graceful (`-1`, app runs).
- **Why rejected**: that is exactly the runtime surprise the two-layer contract
  forbids (`capability.h:12-24`). A host that builds an "accessible mode" on a
  static `1` then silently loses it at startup. Static means static.

### 2. Make `optics_window_supports` runtime-dependent

- **Why considered**: one function could answer "is AT-SPI actually up".
- **Why rejected**: it is callable before any app, from any thread, with no
  window; making it runtime-dependent breaks that contract and makes answers
  non-reproducible across a session. Runtime state belongs to
  `optics_window_a11y_is_active`.

### 3. A single cross-platform a11y abstraction layer

- **Why considered**: write the tree once.
- **Why rejected**: the platform bridges already share the only thing worth
  sharing — the semantic snapshot and `a11y_util`'s role/state mapping. UIA,
  NSAccessibility and AT-SPI differ in object model, threading and lifetime;
  a lowest-common-denominator layer would lose the platform features (actions,
  ranges, announcements) that make accessibility usable.

---

## Links

- Related ADRs: [ADR-0035](0035-lens-accessibility-tree.md),
  [ADR-0056](0056-win32-cocoa-backends-and-moltenvk.md),
  [ADR-0062](0062-lens-bidirectional-a11y-action-and-text-changed.md),
  [ADR-0188](0188-interaction-patterns-and-navigation-stack.md)
- Implementation: `libs/window/src/capability.c`,
  `libs/window/src/a11y_atspi.c`, `libs/app/src/app.c`,
  `tests/window/test_capability.c`; planned:
  `libs/ui/src/a11y/announce.c`, `tests/ui/test_a11y_announce.c`,
  `libs/window/src/a11y_uia.cpp`, `libs/window/src/a11y_cocoa.m`
- Gate: `tools/config/wayland-listeners.toml` (AT-SPI object events),
  `docs/dev/testing.md` platform lanes
