# Application architecture

Optics accepts drawing commands and text, then produces pixels for a
target chosen by the caller. A document renderer can use
[CPU Canvas](../how-to/render-on-cpu.md) without opening a window. A game
engine can submit [depth-tested geometry](../reference/api.md#indexed-pass)
and overlay a 2D Canvas in the same frame. The engine decides which objects
are visible, how they move and which materials to use.

The two libraries can be used together or you can link `optics-gfx` alone.

| Library | Inputs from the caller | Responsibility |
| --- | --- | --- |
| [gfx](../../libs/gfx/include/optics/gfx.h) | Geometry, decoded images, commands and a target | Rendering, synchronization, GPU resources and presentation |
| [text](../../libs/text/include/optics/text.h) | Text, font choices and layout constraints | Font discovery, shaping, line breaks, caret geometry and glyph atlases |

For example, a text editor uses Optics to lay out a paragraph and locate
a caret. Its toolkit handles focus, selection, editing and accessibility.
The native host communicates with the operating system's input method.

## The host owns the window

For a windowed application, the native window and the graphics surface
have different owners and lifetimes.

1. The host creates the native objects and lends their handles through
   `optics_gfx_surface_native_desc`. Optics creates the corresponding
   graphics surface and manages its swapchain.
2. The host processes events, reports size changes and decides when to
   draw. Optics acquires a frame, executes the caller's rendering commands
   and presents the result.
3. Before retiring the native objects, the host stops scheduling work on
   that target, waits for outstanding presentation work and releases the
   graphics surface. A host can repeat this process when Android replaces
   a native window while the application is still running.

See the [frame lifecycle](../how-to/record-and-present-a-frame.md) and
[threading rules](../reference/thread-safety.md). An
[offscreen target](../how-to/render-offscreen.md) needs no native handles.

## Using Portico as the host

[Portico](https://github.com/formastack/portico) provides native windows and
independent services such as audio and controller input. Its optional
`portico-render` adapter manages Optics device and surface references for
the window loop. The `portico-ui` toolkit builds widget layouts and
snapshots using graphics and text. The `portico-app` shell connects the
toolkit to the host.

An existing engine can keep its window loop and use Optics directly.
Conversely, a Portico application can supply another renderer. The only
dependency between the projects is from Portico's optional graphics
packages to the public Optics SDK.
