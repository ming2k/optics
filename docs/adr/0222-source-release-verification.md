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

Keep the distribution model in ADR-0220. A maintainer reviews hardware
evidence and the dated changelog entry before pushing a new annotated
`vMAJOR.MINOR.PATCH` tag. That push authorizes public release. Require the
admin or maintain role and successful Linux and Windows push workflows
on main for the exact tagged commit. A Linux build job
with read access checks the tag against the Meson, C and Cargo versions,
assembles the candidate and compares it with a second clean assembly.
Normalize archive metadata using the commit time. Compare all shader files
and the complete compressed bytes. Only the first candidate proceeds.

Include Cargo directory checksums for each staged workspace crate. A
consumer with a Git lockfile can point Cargo at the extracted `crates/`
directory and retain the original URL, tag and revision. Keep the workspace
manifest and native sources alongside the crates. Verify both path and Git
consumers with a frozen lockfile. The archive digest covers workspace files
outside the individual crates.

Exercise source mode with the bundle present. Test installed C and C++
consumers and a separate Cargo application without network access or Slang.
Pass the candidate, checksum and tagged changelog entry to a separate job
with release write access. The writer checks the build job digests and
tag identity. It runs no project scripts and refuses existing releases.
Upload to a private draft, download both assets by ID and check the bytes.
Recheck the tag and draft asset IDs before publishing that draft. Verify
the public downloads afterwards. A failure at that last step requires
investigation because the release is already visible.

## Alternatives and evidence

- Manual rebuilding requires another comparison after the last verification.
  Reusing the checked file removes that handoff.
- The initial [0.0.130 workflow](https://github.com/formastack/optics/actions/runs/52118865916)
  stopped at a draft. Reviewing the [release evidence](../dev/guides/release.md)
  before tagging keeps the human decision and eliminates a second approval.
  Check publication failures with the [workflow tests](../../tests/project/test_release.py).
- Committing shaders adds a second update obligation to source changes.
  The [consumer checks](../../tools/ci/check-shader-archive.sh) exercise
  the same unpacked tree for native libraries and Cargo.
- Copying crates into a separate vendor tree requires consumers to resolve
  inherited workspace fields and locate the matching native tree. The
  [directory source](../how-to/use-release-archive.md#keep-a-git-dependency-and-lockfile)
  preserves the original layout.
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
