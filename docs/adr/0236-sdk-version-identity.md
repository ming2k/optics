---
id: ADR-0236
title: "Exact SDK version identity across C and Rust"
status: draft
date: 2026-12-30
scope: [gfx, text, build-system, rust, distribution]
amends: []
superseded_by: null
negative_knowledge: true
---

# 0236. Exact SDK version identity across C and Rust

- Status: Draft
- Date: 2026-12-30
- Decider: Pending
- Decision record: Pending

## Context and problem statement

The [distribution split](0235-optics-and-portico.md) changed the installed
umbrella, package graph and exported surface. Both the earlier v0.0.137
tag and a checkout after the split advertised 0.0.137. A Git revision
selects Rust sources, but a native probe can still find an older installed
SDK with that version. A minimum-version runtime predicate also accepts
earlier descriptors despite the [pre-1.0 ABI policy](../reference/api.md#descriptor-abi-policy).

## Decision

Give an incompatible SDK a fresh distribution version before downstream
integration. The split continues the pre-1.0 patch sequence at 0.0.138,
immediately after the last combined release. The patch increment does
not imply ABI compatibility. Meson owns the distribution version,
including the shared library name and pkg-config packages. Each public
header carries its component version so separately installed headers can
be compared. Cargo workspace members inherit a single package version
and require exact versions of sibling crates.

Use the same equality predicate for each C and Rust `version_check`.
Pass the three header components to check the loaded library. Use the
packed version to order releases and query capabilities separately.
Keep shader layout compatibility governed by the shader ABI.

Optics remains buildable in isolation. Its consumers own the choice of
source revision for a particular integration. An exact package version
cannot establish the provenance of an untagged local rebuild.

## Alternatives and evidence

- A moving branch or a shared version number across independent projects
  cannot identify the native SDK used by a downstream build.
- Generating public headers during setup would complicate direct source
  includes, bindgen and cross builds. The [workspace check](../../tests/project/test_workspace.py)
  and [compiled assertions](../../tests/optics/test_version_lockstep.c)
  compare the separate declarations to the configured project.
- Keeping the minimum-version predicate would require a second runtime
  compatibility API. The packed integer already expresses ordering.
  Moving past 0.0.x also exposed a Rust test decoding the integer as a
  Vulkan API version. The [binding test](../../crates/optics-gfx/tests/error_info.rs)
  now compares the C result directly with the Cargo version components.

## Consequences

Applications using the old predicate as a lower bound must migrate.
Rebuild all clients on upgrade. Check both linkage modes and qualify
the source archive on the exact release commit. Publish a single source
revision for a given distribution version.

## References

- [Independent graphics SDK](0235-optics-and-portico.md)
- [Release procedure](../dev/guides/release.md)
