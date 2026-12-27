---
id: ADR-0222
title: "Verify and promote one source release archive"
status: draft
date: 2026-12-27
scope: [build-system, ci, crates]
amends: []
superseded_by: null
negative_knowledge: false
---

# 0222. Verify and promote one source release archive

- Status: Draft
- Date: 2026-12-27
- Decider: Pending
- Decision record: Pending maintainer review

## Context and problem statement

[ADR-0220](0220-built-in-shader-distribution.md) defines the contents of a
source release. A successful checkout build and a separately assembled
upload leave the identity of the delivered file to the operator. A Cargo
example inside the workspace also cannot demonstrate how an application
resolves paths from outside it.

## Decision

Keep the distribution model in ADR-0220. The maintainer qualifies a commit,
creates its version tag and owns the decision to publish. A Linux build job
with read access checks the tag against the Meson, C and Cargo versions,
assembles the candidate and compares it with a second clean assembly.
Normalize archive metadata using the commit time. Compare all shader files
and the complete compressed bytes. Only the first candidate proceeds.

Exercise source mode with the bundle present. Test installed C and C++
consumers and a separate Cargo application without network access or Slang.
Pass the candidate and its SHA-256 file to a separate job with release write
access. Check the digest against the build job output and resolve the tag
again before creating a draft. The writer runs no project build scripts.
The maintainer checks the draft assets and release evidence before publication.

## Alternatives and evidence

- Manual rebuilding requires another comparison after the last verification.
  Reusing the checked file removes that handoff.
- Automatic publication cannot assess the hardware and compositor results
  required by the [release procedure](../dev/guides/release.md).
- Committing shaders adds a second update obligation to source changes.
  The [consumer checks](../../tools/ci/check-shader-archive.sh) exercise
  the same unpacked tree for native libraries and Cargo.
- A separate Rust distribution would still need to meet the
  [publication gate](../explanation/rust-bindings.md#publication-gate).

## Consequences

Two assemblies cost additional Linux CI time. The
[comparison](../../tools/ci/build-shader-archive.sh) establishes repeatability
within one runner environment. Independent builders may differ in tool
versions, including tar and xz. The checksum identifies the bytes. Publisher
authentication still relies on trusted repository access and tag control.
Independent signing would require a key or identity policy and a downstream
verification procedure. Native platform checks remain necessary.
