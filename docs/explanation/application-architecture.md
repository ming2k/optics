# Application architecture

Applications can use [gfx](../../libs/gfx/include/optics/gfx.h) directly or
add [text](../../libs/text/include/optics/text.h). A scene engine may submit
[depth-tested geometry](../reference/api.md#indexed-pass) followed by a
Canvas overlay. A document renderer can use [CPU Canvas](../how-to/render-on-cpu.md)
without a native display or event loop.

## The host owns the window

The host creates native objects, dispatches input, schedules work and
supplies an `optics_gfx_surface_native_desc`. Retain those native objects
until presentation has stopped and the surface has been released. Optics
owns its GPU resources and coordinates submission. See the
[frame lifecycle](../how-to/record-and-present-a-frame.md) and
[threading rules](../reference/thread-safety.md).

Portico is one such host. Its window loop can composite recorded Canvas
content and a UI snapshot. Other clients can supply their own window
system without depending on Portico.
