# Your first 2D canvas application

You will trim and extend `examples/getting_started/canvas_window.c`: a native
window that records 2D vector geometry through `optics_window` and
`optics_gfx_encoder` without pulling in `optics_ui` or `optics_text`. By the end
you will understand how `optics_window_run`, display-list recording, and the
encoder transform stack fit together.

## Step 1 — Start from a Known-good Skeleton

Open [`examples/getting_started/canvas_window.c`](../../examples/getting_started/canvas_window.c).
The example links only `optics_window` and `optics_gfx`, owns a native window
via `optics_window_run`, and records each frame inside its `.record` callback:

```c
static void on_record(optics_gfx_encoder *enc, float scale, void *user)
```

`window` manages the Vulkan device, swapchain surface, resize handling, and
frame pacing; your callback only records vector commands into `enc`.

## Step 2 — Minimum Viable Frame

Replace the drawing inside `on_record` (between `optics_gfx_encoder_save` and
`optics_gfx_encoder_restore`) with a dark background and a blue rectangle:

```c
fill_geom(enc, optics_gfx_geom_rect((optics_gfx_rect){0, 0, (float)w, (float)h}),
          optics_gfx_color_rgba_premul(18, 21, 28, 255));

fill_geom(enc, optics_gfx_geom_rect((optics_gfx_rect){100, 100, 400, 300}),
          optics_gfx_color_rgba_premul(60, 140, 220, 255));
```

Build and run:

```bash
meson compile -C build && ./build/examples/getting_started/canvas_window
```

A blue rectangle appears on a dark background. Press `Esc` to close.

## Step 3 — Add a Circle and a Rounded Rectangle

`optics_gfx_geometry` is a plain value type covering rectangles, rounded
rectangles / squircles, circles, and arena-backed paths. Add a yellow circle on
top of the rectangle:

```c
fill_geom(enc, optics_gfx_geom_circle(400.0f, 300.0f, 80.0f),
          optics_gfx_color_rgba_premul(255, 200, 80, 255));
```

For arbitrary vector paths, create an `optics_gfx_arena` once, reset it per
frame with `optics_gfx_arena_reset`, build an `optics_gfx_path` with
`optics_gfx_path_create` (`[[nodiscard]]`), wrap it via
`optics_gfx_geom_path` (with `width = 0.0f` for a fill), and pass it to
`optics_gfx_encoder_draw_geometry`.
See [ADR-0001](../adr/0001-project-foundations.md) for the value-vs-handle
split.

## Step 4 — Animate with the Transform Stack

Bracket geometry with `optics_gfx_encoder_save` / `optics_gfx_encoder_restore`
and transform calls, then call `optics_window_request_animation_frame()` to
drive the next tick:

```c
optics_gfx_encoder_save(enc);
optics_gfx_encoder_translate(enc, &(optics_gfx_encoder_translate_opts){.x = 400.0f, .y = 300.0f});
optics_gfx_encoder_rotate(enc, app->time);
optics_gfx_encoder_translate(enc, &(optics_gfx_encoder_translate_opts){.x = -400.0f, .y = -300.0f});

fill_geom(enc,
          optics_gfx_geom_rrect((optics_gfx_rect){360, 260, 80, 80},
                                optics_gfx_corner_radii_uniform(12.0f), 0.0f),
          optics_gfx_color_rgba_premul(255, 200, 80, 255));

optics_gfx_encoder_restore(enc);
optics_window_request_animation_frame();
```

The rounded square now spins smoothly around `(400, 300)` at the display's
refresh cadence.

## Step 5 — Handle Input

`optics_window_opts.on_event` receives typed pointer, keyboard, and window
events before they are folded:

```c
static optics_window_event_disposition on_event(optics_window_event *ev, void *user) {
    canvas_window_state *app = user;
    if (ev->type == OPTICS_WINDOW_EVENT_POINTER_MOVE) {
        app->pointer_x = ev->pointer.x;
        app->pointer_y = ev->pointer.y;
    } else if (ev->type == OPTICS_WINDOW_EVENT_KEY && ev->keyboard.pressed &&
               ev->keyboard.key == OPTICS_WINDOW_KEY_ESCAPE) {
        optics_window_close();
    }
    return OPTICS_WINDOW_EVENT_PASS;
}
```

## What you now know

- How `optics_window_run` owns the window, Vulkan device, swapchain, and resize
  lifecycle so 2D apps only record display lists.
- How `optics_gfx_encoder_draw_geometry` pairs `optics_gfx_geometry` with an
  `optics_gfx_brush` via a single options descriptor.
- How the encoder transform stack (`save` / `restore` / `translate` / `rotate` /
  `scale`) and `optics_window_request_animation_frame` drive animation.

## What's next

| Want to... | Read |
|---|---|
| Drive `optics_gfx_device`, `optics_gfx_surface`, and `optics_gfx_canvas` directly | [How to record and present a frame](../how-to/record-and-present-a-frame.md) |
| Render headless without a window | [How to render offscreen](../how-to/render-offscreen.md) |
| See every canvas & encoder method | [`libs/gfx/include/optics/gfx/canvas.h`](../../libs/gfx/include/optics/gfx/canvas.h) |
