# Testing

## Scope

The root Meson build owns all C tests for the libraries under `libs/`.
The Rust crates live at repository-root `crates/` under the root Cargo
workspace (ADR-0159, ADR-0163, ADR-0169). Windowed examples remain
manual checks because they need a compositor and GPU surface; the run
procedure for them lives in [Build and Run from Source](../../how-to/build-and-run.md).

The test system is a three-layer pyramid with orthogonal quality lanes
([ADR-0162](../../adr/0162-layered-test-architecture-one-harness-three-layers-public-api-e2e.md)).
Every registered test declares one layer (`unit`, `integration`, `e2e`) or one
orthogonal lane (`tooling`, `conformance`, `bench`, `fuzz`, `lint`).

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

       orthogonal lanes: tooling · conformance · bench · fuzz · lint
```

## Layer Contract

| Layer | Location | May use | Must not use | Command |
|-------|----------|---------|--------------|---------|
| `unit` | `tests/<library>/unit/` and CPU-only files in `tests/<library>/` | One library, hidden implementation TU when a symbol is intentionally private, CPU canvas | Vulkan device, compositor, network, subprocess | `meson test -C build --suite unit` |
| `integration` | `tests/<library>/integration/` and cross-boundary files | Vulkan 1.3 device or Lavapipe, font stack, multi-library seam, filesystem/process boundary | Private production APIs that are not part of the seam under test | `meson test -C build --suite integration` |
| `e2e` | `tests/e2e/` | Public headers, `optics_dep`, CPU canvas | Any `libs/*/src` include, `internal.h`, compiled-in library source, compositor, GPU | `meson test -C build --suite e2e` |

`bench`, `fuzz`, `lint`, and `tooling` are not layers. A benchmark is not a unit
test with a timer; a fuzz harness is not an integration test with random input.
They are registered under their own suites and run in dedicated jobs.

`tooling` covers build-time validation and helper checks: the `spirv_val_*`
entries run `spirv-val --target-env vulkan1.3` over every compiled internal and
test `.spv` artifact (ADR-0210). They need `spirv-val` on the build machine
and no Vulkan device, which is why they are neither `unit` (a library contract)
nor `integration` (a runtime boundary).

### Unit

A unit test proves one library's contract without an external boundary. It is
deterministic, CPU-only, and must stay green on a host with no Vulkan ICD and no
display server. A test may compile a hidden implementation translation unit into
its own binary when the alternative is exporting an internal symbol solely for
testing; that is still a unit test because no external system is involved.

### Integration

An integration test crosses a real boundary: a Vulkan device, the font stack,
two libraries meeting at a public seam, or a filesystem/process boundary. It may
skip when the environment cannot supply that boundary. A skip is Meson exit code
77, reported by `OT_SKIP` / `OT_SKIP_IF`, never a silent `return 0`.

`canvas_consistency` remains the portability gate for the GPU canvas: it
compares the GPU backend against the CPU oracle pixel-by-pixel across both
opaque geometry and low-alpha straight sRGB draws on every parity-covered
pipeline (`solid`, `gradient`, `sdf`, `vector`, `glyph`, per [ADR-0211](../../adr/0211-straight-srgb-color-contract-and-linear-premultiplication.md))
and is expected to pass on every platform's native GPU backend (Vulkan 1.3+ on
Linux, D3D12 on Windows and Metal 4 on macOS). Low-alpha transition monotonicity (preventing quantization flicker at
$A \in [1, 12]$) is additionally gated end-to-end on both CPU (`test_canvas_cpu`)
and GPU (`test_canvas_render`). See [Cross-platform](../cross-platform.md).

When the integration suite runs on a software Vulkan ICD (Lavapipe), set
`OPTICS_GFX_ALLOW_SOFTWARE_DEVICE=1`. The `device_hardware` Phase B0 gate otherwise
fails by design on llvmpipe; with the variable set it still reports the detected
device and asserts the compute prerequisites.

### Window surface ownership

On a Wayland build with `wayland-server`, the protocol tests run against
private compositor connections. Verify the two surface roles and the
configured frame state together. The presenter test needs a Vulkan device.

```sh
python3 tools/check_library_purity.py --self-test
meson test -C build test_cursor wayland_cursor wayland_toplevel present_damage
sh tools/ci/run-conformance-sway.sh build
```

With no driver overrides the script uses Lavapipe and the Pixman
compositor renderer. For a hardware run, select the target Vulkan ICD
and a compositor renderer that can import its buffers. For example,
on an Intel host with this manifest and GLES2 support, run

```sh
WLR_RENDERER=gles2 VK_DRIVER_FILES=/usr/share/vulkan/icd.d/intel_icd.x86_64.json \
  sh tools/ci/run-conformance-sway.sh build
```

Check the device name in `build/meson-logs/testlog.txt`. If the device
starts but surface creation fails under Pixman, check the compositor's
DMA-BUF support. Headless runs leave physical display timing untested.

The Sway suite exercises both the default decoration policy and explicit
client ownership, including native input, frame capture and shutdown.
Its `wayland_configure_order` probe holds a frame in the presenter while
the event thread requests maximization or fullscreen. It checks the
Wayland trace for a new buffer on the first commit after the resize
acknowledgement. The private Sway configuration floats the probe so
fullscreen changes its size. The probe also fails on Vulkan validation
errors reported to either output stream.

On Linux, `text_soak_latin` exercises glyph eviction using sizes and
subpixel positions. `text_soak` separately checks 9,000 distinct CJK
characters and reports a skip if the loaded fonts lack that coverage.
Install Noto CJK on qualification runners and set `OPTICS_TEST_REQUIRE_CJK=1`
to fail on missing shaping support or insufficient CJK coverage.

### End-to-end

An E2E test uses the public API the way an application does and asserts an
observable result: pixels, an accessibility tree, a serialized byte stream, or a
process exit contract. It may include public sub-headers, but never
`libs/*/src`, `internal.h`, or a compiled-in library source. E2E is deliberately
the smallest layer: it catches composition failures that unit and integration
tests cannot see, and it is too coarse to diagnose a widget or a shader on its
own.

Current E2E scenarios:

| Test | Chain under assertion |
|------|-----------------------|
| `e2e_gfx_version` | Umbrella version → `gfx` runtime version, with no UI/canvas requirement |
| `e2e_public_api` | Umbrella version lockstep → UI frame → snapshot → CPU pixels |
| `e2e_interaction_session` | Pointer press/release → checkbox toggle → focused text input → accessibility walk → per-widget pixel diff |
| `e2e_motion_session` | Analytic spring + hysteresis → multi-frame UI snapshots → monotonic visual motion & reduced-motion byte-identical snap |
| `e2e_app_driver` | Full `optics_app_headless` lifecycle (`start`/`build`/`record`/`on_event`/`stop`) driven via semantic Playwright-style `ui_driver` (no OS window/compositor): role+name click, checkbox toggle, text commit, `a11y_activate`, shortcut interception, resize + HiDPI 2.0x, per-widget pixel diffs, `optics_app_quit()` |
| `e2e_perf_invariants` | Layer 1 CI hardware-independent performance invariants across `gfx` (deterministic replay + partial damage isolation), `ui` (steady-state zero-damage, single-leaf localized damage `< 10%`, 500-widget scaling), `window` (static host frame-skip), and `text` (paragraph cache hit rate) |
| `test_app_headless_gpu` (`integration`) | `optics_app_headless` with `.gpu = true` Vulkan offscreen surface + damage tracking + semantic clicks + GPU RGBA8 readback pixel diff |
| `e2e_gpu_stack` (`integration`) | Public-API-only full GPU stack: backdrop → Dual-Kawase blur → animated spring + HUD UI + registered vector icon → Vulkan readback |
| `shader_window_pixels` (`integration`) | The `shader_window` starter's own shader pair → headless frames → readback asserted for per-pixel variation and for `time`/`pointer` reaching the shader (ADR-0200) |

### Headless Semantic Automation (C23 & Rust)

Normal application automation does not require `sway`, a desktop display server, or `.ppm` screenshot files:

- **C23 (`<optics/window/headless.h>`, `<optics/app.h>`, `tests/support/ui_driver.h`)**: `optics_window_headless` and `optics_app_headless` run the production `optics_window_ui_host`, ADR-0107 pre-fold event seam, ADR-0127 host display-list recording, and ADR-0205 damage ledger over either a deterministic CPU canvas (`gpu = false`) or a real Vulkan offscreen surface (`gpu = true`) with direct RGBA8 pixel readback and live semantic accessibility queries (`optics_window_headless_a11y_*`). Tests use `ui_driver` to locate and drive widgets by `(role, name)` rather than brittle hardcoded pixel coordinates.
- **Rust (`optics_ui::Snapshot::accessibility_nodes`, `optics_app::HeadlessApp`)**: Rust applications and tests drive the exact same headless session via `HeadlessApp::builder(cfg, HeadlessConfig::cpu() | HeadlessConfig::gpu())` with `.find()`, `.click()`, `.type_into()`, `.activate()`, `.resize()`, `.set_scale()`, `.read_pixels()`, and `HeadlessApp::diff_rect()` (covered by `crates/optics-ui/tests/semantic_a11y.rs` and `crates/optics-app/tests/headless_e2e.rs`).
- **Compositor Conformance (`--suite conformance`)**: Reserved exclusively for real OS window / compositor protocol tests (`sway` + `wl_pointer` / Win32 `PostMessageW` + `OPTICS_WINDOW_CAPTURE`). Excluded from the default `meson test` setup and gated behind `OPTICS_TEST_REQUIRE_CONFORMS=1` on all platforms so local test runs remain silent and headless.

For the three-layer performance suite (`e2e_perf_invariants`, `bench_suite`, `bench_suite_selftest`, Schema v1 JSON export, and `OPTICS_PERF_BASELINE` regression gating), see [Performance Engineering & Cross-Machine Benchmarking Standard](../standards/performance.md).

## One Harness, One Fixture Layer

Every test includes `tests/support/optics_test.h`. There is no per-suite
assertion header, no `CHECK`/`EXPECT` alias, and no second counter
implementation.

```c
#include "optics_test.h"
#include "ui_test.h"   /* only when the headless ui frame protocol is used */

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
tests also check warnings. To reproduce Linux CI's synchronization checks
from the repository root, run

```bash
OPTICS_TEST_REQUIRE_GPU=1 OPTICS_TEST_REQUIRE_VALIDATION=1 \
  VK_LAYER_SETTINGS_PATH="$PWD/tools/config/vk_layer_settings.txt" \
  meson test -C build --suite integration --print-errorlogs
```

## Topology and Registration

`tests/meson.build` is the single test orchestrator:

```text
tests/
├── meson.build          topology: support first, then each layer
├── support/             optics_test + gfx_test + ui_test
├── gfx/                 unit/, integration/, bench/, fuzz/
├── text/                unit/, integration/
├── ui/                  unit, integration, fuzz/ (including header-only motion)
├── window/
├── app/
├── optics/              façade, version lockstep, lint
└── e2e/                 public-API scenarios
```

Register a test in the Meson file for its layer and pass `suite : 'unit'`,
`suite : 'integration'`, or `suite : 'e2e'`. Bench and fuzz use their own suite
and are never given a layer. Test names are globally unique; a duplicate is a
guardrail failure, not a silent Meson alias.

The `lint` lane runs essential tree-level gates that no single test binary can own:

| Gate | What it proves |
|------|----------------|
| `wayland_listeners` | With the Wayland backend enabled, every listener event has a non-NULL slot (prevents `libwayland` aborts). |
| `version_lockstep_tree` | Meson, the umbrella header, every library header, and the Cargo workspace name one version. |
| `library_purity` | Checks stdout calls in C, Objective-C and headers, retired libraries, branded materials including shaders, graphics API includes above gfx, window/UI separation, and presenter damage. |
| `header_install_plan` | Compares the configured Meson header plan with public source paths and installation destinations, including backend and text options. |
| `library_purity_selftest` | The branded-material matchers still reject every spelling the rule claims to forbid, and still accept prose and unrelated identifiers (ADR-0183). |
| `shader_native` | Compiles internal Slang shaders for the Meson host system (Linux SPIR-V, Windows DXIL, macOS MSL). Run `python3 tools/check_shader_targets.py --target all` for cross-platform coverage (ADR-0212). |
| `canvas_pipeline_parity` | Every GPU canvas pipeline is witnessed by the CPU oracle or carries a live documented exemption. |
| `gpu_object_ledger` | Checks Vulkan ownership classifications, paired helper calls, designated destroy sites and ledger row names. |
| `gpu_object_ledger_selftest` | The GPU object ledger scanner still catches unrecorded Vulkan creations and accepts clean TUs. |
| `leak_coverage` | Checks public constructors, release calls, exemptions, enabled test registration and compiled attribution. |
| `leak_coverage_selftest` | Rejects malformed TOML, missing coverage, stale replacements, unreachable functions and unrelated test executables. |
| [`adrs`](#documentation-checks) | ADR identifiers, statuses, amendments and direct successors agree with the generated index. |
| [`doc_links`](#documentation-checks) | Local Markdown destinations resolve, project entry points remain linked and public sections respect the contributor boundary. |
| `symbol_reference` | `docs/reference/symbols.md` matches the exported public headers. |

### Leak coverage

Map each public constructor to a `tests/...c::function` in
[leak-lanes.toml](../../../tools/config/leak-lanes.toml) or document its reason
and replacement file in [leak-exempt.toml](../../../tools/config/leak-exempt.toml).
For a borrowed resource without a release function, explain `no_release_twin`
as well. The checker follows direct calls from `main` through same-file helpers.
It scans source before preprocessing. Runtime tests must still exercise the
relevant branches and assert that the ledger drains.

For conditional tests, `requires = "vulkan"` or `requires = "text"` limits the
registration check to builds with that feature. Source checks always run.
Meson must launch the executable built from the named file directly.
An executable listed only as a dependency or command argument does not count.

Run `meson compile -C build` before `python3 tools/check_leaks.py --build-dir build`.
The checker uses the Ninja compilation database to locate the configured
`observe.c` objects and compares their `nm` symbols with `observe_attribution`.
The [Linux workflow](../../../.github/workflows/ci.yml) checks both settings.
Full builds use the default (off). The `no-ui` Release job sets
`-Dtext=false -Dobserve_attribution=true` to exercise optimized attribution,
conditional test registration and the reduced header install plan.

## Running Tests

Enable tests when configuring:

```bash
meson setup build -Dtests=true -Dexamples=true
meson compile -C build
```

Run the layers explicitly:

```bash
meson test -C build --suite unit           # CPU-only, no ICD required
meson test -C build --suite integration    # Vulkan/font/environment seams
meson test -C build --suite e2e            # public API -> observable output
meson test -C build --suite lint           # tree-level checks
meson test -C build --suite tooling        # SPIR-V validation and tooling selftests
meson test -C build --suite bench -v       # benchmarks only
OPTICS_TEST_REQUIRE_CONFORMS=1 \
  meson test -C build --suite conformance  # real OS window / compositor conformance (opt-in)
sh tools/ci/run-conformance-sway.sh build  # Linux: silent conformance inside headless sway
```

Common selections:

```bash
meson test -C build                         # headless correctness gate (excludes bench, fuzz, conformance)
meson test -C build test_theme              # one named test
meson test -C build -v test_theme           # verbose single test
```

The root `meson.build` registers a default Meson test setup (`default`, or
`sanitizer` when `b_sanitize` is enabled) that excludes `bench`, `fuzz`, and
`conformance`. Running `meson test -C build` executes only the fast, silent,
headless correctness pyramid and tree gates (`unit`, `integration`, `e2e`,
`lint`, `tooling`). Explicitly passing `--suite bench`, `--suite fuzz`, or
`--suite conformance` overrides the default exclusion. Real-window conformance
tests additionally require `OPTICS_TEST_REQUIRE_CONFORMS=1` on every platform
so they never pop up windows on an interactive desktop by accident. Full logs
are written to `build/meson-logs/testlog.txt`.

The Linux [build and test matrix](../../../.github/workflows/ci.yml) runs
Clang 19 with LLD on native x86_64 and ARM64 in release and ASan + UBSan
configurations. Clang 22 with LLD and GCC 15 also run the full release
checks on x86_64. Each job verifies Meson's C and C++ compiler selection.
The two Ubuntu 26.04 jobs also compile and run C23 and C++23 programs
against the installed libraries with the other compiler.
See [setup](setup.md#configure) to create separate local build trees.

Both architectures use the same Vulkan backend. To reproduce the software rendering
checks on either architecture, install Mesa's Lavapipe driver and run

```bash
icd="$(sh tools/ci/find-lavapipe-icd.sh)" &&
  VK_DRIVER_FILES="$icd" VK_ICD_FILENAMES="$icd" \
  OPTICS_GFX_ALLOW_SOFTWARE_DEVICE=1 OPTICS_TEST_REQUIRE_GPU=1 \
  OPTICS_TEST_REQUIRE_LAVAPIPE=1 \
  meson test -C build --suite integration -j 1 --print-errorlogs
```

The helper checks for a native or architecture-independent manifest.
`OPTICS_TEST_REQUIRE_GPU=1` makes a missing device fail the run.
`OPTICS_TEST_REQUIRE_LAVAPIPE=1` makes `device_hardware` verify the CPU
device type and Lavapipe driver ID. For a physical GPU, follow the
[Linux hardware checks](release.md#linux-vulkan-hardware).

The Sway runner starts a private headless compositor, selects Lavapipe
unless a driver is specified, and enables `OPTICS_TEST_VIRTUAL_POINTER=1`.
The test sends motion, one wheel notch and a click through a client generated from
[wlroots virtual pointer v1](https://github.com/swaywm/wlr-protocols/blob/master/unstable/wlr-virtual-pointer-unstable-v1.xml).
The protocol XML and its license live in `tests/window/integration/`.
The wheel travels 15 surface units. The host must receive one scroll event
with a vertical delta of −1 notch. Running directly on a desktop without
this flag leaves pointer injection off.

The Linux `dmabuf_unwind` unit test compiles `libs/gfx/src/vulkan/dmabuf.c`
against mock Vulkan/internal stubs to exercise Lavapipe disjoint rejection
before Vulkan allocation, `dup()`-FD single-allocation identity, second-plane
allocation/property failures, pre-submit view/bindless/colour failures, and
acquire-submit failures (`DEVICE_LOST`, `TIMEOUT`, `BACKEND_FAILURE`), asserting
exact-once teardown, zero leaked descriptors, and caller FD preservation.
It checks both plane view formats and the acquire semaphore and stage passed
to submission, independent of producer timing.

The Linux `dmabuf_ycbcr` integration test honors `OPTICS_TEST_REQUIRE_LAVAPIPE=1`
(verifying `VK_DRIVER_ID_MESA_LLVMPIPE` and exercising the Lavapipe disjoint
rejection guard even when `/dev/udmabuf` is absent). When `/dev/udmabuf` is
accessible and linear import is supported, it also verifies same-FD and `dup()`-FD NV12 pixel decode, a real
producer `SYNC_FD` acquire fence, and padded disjoint buffers so an early size
failure cannot mask a plane-binding regression on Lavapipe. The
[production DMA-BUF gate](release.md#linux-dma-buf-zero-copy-gate) uses a real
producer and requires successful import on the specified DRM device.

On Windows, use MSYS2 CLANG64 for Clang or UCRT64 for GCC. Run the same
installed-package, WARP and Win32 checks as [CI](../../../.github/workflows/ci-cross.yml).
Each software device can use the full CPU pool, so run one process at a time.

```sh
bash tools/ci/check-installed-prefix.sh build
OPTICS_GFX_D3D12_WARP=1 OPTICS_TEST_REQUIRE_GPU=1 OPTICS_TEST_REQUIRE_CONFORMS=1 \
  meson test -C build -j 1 --print-errorlogs --suite integration --suite conformance
```

Unset `OPTICS_GFX_D3D12_WARP` for hardware qualification. The WARP job does
not require the D3D12 debug layer. To require it on a machine with Graphics
Tools installed, set `OPTICS_TEST_REQUIRE_VALIDATION=1` as well.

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

- **Native shaders (`lint - optics:shader_native`)** follow Meson's host system,
  including in cross builds. Linux validates SPIR-V 1.6, Windows compiles DXIL
  SM 6.6, and macOS checks Metal MSL argument buffer signatures.
  Run `python3 tools/check_shader_targets.py --target all` for all three or
  select a single target with `--target spirv`, `--target dxil`, or `--target metal`.
  The separate `spirv_val_*` tests validate the SPIR-V artifacts that the
  current Vulkan build embeds.
- **Window tests** follow the backend compiled into `liboptics_window`.
  A build without a window backend omits real-window conformance tests.
  Only Wayland builds register listener, pacing and frame failure checks.
- **Library boundary (`lint - optics:library_purity`)**: rejects any
  graphics-API header (`<vulkan/vulkan*.h>`, `<optics/gfx/vulkan.h>`,
  `<d3d12.h>`, `<Metal/Metal.h>`) in `libs/{text,ui,window,app}`.

#### macOS verification status

macOS CI is disabled. The [archived workflow](../../../.github/disabled/ci-macos.yml.disabled)
records the ARM64 build, Metal linkage check and headless suites.
Restoring or running macOS CI requires the repository owner's explicit
permission as specified in `AGENTS.md`.

Native GPU testing requires a macOS 26+ host with a Metal 4 device and
the matching SDK. After configuring and compiling the full test build,
run the integration suite locally with validation enabled.

```sh
OPTICS_TEST_REQUIRE_GPU=1 OPTICS_TEST_REQUIRE_VALIDATION=1 MTL_DEBUG_LAYER=1 \
  meson test -C build --print-errorlogs --suite integration --logbase metal4
python3 tools/ci/check-metal-tests.py build/meson-logs/metal4.json
```

The checker rejects skipped tests and missing rendering coverage. Record
the host, GPU, SDK and test log with any native results. The
[platform matrix](../cross-platform.md#support-tiers) tracks CI coverage.

### Browser rendering

[Verify both installed WASI SDKs](profile-wasi-canvas.md#verify-the-installed-sdks)
before comparing frame times on hardware.

### Regional canvas and image repair

Run `meson test -C build damage_history frame_damage partial_paint` for
history expiry, the exact region limit, per-image pixel unions and preserved
contents. The three-image replay covers repeated border strips, alternating
patches, overlapping motion and full invalidation. It compares the union of
missed deltas including the current one against the acquired image's scope.

Use `build/tests/gfx/bench/bench_damage` and its `--reverse` order for
alternating trials without a concurrent build. The 1920 × 1080 offscreen
canvas always covers 262,144 pixels. Compare near and far for spacing at
four patches, then far and many for fragmentation at fixed bounds. Zero
image draws retains clear and output encoding. One adds a cached image.
The count is logical, before Vulkan scissor replay. Each block warms up for
12 frames and averages 80 CPU recording intervals and the available GPU
timestamps. Missing timestamps remain unavailable. Keep timing out of
correctness assertions.

### Compare performance baselines

Each Linux release job publishes an `optics-perf-report-<compiler>-<arch>`
artifact with the suite report and Meson compiler and machine metadata.
These jobs run on separate machines. To isolate compiler effects, follow
the [controlled profiling procedure](../standards/performance.md#evidence)
on one machine with the same ISA, linker and optimization settings.

Use the same build options, device and sample count for both runs.
Capture the control before changing the implementation.

```bash
results=$(mktemp -d)
meson test -C build --suite e2e e2e_perf_invariants

OPTICS_PERF_REPORT_JSON="$results/before.json" \
  ./build/tests/gfx/bench/bench_suite
```

After rebuilding the candidate, compare it in the same shell. Review
the [baseline criteria](../standards/performance.md#baseline-contract)
and inspect timing changes separately.

```bash
OPTICS_PERF_BASELINE="$results/before.json" \
OPTICS_PERF_REPORT_JSON="$results/after.json" \
  ./build/tests/gfx/bench/bench_suite
```

## Interpret Failures

| Symptom | Inspect first |
|---------|---------------|
| `gfx` unit failure | The matching file in `tests/gfx/unit/` and its source module. |
| Vulkan test skips | Vulkan 1.3 device discovery, ICD selection, and required extensions. |
| Vulkan validation error | The integration test's frame/resource lifetime and `libs/gfx/src/`. |
| `ui` widget or layout failure | The same-named test in `tests/ui/` and `libs/ui/src/`. |
| `window` theme or API failure | `libs/window/src/linux/theme.c` or `libs/window/src/app.c`. |
| E2E pixel mismatch | Start at the first failing layer in the chain: vector/icon raster, ui snapshot, display-list serialization, or replay. |
| Window is blank or examples fail to start | Wayland/Vulkan setup and the relevant example; this path is not covered by headless tests. |

## Sanitizers

Use a separate build tree so sanitizer flags do not contaminate the normal
build:

```bash
meson setup build-asan -Dtests=true \
  -Db_sanitize=address,undefined -Db_lundef=false
meson compile -C build-asan
meson test -C build-asan
```

Run `test_zero_alloc` in a regular glibc build. It counts allocator calls
by interposing the libc entry points and skips under ASan, which uses those
same hooks.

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

Use this decision tree:

1. **Does the test prove one library's behaviour without a device, compositor, or
   subprocess?** Put it in the library's `unit` file/suite and link
   `optics_test_dep`.
2. **Does it need a Vulkan device, the font stack, or two libraries meeting at a
   real boundary?** Put it in `integration`, link the boundary's public
   dependencies, and call `OT_SKIP` when the boundary is unavailable.
3. **Does it need to prove the public umbrella path from input to an observable
   result?** Add one scenario to `tests/e2e/`, link `optics_dep`, and keep it
   public-header-only.
4. **Is it a benchmark or fuzz harness?** Register it under `bench` or `fuzz`;
   do not give it a pyramid layer.
5. **Is it a repository contract check?** Use `lint` for source and configured
   build contracts. Use `tooling` for build-time validators and helper tests.
   Cover failure cases with isolated fixtures that exercise the production
   checker, as in [the leak tests](../../../tests/optics/test_leaks.py).

Then add a stable, globally unique name in the owning `meson.build`, run the
layer guardrail, and run the exact layer you touched.

## Golden References

`tests/gfx/integration/test_compute_golden.c` renders a known pattern through
the compute pipeline and asserts the read-back pixels exactly. Golden checks
must be paired with driver-independent invariants so that a legitimate
driver difference is distinguishable from a regression. A change to a golden
expectation belongs in the same commit as the visual change that motivated it.

## Manual or Example Verification

Build examples with `-Dexamples=true`, then run the smallest relevant program:

```bash
./build/examples/getting_started/hello_app
./build/examples/getting_started/canvas_window
./build/examples/getting_started/shader_window
./build/examples/getting_started/custom_effect /tmp/custom_effect.ppm
```

Record the compositor, driver, and GPU when reporting a visual or
platform-specific result. For the per-binary runbook — what each program prints,
what a healthy run looks like, and validation-layer verification — see
[Build and Run from Source](../../how-to/build-and-run.md). The manual release smoke
sequence lives in [Release](release.md#manual-pre-release-smoke-run).

## See Also

- [ADR-0162: Layered test architecture](../../adr/0162-layered-test-architecture-one-harness-three-layers-public-api-e2e.md)
- [Build and Run from Source](../../how-to/build-and-run.md)
- [Local Development](local-dev.md)
- [Setup](setup.md)
- [Project layout](../project-layout.md)
- [Application architecture](../../explanation/application-architecture.md)
