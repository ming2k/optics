# Provide window decorations

Read the active window from the thread running the event loop. Client
decorations can be integrated into the application's navigation or
toolbar. Keep window controls reachable above windowed overlays.

## Choose the frame owner

In Rust, read `optics_window::window_state()` once per build. Draw a frame
only if `state.needs_client_frame()` returns true. In C use
`optics_window_get_state()` from `<optics/window/state.h>` and check
`state.decoration == OPTICS_WINDOW_DECORATION_CLIENT && !state.fullscreen`.

On Wayland, Optics requests server decorations by default. The compositor
can select client decorations instead and can change its choice later.
Without the decoration protocol the client owns the frame.

For integrated controls, call `Config::client_side_decorations()` in Rust
or set `client_side_decorations` in the C app or window options. Optics
skips creating the optional XDG decoration object for that window, so
the application retains ownership across compositor policy changes.

Win32 and Cocoa supply native frames.
Headless runs have no frame. `Capability::Decorations` describes build
guarantees and cannot identify the configured owner of a particular window.

On the first configure, Optics uses positive `configure_bounds` dimensions
to constrain the default size on axes the compositor leaves to the client.
Explicit configure sizes take precedence. A later change of decoration
owner keeps the current geometry unless the compositor also requests a
new size.

Optics tracks the configure serial with each frame. Both presentation
paths acknowledge a resize or frame-mode change with its corresponding
buffer. An unchanged, newly hidden, or no-damage same-size state/hint
configure can acknowledge without redrawing once the prior configuration
has committed; if the build does redraw (for example updating focus
styling or client-side titlebar controls), the acknowledgement travels
with the new buffer. Hosts never need to acknowledge configure events
themselves.

## Wire controls and gestures

| Control | Rust action |
| --- | --- |
| Close | `window_close()` |
| Minimize when `can_minimize` | `window_minimize()` |
| Maximize or restore when `can_maximize` | `window_unmaximize()` if `maximized`, otherwise `window_maximize()` |
| Enter fullscreen when `can_fullscreen` | `window_fullscreen()` |
| Secondary press on the title area when `can_show_window_menu` | `window_show_window_menu(x, y)` |
| Drag the title area | `window_start_move()` |
| Grab an edge outside maximized or fullscreen mode | `window_start_resize(edge)` |

In an Optics app, handle move and resize in `AppBuilder::on_event`.
Use `optics_window::event::primary_press(event)` to hit-test logical
coordinates. Exclude interactive controls. Return false for a consumed
grab so the same press cannot activate content underneath. For resize
feedback, [select a cursor](set-pointer-cursors.md) and restore
`Cursor::Default` when leaving the edge.

On Wayland, the first touch contact uses the same primary-press callback
as a mouse click. Start the move or resize in that callback so the request
uses the contact's `wl_touch.down` serial. Releasing the contact, cancelling
the gesture or removing the device ends the grab. Additional fingers do
not take over an active drag.

Use `event::secondary_press(event)` in the same callback for the system
menu. Pass surface-local logical coordinates and consume the press only
if the request was sent. The serial expires at the end of dispatch.

Optics binds the highest xdg-shell version supported by the compositor
and generated headers, up to v7. Before v5, the four window management
capabilities default to available. With v5 or later, use the advertised
set. Treat `tiled` (v2) as adjacency, and `constrained` (v7) as sides to
exclude from resize gestures and cursor feedback. For C callers, test
the cardinal `OPTICS_WINDOW_RESIZE_*` bits in each mask.

During `suspended` (v6), the Wayland loop parks animation-driven paints
while continuing to process input and scheduled host wakes. Initial
presentation and resizes remain eligible. Use the hint to pause expensive
offscreen effects and uploads in your build callback. The first visible
frame on resume repaints the entire surface, even at the same size.

The compositor can decline a request. Derive button state and layout from
each applied snapshot. Include snapshot changes in any render-skip
decision, even if the pixel dimensions are unchanged.
