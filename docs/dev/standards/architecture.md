# Architecture

## Library graph

The Meson targets define the direct dependencies between Optics libraries.

| Target | Direct dependencies | Responsibility |
| :--- | :--- | :--- |
| [gfx](../../../libs/gfx/meson.build) | None | RHI, Canvas, compute, effects, geometry, color and math |
| [text](../../../libs/text/meson.build) | gfx | Shaping, layout and glyph atlases |
| [window](../../../libs/window/meson.build) | gfx | Windows, events, display pacing, platform services and host interface |
| [ui](../../../libs/ui/meson.build) | gfx, text | Headless UI, layout, input, icons, motion and accessibility |
| [app](../../../libs/app/meson.build) | window, ui | Application shell implementing the window host over a UI context |

## Architectural rules

- Preserve the [one-way graph](../../adr/0166-one-way-library-graph-and-enforced-invariants.md).
  Only `app` links both `window` and `ui`. Neither may include the other’s
  headers. A new dependency edge requires an ADR.
- Follow [library naming](../../adr/0170-semantic-module-naming-and-optics-namespace.md).
  Each `libs/<mod>/` installs headers under `include/optics/`, exports
  `optics_<mod>_` symbols and publishes `optics-<mod>` crates.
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

## Window surface ownership

Route swapchain damage through the [gfx frame ledger](../../adr/0205-window-presenters-record-damage-in-the-gfx-ledger.md).
The [Wayland cursor backend](../../adr/0217-wayland-cursor-surface-damage.md)
owns its separate shared-memory surfaces. The purity check enforces the
call sites and private compositor tests verify the target objects.

Keep [configured window state](../../adr/0218-configured-window-frame-ownership.md)
in `window`. The application chooses control layout and hit testing from
the applied snapshot. A static platform capability cannot tell a host
who owns the current window frame.

## Context allocation

Route UI and text context storage, including root objects and UI arenas,
through the [shared allocation helpers](../../../libs/context_alloc.h).
The device selects the allocator and records ownership. A null device
uses libc. Release context storage before dropping the device reference.
Font discovery adapters own the paths and coverage sets they return.
Release each complete match through the producing adapter.

The [purity check](../../../tools/check_library_purity.py) rejects direct
libc allocation calls in this code outside the three font adapters.
The [allocator test](../../../tests/optics/test_hostile_allocator.c)
checks failure recovery, live context counts and complete device teardown.

## Steady-state UI allocation

A frame building the same widgets as the previous frame must make no
libc allocation or deallocation calls from `optics_ui_begin` through
`optics_ui_end`, regardless of input. Use the per-frame arena for
temporary storage. Structural changes, including node entry, removal
and store resizing, may use the persistent allocator. Snapshot publication
after `optics_ui_end` is outside this interval.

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
| `[INV-ARCH-WLSLOT]` Wayland listeners cover every declared event | [Listener test](../../../libs/window/tests/wayland/test_wayland_listeners.py) |
| `[INV-ARCH-ARENA]` Steady-state UI frames avoid heap calls | [Allocator interception test](../../../libs/ui/tests/test_zero_alloc.c) |
| `[INV-ARCH-SCOPEDRAIN]` Live counts return to zero at the declared drain point | [Frame checks](../../../libs/gfx/src/vulkan/frame.c) and [resource tests](../../../libs/gfx/tests/core/test_resource_leak.c) |
