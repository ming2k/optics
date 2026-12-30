---
id: ADR-0217
title: "Allow Wayland pointer images to damage their own shared-memory surface"
status: accepted
date: 2026-12-26
scope: [window, ui, app, bindings, tools, tests]
amends: [ADR-0205]
superseded_by: null
negative_knowledge: false
---

# 0217. Allow Wayland pointer images to damage their own shared-memory surface

- Status: Accepted
- Date: 2026-12-26
- Decider: Project maintainer
- Decision record: On 2026-12-26 the maintainer directed implementation
  of the reviewed surface ownership rule during the pre-release review.
  The amendment preserves the swapchain damage contract in ADR-0205.

## Context and problem statement

An application can provide a pointer image on a dedicated Wayland surface.
The pointer uses immutable shared-memory buffers. Its surface has no
swapchain, so only the pointer implementation can tell the compositor
that the image has changed.

## Decision

Amend [ADR-0205 §3](0205-window-presenters-record-damage-in-the-gfx-ledger.md#3-enforced-by-the-build)
to assign buffer attachment and damage by surface role. The WSI alone
attaches swapchain buffers and submits their damage from the gfx ledger.
The single frame entry point and bufferless pacing commits are unchanged.

Only [the cursor backend](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/libs/window/src/wayland/cursor.c) may
attach and damage a dedicated shared-memory cursor surface. These calls
use `target->cursor_surface` directly. The cursor backend creates that
surface and commits the new image with damage covering its logical extent.
This permission ends when the surface loses its dedicated role. Any new
surface role requires its own ownership decision.

The UI resolves a single hint after layout. The app maps that hint to
window vocabulary. The native run owns one selector for the last hint,
the host pin, shape overrides and tool IDs. A host pin can select a shape
or a tool. Releasing it immediately restores the latest hint. A shape
override changes only the pixels used for that shape. Each backend owns
focus tracking, scaling and native resource conversion.

Use compositor shapes where available. For images, give the mouse and the
active tablet tool separate surfaces. Retire the pen surface on proximity
loss or seat removal before releasing the tool. A replacement seat gets
fresh tool bindings. A tablet cursor role cannot transfer to another tool.
Use each device's own entry serial. Hide by assigning a null cursor
surface. The other backends use a null Win32 cursor or a transparent
AppKit cursor scoped to the view.

## Alternatives and evidence

The compositor's theme remains the default. It cannot express custom
images. Omitting damage leaves the compositor free to reuse previous
pixels. Exempting the entire source file would allow damage to the main
window. Run `python3 tools/check_library_purity.py --self-test` to check
that the guard distinguishes both the caller and the target surface.

| Choice | Reason |
| --- | --- |
| One selector in window | The previous Win32 pin reset waited for a frame. Centralizing selection also covers applications without a UI host. An additional app setter would duplicate the window contract. |
| Native cursors for shapes and custom tools | Painting into the main canvas couples motion to presentation and requires hiding the system cursor. Native cursor images keep the hotspot and lifetime independent of scene damage. |
| Standard shapes plus independent tool IDs | Diagonal resize, move, copy and zoom have portable meanings. A brush or eyedropper can change without redefining a shared shape. IDs avoid exposing native pointers and stale handles across runs. |
| Platform theme fallback | Pointer entry leaves the initial image undefined. Load a client theme only when a device has no shape protocol. Delegate theme parsing to libwayland-cursor and keep document decoding out of Optics. |
| Static custom images | The compositor can animate standard shapes. Custom animation would need frame durations, independent deadlines and focus-aware cancellation. Defer that contract until an application requires it. The client theme fallback displays frame zero. |

Run `meson test -C build test_cursor wayland_cursor present_damage test_button leak_coverage`.
The selector test checks immediate restoration, rollback and resource drain.
The Wayland integration test requires libwayland-server and checks real
requests over a private socket. It compares the IDs of the selected,
attached, damaged and committed surfaces, checks the scaled image extent
and retires a pen during contact. The presenter test checks the swapchain
ledger independently. Native conformance exercises image creation and
tool selection on the platform under test.

## Consequences

New pointer images require a separate surface, one shared-memory buffer
per density, and cleanup at shutdown. Ordinary pointer motion needs no
additional commits. Revisit the guard if the cursor surface owner changes.

## References

- [Wayland pointer entry and cursor surfaces](https://wayland.freedesktop.org/docs/html/apa.html#protocol-spec-wl_pointer-request-set_cursor)
- [Cursor shape protocol](https://wayland.app/protocols/cursor-shape-v1)
- [Tablet tool cursor roles](https://wayland.app/protocols/tablet-v2)
- [Win32 cursor creation](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-createiconindirect)
- [AppKit cursor choices](https://developer.apple.com/documentation/appkit/nscursor)
