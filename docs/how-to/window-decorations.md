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

## Wire controls and gestures

| Control | Rust action |
| --- | --- |
| Close | `window_close()` |
| Minimize when `can_minimize` | `window_minimize()` |
| Maximize or restore when `can_maximize` | `window_unmaximize()` if `maximized`, otherwise `window_maximize()` |
| Drag the title area | `window_start_move()` |
| Grab an edge outside maximized or fullscreen mode | `window_start_resize(edge)` |

In an Optics app, handle move and resize in `AppBuilder::on_event`.
Use `optics_window::event::primary_press(event)` to hit-test logical
coordinates. Exclude interactive controls. Return false for a consumed
grab so the same press cannot activate content underneath. For resize
feedback, [select a cursor](set-pointer-cursors.md) and restore
`Cursor::Default` when leaving the edge.

The compositor can decline a request. Derive button state and layout from
each applied snapshot. Include snapshot changes in any render-skip
decision, even if the pixel dimensions are unchanged.
