---
id: ADR-0220
title: "Distribute built-in shaders with Optics source releases"
status: accepted
date: 2026-12-27
scope: [gfx, build-system, crates, ci]
amends: [ADR-0210]
superseded_by: null
negative_knowledge: false
---

# 0220. Distribute built-in shaders with Optics source releases

- Status: Accepted
- Date: 2026-12-27
- Decider: Project maintainer
- Decision record: On 2026-12-27, during the 0.0.129 release review, the
  maintainer approved the amendment to ADR-0210 allowing built-in shaders
  in source releases.

## Context and problem statement

Cargo can build the native libraries from a Git checkout. On Linux even
a consumer that supplies its own SPIR-V needs Slang to build the Canvas
and effects. That cost recurs in every isolated build environment.
The graphics backend owns those shader programs and their ABI. The
application owns its own shader sources and compiler choices.

## Decision

Amend [ADR-0210, decision 5](0210-retire-optics-sc-and-pure-spirv-shader-boundary.md#decision)
to allow compiling built-ins when preparing the source release. Keep
[the platform targets](0212-native-platform-gpu-backends-and-cross-native-shader-abi.md)
and [WebGPU delivery](0215-wasi-canvas-and-webgpu.md) unchanged.

- Maintain one set of [recipes](../../libs/gfx/shaders.py) in gfx. Keep
  generated payloads out of Git. Build the release from staged sources
  with a pinned toolchain. Include the original sources for downstream
  rebuilds. The CPU WASI profile needs no shader inputs.
- Select the origin by explicit build option or archive contents. Reject
  incomplete or stale bundles. Never choose by compiler availability,
  download tools during configuration, or compile Slang at runtime.
- Share the source tree between Meson and Cargo path consumers. Keep
  installed library selection and Git development available. A Cargo Git
  tag resolves to a checkout and cannot select a release attachment.
- Validate the archive with the [consumer gate](../../tools/ci/check-shader-archive.sh).
  Verify the published archive digest independently. The internal manifest
  detects accidental mismatches and provides no publisher authentication.

## Alternatives and evidence

A source-only checkout keeps edits simple but makes the release toolchain
a prerequisite for every build. Committing generated binaries would also
help Git consumers at the cost of opaque changes and stale merge results.
Automatic tool downloads conflict with offline builds. Rewriting shaders
in another language still needs a compiler and would reopen portability
work. A separate CPU-only Linux backend would leave GPU applications
unchanged.

Installed libraries already cover system packaging. Native SDKs would add
CPU, linker and platform ABI matrices. A separate bundled Rust crate would
duplicate native sources and still face the [publication gate](../explanation/rust-bindings.md#publication-gate).
The archive preserves consumer control of C compilation and link mode
without introducing either distribution channel.

## Consequences

Release preparation now requires DXC as well as Slang and SPIRV-Tools.
MSL and WGSL remain source consumed by platform compilers. Generating
all targets on Linux cannot establish native platform behavior. Keep the
platform and hardware checks. Developers requesting shader debug info
must select source mode. Examples and tests can build additional shaders.

## References

- [Release procedure](../dev/guides/release.md#create-the-source-artifact)
- [Build options](../dev/guides/setup.md)
