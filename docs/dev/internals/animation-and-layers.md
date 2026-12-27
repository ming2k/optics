# Animation, opacity and layers

## Command and group opacity

[UI replay](../../../libs/ui/src/render/replay.c) passes node opacity to
the [command encoder](../../../libs/ui/src/render/commands.c), which applies
it to drawing commands. [Ghost rendering](../../../libs/ui/src/render/ghost.c)
combines the exit animation with the captured node opacity. Both paths can
fade a panel without allocating an offscreen surface for each node.

Command opacity and group opacity differ where primitives overlap.
A group composites its children first and applies opacity once. An
explicit layer preserves this behavior at the cost of an intermediate
surface and another composite. See [ADR-0109](../../adr/0109-premultiplied-command-opacity-scissor-bounded-layers-and-glyph-run-batching.md).

## Color at low alpha

Packed command colors store straight sRGB and linear alpha. A fade changes
alpha and preserves RGB until alpha reaches zero. The renderer decodes
sRGB and premultiplies in linear light. Premultiplying eight-bit sRGB
before decoding would discard precision and cause flicker near zero.
Interpolation uses premultiplied linear values to avoid fringes through
transparent endpoints. See [ADR-0211](../../adr/0211-straight-srgb-color-contract-and-linear-premultiplication.md).

## Layer bounds

The [Vulkan backend](../../../libs/gfx/src/canvas/vulkan/backend.c) intersects
the layer bounds with the active scissor. The offscreen pass and restore
composite cover that intersection. A small visual change can still incur
full-surface work if the requested bounds span the screen. See
[ADR-0190](../../adr/0190-layer-composition-bounded-layers-and-transient-surfaces.md).

## Glyph batching

[Text layout](../../../libs/text/src/layout.c) batches GPU glyphs up to
`TEXT_RUN_BATCH` and retains the atlas image while the batch is pending.
A page change or atlas clear can require a flush. Host coverage has a
different lifetime. A glyph lookup can recycle its storage in place,
so the encoder captures pending host coverage before the next lookup.

## Diagnostic signals

| Symptom | Check |
| :--- | :--- |
| More passes during a fade | Compare `optics_gfx_canvas_get_plan_stats` pass counts and inspect explicit layer bounds. |
| Low-alpha flicker | Compare the [CPU](../../../libs/gfx/tests/canvas/test_canvas_cpu.c) and [GPU](../../../libs/gfx/tests/canvas/test_canvas_render.c) ramps. Check straight RGB before decoding. |
| A GPU command for each glyph | Trace batch flushes against page changes, atlas clears and batch capacity. |
