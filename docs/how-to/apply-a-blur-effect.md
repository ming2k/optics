# How to apply a blur effect

Choose an exact Gaussian for an occasional image or a reusable Dual-Kawase
filter for a live backdrop. Both require the Vulkan backend on Linux or
Android. Use a sampled RGBA8_UNORM, BGRA8_UNORM or RGBA16_SFLOAT image.
The 16-bit path needs rgba16f storage support.

Record outside a render pass on the input's device. Make prior writes
visible to compute reads and keep the input in a sampleable layout.
Both paths preserve the extent. The output uses RGBA8_UNORM for 8-bit
inputs and RGBA16_SFLOAT for 16-bit inputs.

## Exact Gaussian

The following function records a blur into an active frame. It resolves
any pending producer before using the raw command buffer. Check the return
value before drawing the result in a later Canvas pass.

```c
#include <optics/gfx/effect.h>

optics_gfx_result blur_once(optics_gfx_frame *frame, optics_gfx_image *input,
                            optics_gfx_image **out) {
    optics_gfx_result result = optics_gfx_frame_materialize_image(frame, input);
    if (result != OPTICS_GFX_OK)
        return result;
    optics_gfx_effect_blur_desc blur = OPTICS_GFX_EFFECT_BLUR_DESC_INIT;
    blur.input = input;
    blur.sigma = 6.0f;
    return optics_gfx_effect_blur(&(optics_gfx_effect_blur_opts){
        .cmd = optics_gfx_frame_vk_command_buffer(frame), .desc = &blur, .out = out});
}
```

The operator records horizontal and vertical compute passes with a barrier
between them. It clamps sigma to 0–64 pixels and the radius to at most
64 texels. Zero sigma samples the source without spreading the colour.
The final barrier makes the result readable by compute and fragment shaders.

## Exact Gaussian output lifetime

The device leases the result from its transient pool. Keep the input alive
through submission. Submit and wait for all commands using the lease before
calling `optics_gfx_effect_reset(device)`. Reset invalidates **every** lease
in the device's current epoch. A CPU frame boundary can leave earlier GPU
work in flight.

For a persistent copy, wait for the producing commands to complete, then
call `optics_gfx_effect_promote(blurred, &owned)` before reset. Promotion
submits a copy and waits for it. Release the copy with
`optics_gfx_image_release(owned)`.

## Live compositor path

Create one filter per surface with `optics_gfx_blur_filter_create(device, &filter)`.
Check for success and keep it across frames. Use the following function
before opening the Canvas pass that samples the output.

```c
#include <optics/gfx/effect.h>

optics_gfx_result blur_backdrop(optics_gfx_frame *frame, optics_gfx_blur_filter *filter,
                                optics_gfx_image *input, optics_gfx_image **out) {
    optics_gfx_effect_blur_desc blur = OPTICS_GFX_EFFECT_BLUR_DESC_INIT;
    blur.input = input;
    blur.sigma = 6.0f;
    optics_gfx_result result = optics_gfx_blur_filter_apply(
        filter, &(optics_gfx_blur_filter_apply_opts){.frame = frame, .desc = &blur, .out = out});
    if (result != OPTICS_GFX_OK)
        return result;
    return optics_gfx_frame_materialize_image(frame, *out);
}
```

The filter owns the output for the current frame slot. Draw it with
`optics_gfx_canvas_draw_image` after a successful `optics_gfx_canvas_begin`
and check `optics_gfx_canvas_end`. Leave the output with the filter.
Release the filter with `optics_gfx_blur_filter_release` when finished.

## A second consumer of the same blurred image

At a pass boundary after materialization, call
[`optics_gfx_blur_filter_current`](../reference/effect.md#borrowing-the-slot-again-optics_gfx_blur_filter_current)
to borrow the same slot without scheduling another blur. To let an unused
blur be pruned, postpone materialization until you know the image is needed.

See the [effect reference](../reference/effect.md) for region updates,
ownership and error codes, and the [custom effect example](../../examples/getting_started/custom_effect.c)
for a complete frame.
