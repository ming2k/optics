---
id: ADR-0223
title: "Module-owned tests and resource lifetimes"
status: draft
date: 2026-12-27
scope: [tests, build-system, tools, gfx, text, window, ui, app, crates, ci]
amends: [ADR-0126, ADR-0130, ADR-0145, ADR-0162, ADR-0169, ADR-0171, ADR-0176, ADR-0177, ADR-0212]
superseded_by: null
negative_knowledge: false
---

# 0223. Module-owned tests and resource lifetimes

- Status: Draft
- Date: 2026-12-27
- Decider: Pending
- Decision record: Pending maintainer review

## Context and problem statement

The test tree mixed two questions. A headless UI scenario could live
under either `ui/` or `e2e/`. The GPU stack lived under `e2e/` but ran
in `integration`. One executable covered five independent performance
contracts and needed conditional compilation for reduced builds.
Developers had to know the test layer before they could find a feature's
coverage, even though Meson already records that layer.

A developer adding a resource had to register a test, describe its call
path in a second file and satisfy a Python approximation of C control
flow. The ICC case passed this check with invalid input. The successful
create and release were already in the [ICC unit test](../../libs/gfx/tests/color/test_icc.c).
Vulkan callers also had to remember a second operation to count each
successful creation. The build and the implementation can own these
responsibilities directly.

## Decision

This proposal accompanies an implementation for review.

1. Amend [ADR-0126, decisions 1, 2 and 4](0126-developer-tooling-domain-modularization-and-unified-optics-cli.md#architectural-decisions).
   Use Meson to build, select and execute C tests and repository checks.
   Keep generators, shared source analysis and library boundary checks
   in `tools/`. Group checks with their failure cases, as in the
   [documentation link tests](../../tests/project/test_doc_links.py).
   Cargo owns Rust tests. CI provisions external environments, selects
   Meson suites and verifies installed packages and release archives.
   Conformance and sustained workloads share the [private Sway runner](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/tools/ci/wayland.py).
   Each workload controls its display geometry, input and driver requirements.
2. Amend [ADR-0162, decisions 1, 3, 4 and 5](0162-layered-test-architecture-one-harness-three-layers-public-api-e2e.md#decision).
   Organize tests by the contract they exercise. Each library owns
   `libs/<module>/tests/` alongside `src/` and `include/`. Keep small
   groups flat. Use feature directories when needed. Reserve
   [optics](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/tests/optics/) for the umbrella and whole-stack
   contracts, [project](../../tests/project/) for repository checks and
   [support](../../tests/support/) for fixtures shared by multiple owners.

   The [root build](../../meson.build) enters test directories only
   after the enabled libraries exist and only with `-Dtests=true`.
   Declare test sources, dependencies, execution constraints and suites
   in the owner's Meson file. Use `unit`, `integration` and `e2e` as
   suite labels. An E2E scenario drives a public library or the umbrella
   through a complete headless CPU operation. Link only the public
   dependencies it uses. Private helpers stay in focused tests.
   A built-in SPIR-V artifact can serve both lint and tooling in one invocation.
   The shared fuzz driver and the libFuzzer runtime use one Meson suite
   for bounded seed replay. Only CI schedules exploratory campaigns.
3. Replace the inventory and exemption rules in
   [ADR-0130, decisions 1(a), 1(b) and 4](0130-leak-coverage-mechanical-gate.md#architectural-decisions).
   Derive public constructors from headers in the install plan. A module designates
   lifecycle tests by passing their targets to the check. Verify that
   Meson runs each executable and that one test object references both
   ends of each lifetime. For an arena path, require the reset that frees
   its storage. Configurations omitting a test supply its source for
   inventory only. Keep the compiled attribution check in decision 1(c).
4. For tracked pipeline, layout, command pool, fence, semaphore, query
   pool and swapchain handles, [typed Vulkan factories](../../libs/gfx/src/vulkan/objects.c)
   own the driver call, success accounting and publication. On failure
   the caller receives a null handle. The destructor accounts for actual
   destruction, including deferred work. The source check restricts raw
   entry points to their owners and checks the ledger vocabulary.
   [Runtime assertions](../../libs/gfx/tests/core/test_resource_leak.c)
   exercise creation, retirement, reporting and teardown.
5. Amend [ADR-0145, decisions 1 and 2](0145-wayland-listener-slot-contract.md#architectural-decisions).
   Keep the [event list](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/libs/window/protocol/listeners.toml) with
   the window protocols. Check listener slots on every host without
   reading system XML. On a Wayland build, the explicit
   `update-wayland-listeners` target reads the client protocol and
   the same extensions that Meson passes to the scanner. Review every
   change to the list, including events above the bound version.
6. Use an exhaustive switch in [canvas consistency](../../libs/gfx/tests/canvas/test_canvas_consistency.c)
   to draw and compare each pipeline. Adding a pipeline requires a
   probe. Use known input colors to check texture sampling and output
   conversion.
7. Change the checker named in [ADR-0169, decisions 1 and 3](0169-root-crates-layout-optics-namespace-and-shared-build.md#architectural-decisions),
   [ADR-0176, decision 1](0176-retire-rust-optics-facade-crate.md#architectural-decisions)
   and [ADR-0177, decisions 3 and 4](0177-absorb-motion-into-ui.md#decision).
   The [standalone motion test](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/libs/ui/tests/test_motion.c)
   belongs to UI and also checks the installed header without linking a library.
   Keep the crate layout and retirement rules in the
   [workspace test](../../tests/project/test_workspace.py). Check Cargo
   declarations against Meson's project version. The C compiler checks
   public version macros against that same version. Reuse the desktop C
   and C++ tests as consumers of the installed packages.
8. Update the command in [ADR-0212, decision 3](0212-native-platform-gpu-backends-and-cross-native-shader-abi.md#architectural-decisions).
   Meson selects the shader target. Run
   `python3 libs/gfx/shaders.py check --target all` for the full
   cross-platform check. Both paths use the build's shader recipes.
9. For [native rendering qualification](../dev/guides/testing.md#macos-verification-status),
   name the required tests in Meson and select the remaining integration
   tests with a wildcard. With `OPTICS_TEST_REQUIRE_ALL=1`, the shared
   C harness fails at the point where a test would otherwise skip.
   Ordinary development runs retain Meson's skip status.

10. Amend [ADR-0171, decision 2](0171-curated-examples-taxonomy-and-showcase-design-system.md#architectural-decisions).
    Use one [frame pacing probe](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/tools/probes/frame_pacing.c) with
    separate skip and static scenarios. Sample the same counters with
    the window clock and stop after eight seconds. Record callbacks
    measure host work. Presentation timing requires compositor evidence.

## Alternatives and evidence

- A central tree grouped by layer scatters each feature across several
  locations. A central tree grouped by module mirrors the library list
  and separates each library from its tests. A sibling test directory
  keeps [canvas unit tests, GPU readback and public replay](../../libs/gfx/tests/canvas/meson.build)
  together when their execution requirements differ.
- Embedding tests in production C files would require conditional
  compilation or another registration mechanism. The [gfx tests](../../libs/gfx/tests/meson.build)
  use Meson's `extract_objects()` for private code. This preserves the
  shipped ABI and prevents a local error stub from colliding with the
  real implementation in a static link. Compile a source separately
  when it needs different flags, as in the [rasterizer fuzzer](../../libs/gfx/tests/fuzz/meson.build).
- One combined performance executable made the first fatal failure
  suppress later checks. Independent targets let Meson select the
  available scenarios. The [benchmark](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/tests/optics/bench_suite.c)
  stays together because its report compares several libraries.
- Directory scans require a discovery step for newly added files.
  Linker-based discovery would require platform-specific registration
  and retention. A short local list makes incremental build inputs and
  test names explicit.
- A second command dispatcher or coverage registry duplicates Meson
  dependencies. Compiled references exclude comments and preprocessor
  branches removed by the compiler. They still cannot establish
  execution, pairing on the same object or successful cleanup.
  [Failure injection](../../libs/gfx/tests/vulkan/test_alloc_fault.c)
  exercises a driver writing a non-null handle on failure.
- Compiler warnings can detect a missing enum case. They cannot reliably
  detect skipped designated initializers in a Wayland listener table.
  Pinning the expected events also keeps the result independent of the
  host's protocol version. Meson already selects the shader target and
  the build's [shader driver](../../libs/gfx/shaders.py) owns the flags.
  One implementation can compile both embedded and validation artifacts.
- Combining CI driver setup across unrelated jobs risks applying a
  software driver override to installed-consumer checks. Keep the
  environment scoped to the tests that need it. Let the Vulkan loader
  select the Lavapipe manifest and verify the device type and driver ID
  in [the hardware test](../../libs/gfx/tests/vulkan/test_device_hardware.c).
- The Rust build and standalone C users share the [WASI SDK build](../../tools/wasm/build.sh).
  Meson owns compilation and installation. A single [external consumer](../../libs/gfx/tests/wasm/run.sh)
  checks the requested backend and compiles against the installed
  package before invoking Node or Chromium.

## Consequences

The [install check](../../tests/project/test_install_plan.py) inspects
installed library inputs as well as public headers. Library tests follow
their owner's header boundaries. Only production code implements the
shared library's stdout and presenter contracts. Cargo watches native
build inputs so a fixture change alone leaves a cached library fresh.
The [graphics replay](../../libs/gfx/tests/canvas/test_canvas_damage_replay.c)
and [window lifecycle](https://github.com/formastack/optics/blob/574a5c7b81741469616a08570c0f8fc5b3ff444b/libs/window/tests/test_window_headless_lifecycle.c)
still run without text, UI or app.

After configuration, `meson test -C build` builds and runs the default
selection. A focused lifecycle check also builds the test objects it
inspects. This costs compilation time and requires a Ninja compilation
database and an `nm` compatible with the configured toolchain. Disabled
features still need a full configuration for runtime evidence. Layer
selection is visible in Meson and subject to review. No separate check
proves the semantics of each suite label.

## References

- [Test registration and coverage](../dev/guides/testing.md#topology-and-registration)
- [Decision process](../governance.md#decisions)
