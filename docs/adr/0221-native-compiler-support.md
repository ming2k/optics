---
id: ADR-0221
title: "Prefer Clang for development and verify GCC compatibility"
status: accepted
date: 2026-12-27
scope: [build-system, ci, gfx, text, window, ui, app]
amends: []
superseded_by: null
negative_knowledge: false
---

# 0221. Prefer Clang for development and verify GCC compatibility

- Status: Accepted
- Date: 2026-12-27
- Decider: Project maintainer
- Decision record: On 2026-12-27, during the 0.0.129 release review, the
  maintainer approved preferring Clang for development while retaining GCC
  compatibility checks.

## Context and problem statement

The five libraries share a C23 baseline. Distributors choose their own
compiler, while contributors need a reproducible way to investigate CI
failures. Clang already drives the Linux sanitizer and libFuzzer jobs.
The WASI SDK supplies its own Clang. Windows has a working MinGW-w64 GCC
build. A compiler change can expose implicit link dependencies, as the
threaded canvas and window tests did when linked with CLANG64.

## Decision

- Recommend Clang for native development. Keep GCC supported and run an
  independent optimized build with examples, the full Linux correctness
  suites and installed C23 and C++23 consumers on each change.
- Keep compiler and linker selection with the builder. Use the
  [Meson capability check](../../meson.build) for C23 and `#embed`.
  A tool-specific check such as the libFuzzer link probe applies only
  to the target that needs it.
- Exercise the supported compiler floors and a newer Clang. Use LLD for
  Clang in Linux CI and verify the configured compiler and linker before
  building. Keep versions and platform combinations in the workflows.
- Select the graphics backend by target platform as specified in
  [ADR-0212](0212-native-platform-gpu-backends-and-cross-native-shader-abi.md).
  Compiler choice conveys no CPU instruction set or GPU capability.
  Preserve the [platform evidence requirements](0202-platform-support-tiers-and-thin-backends.md).

## Alternatives and evidence

Removing GCC would lose independent diagnostics, optimized code generation
and coverage of downstream GCC builds. Running every compiler on every
target would duplicate sanitizer and platform work without a distinct
contract to verify. Concentrate the second compiler on optimized builds
and on platforms with different dependency environments, such as MSYS2
CLANG64 and UCRT64.

Selecting a linker implicitly made it possible for Linux jobs to install
LLD and still link with the system default. Inspecting Meson's configured
toolchains makes that failure visible.

## Consequences

Contributors use separate build directories per toolchain. Linux release
reports carry compiler and machine metadata. Comparing times from separate
runners cannot establish a compiler speedup. Apply the
[performance standard](../dev/standards/performance.md) for that decision.
Windows runtime and Metal hardware claims require native test results.

## References

- [Developer setup](../dev/guides/setup.md#configure)
- [Linux CI](../../.github/workflows/linux.yml)
- [Windows CI](../../.github/workflows/windows.yml)
- [macOS verification status](../dev/guides/testing.md#macos-verification-status)
