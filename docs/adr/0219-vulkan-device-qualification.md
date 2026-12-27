---
id: ADR-0219
title: "Qualify Vulkan devices independently of CPU architecture"
status: accepted
date: 2026-12-27
scope: [gfx, window, ci, tests]
amends: []
superseded_by: null
negative_knowledge: true
---

# 0219. Qualify Vulkan devices independently of CPU architecture

- Status: Accepted
- Date: 2026-12-27
- Decider: Project maintainer
- Decision record: On 2026-12-27, during the 0.0.129 release review, the
  maintainer approved qualifying Vulkan devices independently of the CPU
  architecture.

## Context and problem statement

An ARM64 Linux binary can run against an integrated GPU, a discrete GPU
or a software Vulkan driver. The CPU architecture alone predicts none of
the limits that a Canvas pipeline needs. The same issue occurs on x86_64.

Device creation previously ranked GPUs before checking the 160-byte
push-constant budget. An otherwise preferred adapter could prevent a
second, compatible adapter from being selected. Feature checks and
logical-device enablement also had separate lists. The fixed-capacity heap
requested variable descriptor counts while the built-in shaders' dynamically
uniform indices lacked the corresponding core feature requests.

## Decision

Keep three decisions independent.

| Decision | Owner | Evidence |
| --- | --- | --- |
| Native graphics API | [Meson target OS](../../libs/gfx/meson.build) | [ADR-0212](0212-native-platform-gpu-backends-and-cross-native-shader-abi.md) |
| CPU instruction selection | Compiler target and individual CPU kernels | Portable C tests and [controlled benchmarks](../dev/standards/performance.md) |
| GPU eligibility and enabled capabilities | [Vulkan selector](../../libs/gfx/src/vulkan/selection.c) inside gfx | Device properties, queues, features, extension bundles and caller constraints |

Evaluate every candidate against the renderer's actual requirements before
ranking it. Respect [strict DRM affinity](0049-strict-drm-vulkan-device-selection.md).
Keep optional capabilities out of scoring. Use the winner's feature,
extension and queue choices directly in logical device creation.
The driver still decides whether to grant elevated queue priority.
Check surface-specific presentation support when the surface exists.

Keep rejected candidates out of the thread-local error slot on success.
Make individual rejections available through the existing logger. If no
candidate qualifies, preserve an actionable reason in the error slot,
preferring a matching DRM device over unrelated adapters.

## Alternatives and evidence

- **A second Linux backend for ARM.** This duplicates shader and presentation
  work for GPUs that already meet the Vulkan contract. Evaluate a new API
  only against an identified deployment that cannot use the existing paths.
- **A 128-byte shader profile.** The [Canvas push block](../../libs/gfx/src/canvas/internal.h)
  uses all 160 bytes, and [custom effects](0182-published-bindless-contract-and-custom-effect-seam.md)
  may use the same budget. Moving built-in fields into buffers alone would
  leave those consumers uncovered. A smaller budget needs deployment
  evidence and an explicit shader ABI migration.
- **Implicit software fallback.** [CPU Canvas](0019-canvas-backend-seam-and-cpu-backend.md)
  provides offscreen pixels. A visible Wayland software path also needs
  buffer lifetime, damage, image and effect semantics. Keep backend choice
  explicit. Lavapipe remains a Vulkan implementation.
- **A global SIMD dispatcher.** No measured bottleneck justifies another
  dispatch layer. If profiling identifies one, compare a specialized
  batch kernel to the portable implementation on the target CPU and
  verify numerical and pixel parity before adopting it.

## Consequences

Some devices now fail at selection instead of failing during a later draw.
Fixed-capacity heaps can run without variable descriptor counts. The five
library boundaries, installed ABI and shader bindings stay unchanged.

The [selector tests](../../libs/gfx/tests/vulkan/test_vulkan_selection.c) exercise
synthetic multi-GPU systems without a driver. The [integration tests](../../libs/gfx/tests/vulkan/test_device.c)
check public diagnostics against a Vulkan driver. Run release and sanitized
Linux jobs on each CPU architecture. Software Vulkan results cover that
driver only. Record [physical GPU qualification](../dev/guides/release.md#linux-vulkan-hardware)
separately for each target board and driver.

## References

- [Decision process](../governance.md#decisions)
- [Vulkan device selection](../explanation/vulkan-backend.md#device-selection)
- [Platform support tiers](0202-platform-support-tiers-and-thin-backends.md)
