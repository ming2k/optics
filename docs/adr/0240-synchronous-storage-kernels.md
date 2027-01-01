---
id: ADR-0240
title: "Synchronous storage kernels with explicit device capabilities"
status: accepted
date: 2027-01-01
scope: [gfx]
amends: []
superseded_by: null
negative_knowledge: false
---

# 0240. Synchronous storage kernels with explicit device capabilities

- Status: Accepted
- Date: 2027-01-01
- Decider: Project maintainer
- Decision record: Retained during the 2027-01-01 integration of the
  Windows graphics work into main. Wavora uses this interface to run a
  built-in visual effect without a second device or a separate queue.

## Context and problem statement

[ADR-0212](0212-native-platform-gpu-backends-and-cross-native-shader-abi.md)
leaves raw compute on native backends open. A client that owns a small
offline-compiled compute program needs a way to run it and get CPU-visible
results. Linking Vulkan's raw command buffer APIs on every platform would
force the host to depend on a graphics API and descriptor scheme that the
platform driver does not implement.

## Decision

Expose a device query for the combination of code format and one-buffer
binding model. A synchronous kernel owns one fixed-capacity storage buffer,
a reusable pipeline, staging allocations and a reference to the device.
The caller owns the input and output words. Submit and wait through the
same device queue synchronization as presentation. Retain the current
Vulkan compute API and capability set.

The initial implementation accepts offline-compiled DXIL on Direct3D 12
with a single bounded raw UAV descriptor at u0. Device support is explicit.
Other devices report unsupported for this binary format. Code is trusted
application input. User-provided shaders need a separate validation model.

## Alternatives and evidence

A second application-owned device adds interop, lifecycle and synchronization
costs. A raw root UAV would omit the buffer extent. A shader-visible heap
stores that extent without requiring a new public descriptor API. Retained
allocations keep staging setup outside steady-state dispatches.

Use the public-contract tests on every host and the Windows
`d3d12_storage` WARP test for partial groups, repeated submissions, invalid
dimensions, length checks, device ownership and removal. Physical-device performance
and cross-backend shader equivalence require separate evidence.

## Consequences

Each dispatch transfers the full buffer twice and blocks until the GPU
finishes. A caller should bound the working size and profile under load.
This interface makes no claim of zero-copy rendering, bindless images,
multi-pass effects or portable translation of arbitrary SPIR-V programs.

A driver stall or persistent signal allocation failure can hold the queue
lock indefinitely. A timer cannot safely authorize command allocator reuse
or free the GPU buffers of work that may still be executing. Forcing device
removal also affects unrelated users of that adapter in the process. A
bounded return needs queue-owned in-flight resources and deferred retirement
after actual fence completion or removal. That design must cover both
presentation and compute, including device shutdown and failure to signal.

## References

- [API contract](../reference/api.md#storage-kernels)
- [Decision process](../governance.md#decisions)
