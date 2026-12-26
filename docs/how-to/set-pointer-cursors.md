# Set pointer cursors

An Optics application can follow the hovered widget, pin a cursor while a tool
is active, or supply images for specific shapes. Include `<optics/app.h>` in C.
Rust applications can use `optics_app::{ui, window}`.

## Choose the scope

| Goal | C API | Rust API |
| --- | --- | --- |
| Use an arrow over ordinary controls, keeping the hand over links | `optics_ui_set_control_cursor_policy(ui, OPTICS_UI_CURSOR_POLICY_ARROW)` | `frame.set_control_cursor_policy(ui::CursorPolicy::Arrow)` |
| Change the cursor only over a canvas | Set `optics_ui_viewport_opts.cursor` | `frame.viewport("crop", Some(list), revision).cursor(ui::CursorHint::Crosshair).show()` |
| Keep the hand closed during a drag | `optics_ui_set_cursor_hint(ui, OPTICS_UI_CURSOR_GRABBING)` | `frame.set_cursor_hint(ui::CursorHint::Grabbing)` |
| Hide the pointer inside the window | `optics_window_set_cursor(OPTICS_WINDOW_CURSOR_HIDDEN)` | `window::set_cursor(window::Cursor::Hidden)` |
| Resume the latest UI hint | `optics_window_set_cursor(OPTICS_WINDOW_CURSOR_DEFAULT)` | `window::set_cursor(window::Cursor::Default)` |

A pin wins until changed or released. Without a pin, a frame hint wins over
the topmost widget under the pointer. The next frame clears the frame hint.
The control policy persists on that UI context and affects subsequently built
controls. Text fields, resize handles, links and explicit row policies keep
their own hints. Hiding the pointer leaves input and the text caret alone.

For a crop tool, prefer a viewport hint so that menus and other controls can
still change the cursor when they cover the image.

```c
optics_ui_viewport_opts viewport = {
    .box = {.id = "crop", .width = 640, .height = 480},
    .list = image_list,
    .revision = revision,
    .cursor = OPTICS_UI_CURSOR_CROSSHAIR,
};
(void)optics_ui_viewport(ui, &viewport);
```

## Supply an image

Create native images on the window thread during an active run, typically
during startup. Decode assets in the application. Supply tightly packed
premultiplied BGRA bytes in top-to-bottom row order. A 24 × 24 logical
image uses 2,304 bytes at 1× and 9,216 bytes at 2×. Supply consecutive
densities from 1× through at most 4×. The hotspot is measured from the
top left in logical pixels and must be inside the image.

```c
const optics_window_cursor_image_opts image = {
    .width = 24, .height = 24,
    .hotspot_x = 4, .hotspot_y = 20,
    .count = 2,
    .variants = {pen_1x, pen_2x},
    .byte_counts = {2304, 9216},
};
optics_window_cursor_id pen = optics_window_cursor_create(&image);
```

Store the returned ID in application state. The window copies the pixels
before returning. Select the tool when entering pen mode and fall back to
a standard shape if creation or selection failed.

```c
if (!optics_window_set_custom_cursor(pen))
    optics_window_set_cursor(OPTICS_WINDOW_CURSOR_CROSSHAIR);
```

Use `DEFAULT` when leaving pen mode. Reuse the ID until the tool is retired,
then call `optics_window_cursor_release(pen)`. Releasing the selected tool
resumes UI hints immediately. Run teardown frees any remaining images.
An expired ID cannot select a tool in a later run.

The Rust handle releases the image on drop. Keep the handle in window-thread
state for as long as the tool is available.

```rust
let pen = window::CustomCursor::new((24, 24), (4, 20), &[pen_1x, pen_2x]);
if !pen.as_ref().is_some_and(|tool| tool.select()) {
    window::set_cursor(window::Cursor::Crosshair);
}
```

To replace every occurrence of one standard shape, call
`optics_window_set_cursor_image(shape, &image)` or
`window::set_cursor_image(shape, size, hotspot, variants)`. Check the boolean
result. Failure preserves the old image. Pass `nullptr` in C or call
`window::reset_cursor_image(shape)` in Rust to restore the platform image.
Replacing `DEFAULT` affects the arrow only. `HIDDEN` cannot take an image.

## Check platform behavior

Move between a control and a text field, pin and release a tool with the
pointer stationary, then leave and re-enter the window. The current selection
should return on entry. Check the hotspot on displays with different scales.

Wayland prefers compositor shapes and falls back to `wayland-cursor` with
`XCURSOR_THEME` and `XCURSOR_SIZE` when the shape protocol is unavailable.
The fallback uses the first theme frame. Custom images are static on every
backend. Win32 uses a crosshair for stock zoom and an arrow for copy outside
native drag operations. Cocoa uses an arrow for busy and a closed hand for
move. Headless UI contexts still resolve hints. Native image creation needs
an active native window run.
