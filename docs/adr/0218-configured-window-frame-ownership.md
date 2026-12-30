---
id: ADR-0218
title: "Expose configured window frame ownership to hosts"
status: accepted
date: 2026-12-26
scope: [window, app, bindings, tests]
amends: []
superseded_by: null
negative_knowledge: false
---

# 0218. Expose configured window frame ownership to hosts

- Status: Accepted
- Date: 2026-12-26
- Decider: Project maintainer
- Decision record: On 2026-12-26 the maintainer directed implementation
  of the reviewed window ownership model during the pre-release review.
  Applications choose their controls using the applied configuration.

## Context and problem statement

A Wayland compositor may omit the decoration protocol or choose a different
mode from the one requested by the client. A host relying on a server
frame can lose all mouse-accessible window controls. Checking a static
backend capability cannot distinguish those outcomes.

## Decision

Keep protocol objects, input serials and state transitions in window.
Publish one value snapshot to C and Rust hosts. Collect decoration,
toplevel and capability events until the corresponding surface configure.
Publish the batch before notifying resize observers. Wake the host for a
state change even when geometry stays constant. Repeated identical state
does not request another frame. Preserve the last normal size on each
axis the compositor delegates during restore.

By default, negotiate server decorations when the protocol is present
and respect the configured owner. For a host that explicitly owns its
Wayland controls, skip the optional decoration object for that toplevel.
Requesting client mode on the object would still allow a compositor
to select server mode and suppress controls under a borderless policy.

| Configuration | Applied frame owner |
| --- | --- |
| No active native window or initial negotiation incomplete | None |
| Native Win32 or Cocoa window | Native |
| Wayland with integrated controls or without the decoration manager | Client |
| Wayland with negotiated decorations | The owner from the latest applied decoration event |

Wait for the first negotiated owner before presenting. A missed startup
deadline fails window creation. On xdg-shell versions with
`wm_capabilities`, expose the controls the compositor advertises. Older
versions permit both minimize and maximize requests.

The app forwards the host's policy. Hosts own frame layout, control labels
and hit testing. Client controls are hidden during fullscreen. Hosts request
interactive operations through the existing pre-fold event seam
([ADR-0107](0107-iris-pre-lens-event-seam.md)) during the initiating pointer grab.
The window library continues to work without a UI engine.

## Alternatives and evidence

- Forcing a client frame everywhere duplicates controls on surfaces with
  native decorations. Desktop-name checks also miss per-surface policy.
- A second shell owner such as libdecor could provide shared controls but
  would require integrating its configure, content geometry and event
  lifecycle with the existing presenter. A value snapshot retains a
  single shell owner and allows applications to reuse their normal UI.
- A default app widget would preselect a layout and input policy for all
  applications. Revisit once multiple hosts share those requirements.

Run `meson test -C build wayland_toplevel` with libwayland-server installed.
The private connection tests both ownership policies with and without
the decoration manager, configure ordering, capability updates, invalid
resize requests and restore geometry. The Sway conformance suite starts
real windows under both policies and checks that the snapshot is cleared
after the run. A compositor can still choose its own negotiated mode.

## Consequences

Each host must draw its controls when it owns the frame. State changes
can invalidate layout independently of resize. The addition preserves
the one-way library graph and keeps build capabilities independent of per-window state.

## References

- [XDG decoration](https://wayland.app/protocols/xdg-decoration-unstable-v1)
- [XDG shell](https://wayland.app/protocols/xdg-shell)
- [Host integration](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/docs/how-to/window-decorations.md)
