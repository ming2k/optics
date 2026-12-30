# How to record and present a frame

This guide records a caller-managed Vulkan pass. For depth-tested
triangles with an optional Canvas overlay on Vulkan or WebGPU, use the
[indexed pass](../reference/api.md#indexed-pass) after acquiring a full
frame. It manages its own attachments and begins and ends its own passes.

## Prerequisites

You have an `optics_gfx_device *d` and an `optics_gfx_surface *s`. The
[host](../explanation/application-architecture.md#the-host-owns-the-window)
keeps the native handles alive. You can also
[render offscreen](render-offscreen.md).

If you use Portico's render adapter, it already acquires and presents the
frame. Record drawing commands in the callback as shown in
[Portico's Canvas example](https://github.com/formastack/portico/blob/main/examples/getting_started/canvas_window.c).

## The pattern

```c
optics_gfx_frame *frame;
if (optics_gfx_surface_begin_frame(s, nullptr, &frame) != OPTICS_GFX_OK) {
    /* surface lost — skip this iteration */
    return;
}

optics_gfx_pass_attachment att = {
    .view        = VK_NULL_HANDLE,   /* use swapchain image */
    .load_op     = OPTICS_GFX_LOAD_CLEAR,
    .store_op    = OPTICS_GFX_STORE_STORE,
    .clear_color = { 0.1f, 0.1f, 0.12f, 1.0f },
};
optics_gfx_pass_desc pass = {
    .type                   = OPTICS_GFX_TYPE_PASS_DESC,
    .color_attachment_count = 1,
    .color_attachments      = &att,
};
optics_gfx_frame_begin_pass(frame, &pass);

/* Record vkCmd* draws against optics_gfx_frame_vk_command_buffer(frame). */

optics_gfx_frame_end_pass(frame);
(void)optics_gfx_frame_submit (frame);
(void)optics_gfx_frame_present(frame);
```

## What each call does

| Call                          | What happens                                                           |
|-------------------------------|------------------------------------------------------------------------|
| `optics_gfx_surface_begin_frame`    | Waits on the in-flight fence for this frame slot, acquires the next swapchain image, begins the command buffer. |
| `optics_gfx_frame_begin_pass`       | Transitions the swapchain image to `COLOR_ATTACHMENT_OPTIMAL`, calls `vkCmdBeginRendering` with the desc. |
| (your draws)                  | Run between `begin_pass` and `end_pass`.                               |
| `optics_gfx_frame_end_pass`         | Calls `vkCmdEndRendering`, transitions the image to `PRESENT_SRC_KHR`. |
| `optics_gfx_frame_submit`           | Ends the command buffer, calls `vkQueueSubmit2`.                       |
| `optics_gfx_frame_present`          | Calls `vkQueuePresentKHR` and rotates the frame slot.                  |

## Adding a depth attachment

Provide a caller-owned image view in the pass desc:

```c
optics_gfx_pass_depth_attachment depth = {
    .view        = my_depth_view,
    .format      = VK_FORMAT_D32_SFLOAT,
    .load_op     = OPTICS_GFX_LOAD_CLEAR,
    .store_op    = OPTICS_GFX_STORE_DONT_CARE,
    .clear_depth = 1.0f,
};
optics_gfx_pass_desc pass = {
    .type                   = OPTICS_GFX_TYPE_PASS_DESC,
    .color_attachment_count = 1,
    .color_attachments      = &att,
    .depth                  = &depth,
};
```

When you write a custom depth-buffered renderer, create an `optics_gfx_target`
depth image matching the surface extent and recreate it on surface resize.

## Recording with a module

For 2D content, do not call `optics_gfx_frame_begin_pass` yourself —
`optics_gfx_canvas_begin` does it internally. Custom `optics_gfx_graphics_pipeline`
draws expect to be recorded inside an active pass that you began with
`optics_gfx_frame_begin_pass`.

You can mix raw Vulkan recording with module drawing within the same
pass; both write to the same command buffer returned by
`optics_gfx_frame_vk_command_buffer`.

## Handling resize and surface loss

| Symptom                                            | Response                                |
|----------------------------------------------------|-----------------------------------------|
| Window resized                                     | Call `optics_gfx_surface_resize(s, w, h)` before the next frame. |
| `optics_gfx_surface_begin_frame` returns `OPTICS_GFX_ERROR_SURFACE_LOST` | The swapchain is stale (`OUT_OF_DATE`). Pull the new framebuffer size from your window system and call `optics_gfx_surface_resize(s, w, h)` before the next frame; skip this one. |
| `optics_gfx_frame_present` returns `OPTICS_GFX_ERROR_SURFACE_LOST` | Resize before drawing again. A suboptimal result alone succeeds when extent and orientation are unchanged. |
| Acquire or present returns `OPTICS_GFX_ERROR_NATIVE_SURFACE_LOST` | Stop rendering, release the canvas and surface, and create replacements for a valid native window. Retain the device. |
| `vkQueueWaitIdle` errors with `VK_ERROR_DEVICE_LOST` | Recreate the `optics_gfx_device`. Persistent state (images, buffers, pipelines) must be recreated too. |

## Measure a submission

Collect the previous results immediately after acquiring a frame. Keep one
pending submission ID per frame slot **on each surface**. Read it before
replacing it. Discard the mapping when recreating a surface. An acquired
image index identifies image history and can differ from the frame slot.

```c
optics_gfx_timestamp_result results[OPTICS_GFX_MAX_TIMESTAMP_RESULTS] = {};
uint32_t count = OPTICS_GFX_MAX_TIMESTAMP_RESULTS;
optics_gfx_frame_collect_timestamps_opts opts = {
    .out = results, .inout_count = &count,
};
if (optics_gfx_frame_collect_timestamps(frame, &opts) == OPTICS_GFX_OK) {
    /* Consume results for the previous submission in this slot. */
}
optics_gfx_frame_timestamp_uploads(frame, "upload-batches");
optics_gfx_frame_timestamp_begin(frame, "recorded");
/* Record commands here. */
optics_gfx_frame_timestamp_end(frame);
```

Use labels that remain valid until collection. A shorter buffer receives
only its capacity. The returned count still reports every available entry.
Rust callers can use `Frame::collect_timestamps` with a visitor receiving
the label and milliseconds, then `timestamp_uploads`, `timestamp_begin` and
`timestamp_end`. Balance every scope, including scopes beyond the limits.

Nested command scopes overlap. The upload aggregate measures separate
batch submissions and excludes pre-frame transfers. Zero indicates a
measured empty or zero-duration interval. Missing results can reflect
unsupported queries, incomplete work or a slot that was never reused.
Keep rendering long enough to collect delayed results. Avoid adding waits
to observed frames. Compare against a run with instrumentation disabled.

See [ADR-0207](../adr/0207-upload-batch-timestamps.md) for batch lifetimes and
[ADR-0206](../adr/0206-retained-upload-buffers.md) for producer storage reuse.

## See also

- [Vulkan backend explanation](../explanation/vulkan-backend.md) — the
  same lifecycle in prose, with diagrams.
- [How to render offscreen](render-offscreen.md) — headless device/surface/frame loop.
- [Portico's windowed shader example](https://github.com/formastack/portico/blob/main/examples/getting_started/shader_window.c) — caller-owned Vulkan pipeline inside a managed window frame.
