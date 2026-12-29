# Testing

## Scope

Each C library registers its tests in `libs/<module>/tests/meson.build`.
The root build enables those registrations with `-Dtests=true`.
The Rust crates live at repository-root `crates/` under the root Cargo
workspace (ADR-0159, ADR-0163, ADR-0169). Windowed examples remain
manual checks because they need a compositor and GPU surface; the run
procedure for them lives in [Build and Run from Source](../../how-to/build-and-run.md).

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

       orthogonal lanes: tooling · conformance · bench · fuzz · lint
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

Benchmarks, fuzz inputs, platform conformance, source checks and build-time
validators have separate suites (`bench`, `fuzz`, `conformance`, `lint` and
`tooling`).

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

On Linux with libsystemd and `dbus-run-session`, run
`meson test -C build portal_settings file_dialog_portal a11y_atspi` to
exercise desktop services on isolated buses. The [settings test](../../../libs/window/tests/test_portal_settings.c)
checks typed notifications, legacy nested replies and independent watcher
lifetimes. The [AT-SPI test](../../../libs/window/tests/test_a11y_atspi.c)
acts as a broker, registry and client. It checks lazy activation,
registration, tree traversal, actions, values and Unicode text ranges.
Screen reader behavior still needs a desktop session.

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

### Window surface ownership

On a Wayland build with `wayland-server`, the protocol tests run against
private compositor connections. Verify the two surface roles and the
configured frame state together. The presenter test needs a Vulkan device.

```sh
meson test -C build library_purity library_purity_selftest test_cursor wayland_cursor wayland_toplevel present_damage
python3 -B tools/ci/wayland.py conformance build
```

With no driver overrides the script uses Lavapipe and the Pixman
compositor renderer. For a hardware run, select the target Vulkan ICD
and a compositor renderer that can import its buffers. For example,
on an Intel host with this manifest and GLES2 support, run

```sh
WLR_RENDERER=gles2 VK_DRIVER_FILES=/usr/share/vulkan/icd.d/intel_icd.x86_64.json \
  python3 -B tools/ci/wayland.py conformance build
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

Run `meson test -C build --suite e2e --list` for the configured scenarios.

| Owner | Scenario | Observable result |
|-------|----------|-------------------|
| gfx | `canvas_damage_replay` | Deterministic CPU replay and unchanged pixels outside the damage region |
| window | `window_headless_lifecycle` | A headless step preserves the requested pixel size |
| text | `text_paragraph_cache` | Repeated paragraph layout reuses cached work |
| ui | `interaction_session` | Pointer and keyboard input change the expected widget pixels and accessibility tree |
| ui | `motion_session` | Motion converges and reduced motion reaches the same final pixels |
| ui | `ui_steady_damage` | Repeated frames, local mutations and growth preserve damage bounds |
| app | `app_driver` | Semantic actions, resize, scale and quit drive the headless lifecycle |
| app | `app_static_frame` | An idle host skips unnecessary recording |
| optics | `public_frame` | A frame built through the umbrella header reaches CPU pixels |

The integrated GPU scenarios `test_app_headless_gpu`, `gpu_stack` and
`shader_window_pixels` run in `integration`. The `version_lockstep` tests
check the umbrella and enabled libraries in each configured link mode.

### Headless Semantic Automation (C23 & Rust)

Normal application automation does not require `sway`, a desktop display server, or `.ppm` screenshot files:

- **C23 (`<optics/window/headless.h>`, `<optics/app.h>`, `libs/app/tests/ui_driver.h`)**: `optics_window_headless` and `optics_app_headless` run the production `optics_window_ui_host`, ADR-0107 pre-fold event seam, ADR-0127 host display-list recording, and ADR-0205 damage ledger over either a deterministic CPU canvas (`gpu = false`) or a real Vulkan offscreen surface (`gpu = true`) with direct RGBA8 pixel readback and live semantic accessibility queries (`optics_window_headless_a11y_*`). Tests use `ui_driver` to locate and drive widgets by `(role, name)` rather than brittle hardcoded pixel coordinates.
- **Rust (`optics_ui::Snapshot::accessibility_nodes`, `optics_app::HeadlessApp`)**: Rust applications and tests drive the exact same headless session via `HeadlessApp::builder(cfg, HeadlessConfig::cpu() | HeadlessConfig::gpu())` with `.find()`, `.click()`, `.type_into()`, `.activate()`, `.resize()`, `.set_scale()`, `.read_pixels()`, and `HeadlessApp::diff_rect()` (covered by `crates/optics-ui/tests/semantic_a11y.rs` and `crates/optics-app/tests/headless_e2e.rs`).
- **Compositor Conformance (`--suite conformance`)**: Reserved exclusively for real OS window / compositor protocol tests (`sway` + `wl_pointer` / Win32 `PostMessageW` + `OPTICS_WINDOW_CAPTURE`). Excluded from the default `meson test` setup and gated behind `OPTICS_TEST_REQUIRE_CONFORMS=1` on all platforms so local test runs remain silent and headless.

See [Performance verification](../standards/performance.md) for deterministic
checks, benchmark reports and regression thresholds.

## One Harness, One Fixture Layer

C tests share the assertions and reporting in `tests/support/optics_test.h`.
The standalone C++ consumer checks the public headers and links only
against Optics. Python checks use their own test facilities.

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
| `tests/optics/` | Umbrella consumers and contracts that need several libraries, including the cross-library benchmark |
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
| `wayland_listeners` | Checks named callbacks against the [pinned event list](../../../libs/window/protocol/listeners.toml) on every host. |
| `version_lockstep_tree` | Meson, the umbrella header, every library header, and the Cargo workspace name one version. |
| `library_purity` | Checks include boundaries in each library and its tests, retired libraries and branded materials. Checks stdout, direct libc allocation in UI and text, and presenter damage contracts in production sources. |
| `header_install_plan` | Compares the configured Meson header plan with public source paths and installation destinations, including backend and text options. Checks installed library sources for test files. |
| `library_purity_selftest` | The branded-material matchers still reject every spelling the rule claims to forbid, and still accept prose and unrelated identifiers (ADR-0183). |
| `spirv_val_*`, `shader_native` | [Validate the built-in shaders](#cross-platform-verification) for the Meson host (ADR-0212). |
| `gpu_object_ledger` | Restricts tracked Vulkan APIs to their factories and destructors, checks ledger names and checks temporary shader module pairs. |
| `leak_coverage` | Checks public constructors against registered lifecycle tests and verifies compiled observer attribution. |
| [`adrs`](#documentation-checks) | ADR identifiers, statuses, amendments and direct successors agree with the generated index. |
| [`doc_links`](#documentation-checks) | Local Markdown destinations resolve, project entry points remain linked and public sections respect the contributor boundary. |
| `symbol_reference` | `docs/reference/symbols.md` matches the exported public headers. |

The listener, GPU ledger and leak checks include their own failure cases.
On a Wayland build, use `meson compile -C build update-wayland-listeners`
when upgrading protocols. Review the changed slots and add callbacks before
committing. Only this explicit update reads the system protocol XML.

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
meson test -C build leak_coverage window_headless_lifecycle
```

On Vulkan builds, run `meson test -C build resource_leak` to check GPU
handle lifetimes as well.

The [Linux workflow](../../../.github/workflows/ci.yml) checks both attribution
settings. The reduced Release build uses `-Dtext=false -Ddefault_library=static`
with attribution enabled. It runs all available headless suites including
`canvas_damage_replay`, `window_headless_lifecycle` and GPU integration on
Lavapipe. It also runs both Wayland frame-failure cases under Sway.
Static builds redirect the acquire call with the linker's `--wrap`
option. Shared builds resolve it through the test executable.

## Running Tests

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
python3 -B tools/ci/wayland.py conformance build  # Linux: silent conformance inside headless sway
```

Common selections:

```bash
meson test -C build                         # headless correctness gate (excludes bench, fuzz, conformance)
meson test -C build test_clock              # one named test
meson test -C build -v test_clock           # verbose single test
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

The Sway runner starts a private headless compositor, selects Lavapipe
unless a driver is specified, and enables `OPTICS_TEST_VIRTUAL_POINTER=1`.
The test sends motion, one wheel notch and a click through a client generated from
[wlroots virtual pointer v1](https://github.com/swaywm/wlr-protocols/blob/master/unstable/wlr-virtual-pointer-unstable-v1.xml).
The protocol XML and its license live in `libs/window/tests/wayland/`.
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

- **Native shaders** follow Meson's host system, including in cross builds.
  Vulkan builds validate the embedded SPIR-V artifacts with `spirv_val_*`.
  Both `lint` and `tooling` select the built-in shader tests. Running both
  suites together validates each artifact once. When using a precompiled
  bundle, `shader_native` also compiles and validates the original sources.
  On Windows and macOS, `shader_native` checks DXIL SM 6.6 and Metal MSL
  respectively. Run `python3 libs/gfx/shaders.py check --target all`
  for all three or select `--target spirv`, `--target dxil` or `--target metal`.
- **Window tests** follow the backend compiled into `liboptics_window`.
  A build without a window backend omits real-window conformance tests.
  Only Wayland builds register pacing and frame failure checks.
- **Library boundary (`lint - optics:library_purity`)**: rejects any
  graphics-API header (`<vulkan/vulkan*.h>`, `<optics/gfx/vulkan.h>`,
  `<d3d12.h>`, `<Metal/Metal.h>`) in `libs/{text,ui,window,app}`.

#### Android verification

Follow [Android device qualification](android-qualification.md) for focused
host checks, the complete hardware run and runner setup. The ordinary host
suite includes Android tooling and the C service bridges. The hosted
Android job cross-compiles and verifies packages. Only the separate
device run exercises installed Activities and the Android Vulkan driver.
The [matrix tests](../../../tools/android/test_matrix.py) simulate dispatch,
device changes and budget failures. The [release tests](../../../tools/android/test_release_gate.py)
use local API and artifact fixtures without credentials.
See [release qualification](release.md#android-device-qualification).

On 2026-12-28 the V2561A ran Android 16, API 36, 4 KiB pages, Mali-G610 MC2,
Vulkan 1.3.305, driver `0x0d801000`, 1080 × 2400 at 3× density. The UI APK
passed the framework and fault-injection checks with validation enabled.
Ten rotation and Home cycles used one device, 27 configurations and ten
window detachments. The new process restored the saved rotation count.
The visible scene advanced across nine samples over 62.53 seconds.
The short run only checked liveness. A later standalone font lookup fix
was verified separately in the 20-test native suite on this phone, including
151 canvas consistency checks. These results predate the tile binning
change for Adreno. Repeat both suites on Mali with the release candidate.

On the same day the 2211133C ran Android 16, API 36, 4 KiB pages, Adreno
740, Vulkan 1.3.128, driver `0x802a4001`, 1080 × 2400 at 2.75× density.
Two compute pipelines failed to link on this driver. After the
[tile binning change](../../adr/0225-android-native-vulkan.md#alternatives-and-evidence),
all 20 native tests passed, including 642 Canvas render checks and 151
consistency checks. The UI APK passed the framework and injected loss
tests. With validation enabled, ten UI cycles used one device, 27
configurations and ten detachments. The animation advanced across ten
samples over 61.78 seconds. The stock Canvas NativeActivity passed four
cycles. Both demos passed upright pixel checks and restored their rotation
counts after background process reclamation.

On the 2211133C, locally test-signed copies of both release APKs also
passed four cycles each, including pixels and process restoration, with
validation disabled. A further UI run captured 125 adjacent presentation
intervals from SurfaceFlinger after restart. The median was 8.255 ms,
P95 was 8.256 ms and the maximum was 8.257 ms. This covers about one
second of the example scene and sets no performance threshold.

The first automated device run on the 2211133C covered all four variants
for ten cycles each. The expanded suite subsequently passed all 30 native
tests on that phone, including the 400-frame retirement test and compute
readback. These development runs used a modified checkout. Collect new
evidence for a clean release revision.

Standalone tests do not inherit the APK's packaged validation layer.
Neither phone was locked. These short runs do not measure
sustained frame times, power or thermal behavior.

#### macOS verification status

macOS CI is disabled. The [archived workflow](../../../.github/disabled/ci-macos.yml.disabled)
records the ARM64 build, Metal linkage check and headless suites.
Restoring or running macOS CI requires the repository owner's explicit
permission as specified in `AGENTS.md`.

Native GPU testing requires a macOS 26+ host with a Metal 4 device and
the matching SDK. Use a dedicated build with the full test suite enabled.

```sh
meson setup build-metal --reconfigure -Dtests=true -Dtext=true &&
  OPTICS_TEST_REQUIRE_ALL=1 OPTICS_TEST_REQUIRE_GPU=1 \
  OPTICS_TEST_REQUIRE_VALIDATION=1 MTL_DEBUG_LAYER=1 \
  meson test -C build-metal --print-errorlogs --suite integration --logbase metal4 \
    canvas_render canvas_consistency native_pixels text_render_pipeline \
    frame_capture present_damage ui_gpu_render test_app_headless_gpu '*'
```

Meson rejects a missing named test. The final quoted wildcard selects
the rest of the integration suite in the same run. Record the host,
GPU, SDK and test log with any native results. The
[platform matrix](../cross-platform.md#support-tiers) tracks CI coverage.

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

Each Linux release job publishes an `optics-perf-report-<compiler>-<arch>`
artifact with the suite report and Meson compiler and machine metadata.
These jobs run on separate machines. To isolate compiler effects, follow
the [controlled profiling procedure](../standards/performance.md#evidence)
on one machine with the same ISA, linker and optimization settings.

The `bench_suite` target requires Vulkan and `-Dtext=true`. Use the
same build options, device and sample count for both runs.
Capture the control before changing the implementation.

```bash
results=$(mktemp -d)
meson test -C build --suite e2e

OPTICS_PERF_REPORT_JSON="$results/before.json" \
  meson test -C build --suite bench -v bench_suite
```

After rebuilding the candidate, compare it in the same shell. Review
the [baseline criteria](../standards/performance.md#baseline-contract)
and inspect timing changes separately.

```bash
OPTICS_PERF_BASELINE="$results/before.json" \
OPTICS_PERF_REPORT_JSON="$results/after.json" \
  meson test -C build --suite bench -v bench_suite
```

## Interpret Failures

| Symptom | Inspect first |
|---------|---------------|
| `gfx` unit failure | The matching file in `libs/gfx/tests/` and its source module. |
| Vulkan test skips | Vulkan 1.3 device discovery, ICD selection, and required extensions. |
| Vulkan validation error | The integration test's frame/resource lifetime and `libs/gfx/src/`. |
| `ui` widget or layout failure | The same-named test in `libs/ui/tests/` and `libs/ui/src/`. |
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

1. Identify the contract owner using the [registration table](#topology-and-registration).
   A session testing the UI stays with UI even when a CPU canvas supplies
   its pixels. A consumer checking the umbrella belongs in `tests/optics/`.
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
replay. The [fuzz workflow](../../../.github/workflows/ci-fuzz.yml)
requires the engine and runs time-limited exploration after replay.

## Golden References

`libs/gfx/tests/vulkan/test_compute_golden.c` renders a known pattern through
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
