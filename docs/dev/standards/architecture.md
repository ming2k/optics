# Architecture

## Library graph

The Meson targets define the direct dependencies between Optics libraries.

| Target | Direct dependencies | Responsibility |
| :--- | :--- | :--- |
| [gfx](../../../libs/gfx/meson.build) | None | Devices, graphics surfaces, submission, Canvas, indexed geometry, compute, effects, color and math |
| [text](../../../libs/text/meson.build) | gfx | Shaping, layout and glyph atlases |

## Assigning responsibility

Keep work required to execute rendering commands or lay out text in
Optics. Follow the [host contract](../../explanation/application-architecture.md)
when an operation crosses the native window boundary.

- A graphics backend may use a native handle to create a presentation
  surface. The host owns the handle, protocol events and frame scheduling.
- Text provides measurements and caret positions. Editing, widget layout,
  focus and input method integration belong to the toolkit and host.
- Submit indexed geometry through `gfx`. Scene traversal, material selection,
  asset loading and game logic remain with the caller.

## Architectural rules

- The [Optics and Portico split](../../adr/0235-optics-and-portico.md) confines
  Optics to gfx and text. Neither depends on a window, UI toolkit or app host.
  Use `<optics/...>`, `optics_<module>_` and `optics-<module>` in C and Rust.
- Keep the [core independent of asset formats and branded materials](../../adr/0174-pure-graphics-ui-core-retire-format-parsers-3d-and-materials.md).
  Callers decode documents and images before passing graphics primitives
  to the library.
- Review whether callers can already compose a proposed operation.
  Apply the [API design rules](api-design.md) to new interfaces. Remove
  superseded APIs in the same change without compatibility shims.
  Before 1.0 the SONAME includes the full version.
- Reserve standard output for applications and IPC. Send library
  diagnostics to standard error.

The [purity checker](../../../tools/check_library_purity.py) checks direct
Optics includes against the graph, including relative paths and transitive
public dependencies. It rejects relative paths into another library’s
private sources.
It also checks graphics API headers, retired library directories, branded
identifiers and library output. Review Meson dependencies and embedded
parsers separately. On Linux the [install plan test](../../../tests/project/test_install_plan.py)
also checks Meson’s shared library linker inputs against the allowed
transitive dependencies before the linker removes unused libraries.

## Rendering backends

Keep `gfx` a single library with one ABI per target and no optional modules.
Select the [native GPU backend](../../adr/0212-native-platform-gpu-backends-and-cross-native-shader-abi.md)
at compile time. Keep graphics API headers inside `gfx`. Expose GPU-free
Canvas rendering through `<optics/gfx/canvas_cpu.h>`. See the
[platform matrix](../cross-platform.md) for capabilities.

[WASI](../../adr/0215-wasi-canvas-and-webgpu.md) selects CPU or WebGPU at
build time. The driver owns rendering resources and presentation. The
host owns registration, input, scheduling and recovery. Verify both
[installed SDKs](../guides/profile-wasi-canvas.md#verify-the-installed-sdks).

## Context allocation

Route text context allocations through the [device helpers](../../../libs/context_alloc.h).
Free storage before dropping the final device reference. Portico uses the
same public allocation contract for UI contexts.

## Enforced invariants

Apply the [evidence policy](../../governance.md#evidence-and-invariants).
To claim a capability shipped, identify a reachable non-test caller.
To claim retirement, show removal across all callers. Cite the test or
experiment behind each measurement and state its limits.

Enforce system invariants through the compiler, build or deterministic
tests. Express local contracts through types, constants and focused
tests. Avoid global labels for local details. Revise or retire checks
with the behavior they protect.

| Contract | Enforcement |
| :--- | :--- |
| `[INV-ARCH-SCOPEDRAIN]` Live counts return to zero at the declared drain point | [Frame checks](../../../libs/gfx/src/vulkan/frame.c) and [resource tests](../../../libs/gfx/tests/core/test_resource_leak.c) |
