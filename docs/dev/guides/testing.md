# Testing

## Scope

Each C library registers its tests in `libs/<module>/tests/meson.build`.
The root build enables those registrations with `-Dtests=true`.
The Rust crates live at repository-root `crates/` under the root Cargo
workspace (ADR-0159, ADR-0163, ADR-0169). The Vulkan custom effect example
runs offscreen. See [Build and Run from Source](../../how-to/build-and-run.md).

The test system is a three-layer pyramid with orthogonal quality lanes
([ADR-0162](../../adr/0162-layered-test-architecture-one-harness-three-layers-public-api-e2e.md)).
Each runtime test belongs to one layer. Built-in SPIR-V validation belongs
to both `tooling` and `lint`. Meson runs it once when both suites are selected.

For a development checkout, configure once and let Meson build the tests
and their dependencies on each run.

```sh
meson setup build -Dtests=true
meson test -C build
```

```text
                     ┌─────────────────────┐
                     │        e2e          │  public API → pixels
                     │  headless CPU-only  │  smallest, broadest
                     └──────────┬──────────┘
                ┌───────────────┴────────────────┐
                │          integration           │  Vulkan / fonts / GPU stack
                │  real boundaries & readback    │  environment-bound
                └───────────────┬────────────────┘
       ┌────────────────────────┴────────────────────────┐
       │                     unit                        │  one library, CPU-only
       │   deterministic, fast, zero external deps       │  widest base
       └─────────────────────────────────────────────────┘

       orthogonal lanes: tooling · bench · fuzz · lint
```

## Layer Contract

Choose the directory by the contract under test. Use the Meson `suite`
argument to describe how a case exercises that contract. Moving a test
from CPU replay to GPU readback changes the suite and its dependencies.
The feature still owns the test.

| Layer | Scope | Boundary | Command |
|-------|-------|----------|---------|
| `unit` | One focused contract, including private helpers | Deterministic CPU, no device, compositor, network or subprocess | `meson test -C build --suite unit` |
| `integration` | A real subsystem or environment boundary | GPU, font backend, library seam, filesystem or process | `meson test -C build --suite integration` |
| `e2e` | Application scenario from public input to observable output | Public headers and dependencies only, headless CPU, no private sources | `meson test -C build --suite e2e` |

Benchmarks, fuzz inputs, source checks and build-time validators have separate
suites (`bench`, `fuzz`, `lint` and `tooling`).

`tooling` covers build-time validation and helper checks: the `spirv_val_*`
entries run `spirv-val --target-env vulkan1.3` over every compiled internal and
test `.spv` artifact (ADR-0210). They need `spirv-val` on the build machine
and no Vulkan device, which is why they are neither `unit` (a library contract)
nor `integration` (a runtime boundary).

### Unit

A unit test proves one library's contract without an external boundary. It is
deterministic, CPU-only, and must stay green on a host with no Vulkan ICD and no
display server. A test may link a private implementation object directly.
The library's public ABI stays unchanged.

### Integration

An integration test crosses a real boundary: a Vulkan device, the font stack,
two libraries meeting at a public seam, or a filesystem/process boundary. It may
skip when the environment cannot supply that boundary. A skip is Meson exit code
77, reported by `OT_SKIP` / `OT_SKIP_IF`, never a silent `return 0`.
Set `OPTICS_TEST_REQUIRE_ALL=1` for a run where every selected C test
must execute. The harness reports a failure with the original skip reason.

[`canvas_consistency`](../../../libs/gfx/tests/canvas/test_canvas_consistency.c)
compares native GPU pixels with CPU references. An exhaustive C switch
requires a probe for each canvas pipeline. Solid, gradient, SDF, vector and
glyph probes cover low-alpha straight sRGB draws under
[ADR-0211](../../adr/0211-straight-srgb-color-contract-and-linear-premultiplication.md).
The image probe compares a known premultiplied texture with its equivalent
solid color. The output probe checks the sRGB encoding of half-intensity
linear white. The CPU probes run before the test checks GPU availability.
Low-alpha transition monotonicity (preventing quantization flicker at
$A \in [1, 12]$) is additionally gated end-to-end on both CPU (`canvas_cpu`)
and GPU (`canvas_render`). See [Cross-platform](../cross-platform.md).

When the integration suite runs on a software Vulkan ICD (Lavapipe), set
`OPTICS_GFX_ALLOW_SOFTWARE_DEVICE=1`. The `device_hardware` Phase B0 gate otherwise
fails by design on llvmpipe; with the variable set it still reports the detected
device and asserts the compute prerequisites.

On Linux, `text_soak_latin` exercises glyph eviction using sizes and
subpixel positions. `text_soak` separately checks 9,000 distinct CJK
characters and reports a skip if the loaded fonts lack that coverage.
Install Noto CJK on qualification runners and set `OPTICS_TEST_REQUIRE_CJK=1`
to fail on missing shaping support or insufficient CJK coverage.

### End-to-end

Test a complete scenario through the public API. Use installed-facing
headers and link the public library dependencies. Keep private sources out
of these tests.

| Owner | Scenario | Observable result |
|-------|----------|-------------------|
| gfx | `canvas_damage_replay` | Deterministic CPU replay and unchanged pixels outside the damage region |
| text | `text_paragraph_cache` | Repeated paragraph layout reuses cached work |

List the scenarios in your configuration with `meson test -C build --suite e2e --list`.
The `version_lockstep` tests separately exercise the umbrella and each
enabled library in the configured link modes.

## One Harness, One Fixture Layer

C tests share the assertions and reporting in `tests/support/optics_test.h`.
The standalone C++ consumer checks the public headers and links only
against Optics. Python checks use their own test facilities.

```c
#include "optics_test.h"

int main(void) {
    OT_EXPECT(1 + 1 == 2);
    OT_EXPECT_NEAR(0.1f + 0.2f, 0.3f, 1e-6);
    OT_EXPECT_STR_EQ("a", "a");
    return OT_REPORT();
}
```

| Macro | Meaning |
|-------|---------|
| `OT_EXPECT(cond)` | Count one check; on failure print `file:line` and continue |
| `OT_EXPECT_NEAR(a, b, eps)` | Numeric tolerance; NaN always fails |
| `OT_EXPECT_STR_EQ(a, b)` | Null-safe string equality |
| `OT_EXPECT_MEM_EQ(a, b, n)` | Byte equality with the first differing offset |
| `OT_REQUIRE(cond)` | Fatal precondition; report and end the test process |
| `OT_SKIP(reason)` | Meson skip (exit 77) |
| `OT_SKIP_IF(cond, reason)` | Conditional skip |
| `OT_REPORT()` | Print the summary and return the process exit code |

Diagnostics go to `stderr`. The harness never writes `stdout`; `stdout` belongs
to the program under test and to benchmarks.

Vulkan fixtures live in `tests/support/gfx_test.h`, separately from assertions:

```c
optics_gfx_device *d = optics_gfx_test_make_headless_device();
if (!d)
    OT_SKIP("no Vulkan device");
```

The split is intentional: a CPU-only unit test links `optics_test` alone, while
`gfx_test` owns ICD pinning, validation policy and memory-type selection.
The Vulkan backend checks layer availability. Set
`OPTICS_TEST_REQUIRE_VALIDATION=1` to request explicit validation across
shared GPU fixtures and fail on validation errors. Dedicated diagnostic
tests also check warnings. If the Khronos layer is installed in a local
Vulkan SDK, set `VK_LAYER_PATH` to its `share/vulkan/explicit_layer.d`
directory. To reproduce Linux CI's synchronization checks from the repository
root, run

```bash
OPTICS_TEST_REQUIRE_GPU=1 OPTICS_TEST_REQUIRE_VALIDATION=1 \
  VK_LAYER_SETTINGS_PATH="$PWD/tools/config/vk_layer_settings.txt" \
  meson test -C build --suite integration --print-errorlogs
```

## Topology and Registration

The [root build](../../../meson.build) finishes the enabled libraries,
loads the shared fixtures, then enters each library's tests. The
[repository tests](../../../tests/meson.build) consume the complete graph.

| Location | Responsibility |
|----------|----------------|
| `libs/<module>/tests/` | Contracts owned by one library, its private helpers, local fixtures and test assets |
| `tests/optics/` | Umbrella header, C++ compatibility and runtime version contracts |
| `tests/project/` | Repository, installation, packaging and release checks |
| `tests/support/` | Shared assertions, fixtures and standalone fuzz driver |

Keep a small suite flat. Group related cases by feature when it grows.
For example, [canvas](../../../libs/gfx/tests/canvas/meson.build) registers
CPU unit cases, public replay and GPU readback together. Add a CPU case
as `libs/gfx/tests/canvas/test_example.c` and put `'example'` in the first
list. Run `meson test -C build example`. Use a distinct name and an explicit
target for extra dependencies, timeouts or serial execution. Use Meson's
`extract_objects()` to reuse hidden code, as in `canvas_flatten`. Compile
the source separately when it needs test-specific instrumentation.

The workflow lint job runs [release fixtures](../../../tests/project/test_release.py)
independently. Run `python3 -B tests/project/test_release.py` on Linux
with Bash, jq and PyYAML installed.

The `lint` suite checks the source tree and configured build.

| Check | Scope |
|------|----------------|
| `version_lockstep_tree` | Meson, the umbrella header, every library header, and the Cargo workspace name one version. |
| `library_purity` | Checks include boundaries in each library and its tests, retired libraries and branded materials. Checks stdout and direct libc allocation in text production sources. |
| `header_install_plan` | Compares the configured Meson header plan with public source paths and installation destinations, including backend and text options. Checks installed library sources for test files. |
| `library_purity_selftest` | The branded-material matchers still reject every spelling the rule claims to forbid, and still accept prose and unrelated identifiers (ADR-0183). |
| `spirv_val_*`, `shader_native` | [Validate the built-in shaders](#cross-platform-verification) for the Meson host (ADR-0212). |
| `gpu_object_ledger` | Restricts tracked Vulkan APIs to their factories and destructors, checks ledger names and checks temporary shader module pairs. |
| `leak_coverage` | Checks public constructors against registered lifecycle tests and verifies compiled observer attribution. |
| [`adrs`](#documentation-checks) | ADR identifiers, statuses, amendments and direct successors agree with the generated index. |
| [`doc_links`](#documentation-checks) | Local Markdown destinations resolve, project entry points remain linked and public sections respect the contributor boundary. |
| `symbol_reference` | `docs/reference/symbols.md` matches the exported public headers. |

### Leak coverage

The configured header installation plan defines the public API under test.
Exercise each public `optics_*_create` and its matching release, destroy
or free function in the same test source. Require successful creation and
check the drain point. For example, the
[resource test](../../../libs/gfx/tests/core/test_resource_leak.c)
checks live Vulkan handles before release and after the GPU finishes.
[Paths](../../../libs/gfx/tests/canvas/test_canvas_path.c) borrow arena storage,
so their drain point is `optics_gfx_arena_reset`.

Extend an existing lifecycle test when it owns the resource. For a new
executable, add `lifecycle_tests += exe` next to its Meson `test()` call.
If a backend omits the executable for an installed API, add its source to
`lifecycle_unbuilt` in the disabled arm, as in
[the gfx build](../../../libs/gfx/tests/meson.build).

Meson builds these dependencies even for a focused lint run. The checker
requires direct execution in `unit`, `integration` or `e2e` and reads the
Ninja compilation database. It uses
`nm` to look for both symbols in a single test object and to compare each
`observe.c` object with `observe_attribution`. Omitted tests receive only a
source inventory check. Neither source text nor object references establish
that the calls ran. Run the actual test alongside the inventory check.

```sh
meson test -C build leak_coverage canvas_damage_replay
```

On Vulkan builds, run `meson test -C build resource_leak` to check GPU
handle lifetimes as well.

The [Linux workflow](../../../.github/workflows/linux.yml) checks both attribution
settings. The reduced Release build uses `-Dtext=false -Ddefault_library=static`
with attribution enabled. It runs all available headless suites including
`canvas_damage_replay` and GPU integration on Lavapipe.

## Running Tests

Run the layers explicitly:

```bash
meson test -C build --suite unit           # CPU-only, no ICD required
meson test -C build --suite integration    # Vulkan/font/environment seams
meson test -C build --suite e2e            # public API -> observable output
meson test -C build --suite lint           # tree-level checks
meson test -C build --suite tooling        # SPIR-V validation and tooling selftests
meson test -C build --suite bench -v       # benchmarks only
```

Run the default correctness suites with `meson test -C build`. Select one test
with `meson test -C build -v canvas_cpu`. Benchmarks and fuzz harnesses
require explicit suite selection. Logs go to `build/meson-logs/testlog.txt`.

The Linux [build and test matrix](../../../.github/workflows/linux.yml) runs
Clang 19 with LLD on native x86_64 and ARM64 in release and ASan + UBSan
configurations. Clang 22 with LLD and GCC 15 also run the full release
checks on x86_64. Each job verifies Meson's C and C++ compiler selection.
The two Ubuntu 26.04 jobs also compile and run C23 and C++23 programs
against the installed libraries with the other compiler.
See [setup](setup.md#configure) to create separate local build trees.

Both architectures use the same Vulkan backend. To reproduce the software rendering
checks on either architecture, install Mesa's Lavapipe driver and run

```bash
VK_LOADER_DRIVERS_SELECT='lvp_icd.*' \
  OPTICS_GFX_ALLOW_SOFTWARE_DEVICE=1 OPTICS_TEST_REQUIRE_GPU=1 \
  OPTICS_TEST_REQUIRE_LAVAPIPE=1 \
  meson test -C build --suite integration -j 1 --print-errorlogs
```

The Vulkan loader selects Lavapipe by manifest name, including
`lvp_icd.json` and architecture-specific names such as `lvp_icd.aarch64.json`.
`OPTICS_TEST_REQUIRE_GPU=1` makes a missing device fail the run.
`OPTICS_TEST_REQUIRE_LAVAPIPE=1` makes `device_hardware` verify the CPU
device type and Lavapipe driver ID. For a physical GPU, follow the
[Linux hardware checks](release.md#linux-vulkan-hardware).

The Linux `dmabuf_unwind` unit test compiles `libs/gfx/src/vulkan/dmabuf.c`
against mock Vulkan/internal stubs to exercise Lavapipe disjoint rejection
before Vulkan allocation, `dup()`-FD single-allocation identity, second-plane
allocation/property failures, pre-submit view/bindless/colour failures, and
acquire-submit failures (`DEVICE_LOST`, `TIMEOUT`, `BACKEND_FAILURE`), asserting
exact-once teardown, zero leaked descriptors, and caller FD preservation.
It checks both plane view formats and the acquire semaphore and stage passed
to submission, independent of producer timing. The independent-image
cases check NV12 and P010 with different row pitches, nonzero chroma
offsets, rejection of odd extents, missing capabilities, an unknown modifier, auxiliary
planes, and failures through the second image and queue submission.

The Linux `dmabuf_ycbcr` integration test honors `OPTICS_TEST_REQUIRE_LAVAPIPE=1`
(verifying `VK_DRIVER_ID_MESA_LLVMPIPE` and exercising the Lavapipe disjoint
rejection guard even when `/dev/udmabuf` is absent). When `/dev/udmabuf` is
accessible and linear import is supported, it also verifies same-FD and `dup()`-FD NV12 pixel decode, a real
producer `SYNC_FD` acquire fence, and padded disjoint buffers so an early size
failure cannot mask a plane-binding regression on Lavapipe. The
[production DMA-BUF gate](release.md#linux-dma-buf-zero-copy-gate) uses a real
producer and requires successful import on the specified DRM device.

### Windows D3D12 frame submission

On Windows x64, use MSYS2 CLANG64 or UCRT64. On Windows ARM64, use native
MSYS2 CLANGARM64. Run the same
installed-package and WARP checks as [CI](../../../.github/workflows/windows.yml).
Each software device can use the full CPU pool, so run one process at a time.

```sh
bash tools/ci/check-installed-prefix.sh build
OPTICS_GFX_D3D12_WARP=1 OPTICS_TEST_REQUIRE_GPU=1 OPTICS_TEST_REQUIRE_CONFORMS=1 \
  meson test -C build -j 1 --print-errorlogs --suite integration
meson test -C build -j 1 --print-errorlogs d3d12_removal d3d12_swapchain d3d12_swapchain_auto
```

For a first-frame abort, reproduce on the failing architecture using the
same optimized build. With a configured Windows test build, run the
following from the repository root. Each case runs in a separate process
so a native abort in one leaves results for the others.

```sh
OPTICS_GFX_D3D12_WARP=1 OPTICS_TEST_REQUIRE_GPU=1 OPTICS_TEST_REQUIRE_ALL=1 \
  meson test -C build -j 1 --print-errorlogs d3d12_storage \
    offscreen_clear offscreen_image offscreen_rounded quad_ownership
```

Read `build/meson-logs/testlog.txt` and compare the outcomes. The
[offscreen cases](../../../libs/gfx/tests/canvas/test_offscreen_composite.c)
each check four 640 × 480 frames through submit, present and pixel readback.

| First failing case after earlier cases pass | Next check |
| --- | --- |
| `d3d12_storage` | Verify the adapter, device creation and a small independent DXIL dispatch. |
| `offscreen_clear` | Inspect the frame stream, compiled compositor and submission path. A clear still loads the full shader. |
| `offscreen_image` | Compare texture upload, addressing, sampling and the two color regions. |
| `offscreen_rounded` | Compare clip coverage at the moving top corners against the unclipped image. |
| `quad_ownership` | Check edge inclusion, UVs and half-alpha blending under reflection, rotation and fractional shear. |

If all five pass, compare the swapchain tests and the smallest failing
host scene. Record the commit, target architecture, compiler versions,
loaded WARP path and version, executable and DXIL hashes, exit code and
last completed operation. Keep the original frame fixed when changing
the shader. Hold the binaries fixed when comparing runtimes. For shader
edits use [source mode](setup.md#configure) and rebuild the embedding
library. Confirm the fix with the full integration suite on system WARP.
See the [ARM64 first-frame review](../postmortems/2027-01-02-arm64-warp-first-frame.md)
for an example of these controls.

Meson forces WARP for `d3d12_removal` and `d3d12_swapchain`.
The same swapchain executable runs under the hardware-first policy in
`d3d12_swapchain_auto`. Run it on a Windows guest without a compatible GPU
to exercise the fallback. The removal test uses a
disposable device inside the test process and checks idle waits, resize,
surface dimensions and allocation after removal. The swapchain test uses
a hidden HWND. It checks offscreen format selection, frame abandonment,
presentation, resize, pixel
readback across different row pitches and ownership of the window.
Readback covers the attachment. Verify physical output separately.

For hardware qualification, unset `OPTICS_GFX_D3D12_WARP` and run the
swapchain executable directly with the built DLLs on `PATH`.

```sh
unset OPTICS_GFX_D3D12_WARP
build/libs/gfx/tests/test_d3d12_swapchain.exe
```

To require the debug layer on a machine with Graphics Tools installed,
set `OPTICS_TEST_REQUIRE_VALIDATION=1`. Keep removal testing on WARP.

See [macOS verification](#macos-verification-status) for CI status and
local Metal hardware checks.

### Documentation checks

Run the tree checks and their isolated regression tests together.

```sh
meson test -C build adrs adrs_selftest doc_links doc_links_selftest --print-errorlogs
```

For a checkout without a build, use the [standalone checks](../standards/documentation.md#decision-records).

### Cross-platform verification

Platform-neutral policy, shader portability, and API boundaries are verified
directly on Linux via `meson test -C build`:

- **Native shaders** follow Meson's host system, including in cross builds.
  Vulkan builds validate the embedded SPIR-V artifacts with `spirv_val_*`.
  Both `lint` and `tooling` select the built-in shader tests. Running both
  suites together validates each artifact once. When using a precompiled
  bundle, `shader_native` also compiles and validates the original sources.
  On Windows and macOS, `shader_native` checks DXIL SM 6.6 and Metal MSL
  respectively. Run `python3 libs/gfx/shaders.py check --target all`
  for all three or select `--target spirv`, `--target dxil` or `--target metal`.
- **Library boundaries** are checked by `library_purity`. Graphics API
  headers belong to gfx. Text may consume its portable public API.
  Both libraries must remain independent of Portico.

#### Android verification

Set `ANDROID_HOME` and install NDK r29. The cross file defaults to an
arm64-v8a graphics build for API 33. Enable text explicitly for the second
configuration. Use a fresh directory for each configuration when testing
installed artifacts.

```sh
python3 -B tools/android/cross.py > /tmp/optics-android.ini
meson setup build-android/sdk --cross-file /tmp/optics-android.ini -Dtests=true -Dtext=true
meson compile -C build-android/sdk
python3 -B tests/project/test_install_plan.py build-android/sdk
```

An SDK build verifies compilation, linking and test registration. With a
dedicated device selected by ADB, run the native tests separately.

```sh
meson test -C build-android/sdk --suite android --print-errorlogs
```

The runner stages the executable and its libraries on the device. A failed
or skipped executable fails the suite. Android application lifecycle and
APK checks run in the Portico project.

#### macOS verification status

[macOS](../../../.github/workflows/ci-macos.yml) runs only by manual
dispatch. Obtain the repository owner's explicit permission for each run
as required by `AGENTS.md`, then select the revision and confirm
`owner_approved` (off by default). Retries require a new dispatch.
Pushes, pull requests and tags never schedule a macOS runner.

The macOS 26 arm64 job builds with LLVM, checks Metal linkage and runs
the headless suites, including shader translation. Record the revision
and workflow run when reporting a result.

Native GPU results require a macOS 26+ host with a Metal 4 device and
the matching SDK. Record the host, GPU, SDK and test logs with the result.
The [platform matrix](../cross-platform.md#support-tiers) tracks CI coverage.

### Browser rendering

[Verify both installed WASI SDKs](profile-wasi-canvas.md#verify-the-installed-sdks)
before comparing frame times on hardware.

### Regional canvas and image repair

Run `meson test -C build damage_history` on any desktop backend. On Vulkan
builds, add `frame_damage` and `partial_paint` to the same command to cover
history expiry, the exact region limit, per-image pixel unions and preserved
contents. The three-image replay covers repeated border strips, alternating
patches, overlapping motion and full invalidation. It compares the union of
missed deltas including the current one against the acquired image's scope.

Run the Vulkan benchmark `build/libs/gfx/tests/bench/bench_damage` with
and without `--reverse` in alternating trials. Keep other builds idle.
The 1920 × 1080 offscreen
canvas always covers 262,144 pixels. Compare near and far for spacing at
four patches, then far and many for fragmentation at fixed bounds. Zero
image draws retains clear and output encoding. One adds a cached image.
The count is logical, before Vulkan scissor replay. Each block warms up for
12 frames and averages 80 CPU recording intervals and the available GPU
timestamps. Missing timestamps remain unavailable. Keep timing out of
correctness assertions.

### Compare performance baselines

Configure a release build and use the same hardware, drivers, build settings
and inputs for both revisions. Keep other GPU workloads idle. Capture raw
benchmark output for each run.

```sh
meson setup build-perf -Dtests=true --buildtype=release
meson test -C build-perf --suite bench --logbase baseline -j 1 -v
```

Compare `build-perf/meson-logs/baseline.txt` with the candidate run using
`--logbase candidate`. Inspect CPU and GPU intervals separately. A skipped
benchmark provides no timing evidence.

## Interpret Failures

| Symptom | Inspect first |
|---------|---------------|
| `gfx` unit failure | The matching file in `libs/gfx/tests/` and its source module. |
| Vulkan test skips | Vulkan 1.3 device discovery, ICD selection, and required extensions. |
| Vulkan validation error | The integration test's frame/resource lifetime and `libs/gfx/src/`. |
| Text test skips | Check the font backend, available fonts and configured script coverage. |
| CPU replay mismatch | Compare the first differing pixel and the draw or damage region that touched it. |

## Sanitizers

Use a separate build tree so sanitizer flags do not contaminate the normal
build:

```bash
meson setup build-asan -Dtests=true \
  -Db_sanitize=address,undefined -Db_lundef=false
meson compile -C build-asan
meson test -C build-asan
```

Standalone leak inspection (`-Db_sanitize=leak`) and thread safety
(`-Db_sanitize=thread`) are also supported.

### Unified Sanitizer Test Setup

Whenever any sanitizer is configured, Meson automatically activates the default
`sanitizer` test setup across all test suites:

- **Suppression Binding (`LSAN_OPTIONS`)**: Loads
  `tools/config/lsan.supp`, suppressing upstream process-lifetime pattern caches
  (`fontconfig`). Vulkan ICD caches are pinned with `RTLD_NODELETE` in
  `tests/support/gfx_test.c`.
- **Failure Reporting**: ASan aborts on the first memory error and enables
  leak detection on Linux. Leak findings fail the suite. UBSan prints a
  stack trace and stops on the first finding.
- **Timeout Scaling**: Applies `timeout_multiplier: 4` to prevent false positive
  test timeouts caused by shadow memory and instrumentation overhead.

Running `meson test` inherits this environment natively without manual `export`
or CLI flags. External library noise is pre-filtered; always triage the first
stack frame in project code before modifying suppression rules.

## Rust Workspace

Configure and build the C stack first, then run Cargo from the repository root
workspace (`Cargo.toml`, ADR-0163):

```bash
export OPTICS_BUILD_DIR="${OPTICS_BUILD_DIR:-$PWD/build}"
meson compile -C "$OPTICS_BUILD_DIR"
cargo fmt --all -- --check
cargo clippy --workspace --all-targets --locked -- -D warnings
RUSTDOCFLAGS="-D warnings" cargo doc --workspace --locked --no-deps
cargo test --workspace --locked
OPTICS_STATIC=1 cargo test --workspace --locked
cargo +1.85.0 check --workspace --all-targets --locked
```

The last command checks the minimum supported Rust version. Install it
with `rustup toolchain install 1.85.0 --profile minimal` if needed.

Use `-Ddefault_library=both` (the default) for this sequence. Cargo reads
the selected build's `meson-uninstalled/*.pc` files. Compile first so both
link modes see the current native code. Rust tests are a separate Cargo layer; they are not registered in the
C Meson taxonomy.

## Add a Test

1. Identify the contract owner using the [registration table](#topology-and-registration).
   Keep Canvas cases with gfx. A consumer checking the umbrella belongs in `tests/optics/`.
2. Select the [suite](#layer-contract) independently. Link the smallest
   public dependency that exercises the scenario. Reserve private source
   files for focused implementation checks.
3. Keep a fixture with its only consumer. Move it into `tests/support/`
   when multiple owners share it. For a repository check, exercise failure
   cases with isolated fixtures as in [the leak tests](../../../tests/project/test_leaks.py).

Register the case in the [owning Meson file](#topology-and-registration)
and run its suite. Run `meson test -C build` before submitting the change.

## Replay fuzz inputs

Configure a separate tree once and replay the committed inputs with Meson.

```sh
meson setup build-fuzz -Dtests=true -Dfuzz=true
meson test -C build-fuzz --suite fuzz --print-errorlogs
```

When the compiler can link libFuzzer, each `*_corpus` test passes its
directory to the engine with `-runs=0`. Otherwise the shared standalone
driver runs each seed separately. Reconfigure after adding or removing
seeds in standalone mode. The Linux GCC release job runs this standalone
replay. The [fuzz workflow](../../../.github/workflows/fuzz.yml)
requires the engine and runs time-limited exploration after replay.

## Golden References

`libs/gfx/tests/vulkan/test_compute_golden.c` renders a known pattern through
the compute pipeline and asserts the read-back pixels exactly. Golden checks
must be paired with driver-independent invariants so that a legitimate
driver difference is distinguishable from a regression. A change to a golden
expectation belongs in the same commit as the visual change that motivated it.

## Manual or Example Verification

On a Linux Vulkan build with examples enabled, run
`./build/examples/getting_started/custom_effect /tmp/out.ppm` and inspect
the resulting image. The [custom effect guide](../../how-to/write-a-custom-effect.md)
describes how to record the effect.

## See Also

- [Setup](setup.md)
- [Local development](local-dev.md)
- [Cross-platform verification](../cross-platform.md)
- [Release procedures](release.md)
