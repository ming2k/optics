# Release

The [source release workflow](../../../.github/workflows/release.yml) publishes
automatically when a maintainer pushes a new stable version tag and the
release checks pass. Complete the review before tagging.
Record user-visible changes in the root
[`CHANGELOG.md`](../../../CHANGELOG.md) under `## [Unreleased]`. Promote that
section to the newest dated version heading in the release commit.
The release check rejects a populated Unreleased section and stale entries.
Reserve a new version before a change that breaks compatibility with a
released SDK. An installed package with the same version can satisfy
pkg-config even when the application pins a different Git revision.
The first independent graphics SDK uses 0.0.138. Never reuse a released
version for the split. Distribute the exact Optics commit before advancing
the Portico graphics dependency. Portico owns that integration.

## Version Domains

The release version is recorded in several places.

| Surface | Source of version |
|---------|-------------------|
| Root Meson distribution, C shared objects, and `.pc` files | `project(version:)` in `meson.build` |
| C API compile-time/runtime version helpers | `*_VERSION_MAJOR`, `*_MINOR`, and `*_PATCH` in public headers |
| Rust crates | `[workspace.package].version` in the repository-root `Cargo.toml` |

Run `meson test -C build version_lockstep_tree` to check Cargo manifests,
exact workspace dependency requirements and lockfile versions
and compile the public header assertions against Meson's project version.
The C compiler also checks the shader ABI version and push-constant budget.
The default desktop build runs `version_lockstep` and
`version_lockstep_static` against shared libraries and static archives.
The installed-prefix CI job checks that component packages reject mismatched
Optics dependencies.

## Preconditions

- Work from a clean `main` checkout with all intended changes present.
- Decide the release version and prepare release notes from user-visible
  changes.
- Confirm public C headers, runtime version helpers, `.pc` metadata, and Rust
  crate versions agree.
- Run the C and Rust gates below on the exact commit to be tagged.

## Build and Test Gates

Use clean release build directories. [Select Clang](setup.md#configure)
for development and sanitizer checks. On Linux, confirm the optimized
GCC job passed on the same commit and record the compiler and linker
versions from Meson's setup output.

```bash
meson setup build-release --buildtype=release \
  -Dexamples=true -Dtests=true
meson compile -C build-release
meson test -C build-release

meson setup build-release-asan -Dtests=true \
  -Db_sanitize=address,undefined -Db_lundef=false
meson compile -C build-release-asan
meson test -C build-release-asan
```

Set `export OPTICS_BUILD_DIR="$PWD/build-release"` before running the
[Cargo workspace checks](testing.md#rust-workspace). On Linux, run the same
[installed-prefix check](../../../tools/ci/check-installed-prefix.sh) as CI.

```bash
bash tools/ci/check-installed-prefix.sh build-release
```

It stages a temporary installation, checks the versions of all configured packages,
rejects mismatched dependencies and runs C23 and C++23 consumers. Select compilers with `CC` and `CXX`. Then run the
manual smoke sequence below.

### Linux Vulkan hardware

Record [Linux CI results](testing.md#running-tests) separately for x86_64
and ARM64. A green ARM64 job covers native CPU execution with software
Vulkan. To qualify a specific board, run the release build on that board
with its hardware driver and the Khronos validation layer installed.
Use a clean shell or set `VK_DRIVER_FILES` to the target driver's manifest
if several drivers are installed.

```sh
uname -m
env -u OPTICS_GFX_ALLOW_SOFTWARE_DEVICE -u OPTICS_TEST_REQUIRE_LAVAPIPE \
  OPTICS_TEST_REQUIRE_GPU=1 OPTICS_TEST_REQUIRE_VALIDATION=1 \
  VK_LAYER_SETTINGS_PATH="$PWD/tools/config/vk_layer_settings.txt" \
  meson test -C build-release -v device_hardware canvas_consistency compute_golden
```

Check that all three tests passed and that `device_hardware` reports the
intended integrated or discrete GPU. If the target GPU was rejected, run
the headless `custom_effect` example from the [smoke run](#manual-pre-release-smoke-run)
with the same driver. Its `vulkan-selection` messages identify missing
features or limits for each rejected device.

Save the board model, CPU architecture, GPU, driver version, commit and
test log with the result. For windowed deployments, also run
the Portico Wayland hardware checks.

### Android device qualification

Android remains experimental. Record coverage per release revision and
device family. The [cross build](../../../.github/workflows/android.yml)
verifies the SDK. Run device qualification from Portico
with `--require-clean` and save its report for each target. A skipped
hardware job supplies no evidence. Verify the distributor-signed package
separately. Before making a production support claim, evaluate the
following on the actual candidate.

| Area | Evidence to retain |
| --- | --- |
| Devices | Model, API, GPU, driver, page size and native test log. Include the minimum API, target API, representative Mali and Adreno drivers and a 16 KiB runtime. Document unsupported capabilities and exercise rejection. |
| Rendering | Require the native GPU versus CPU comparison, Activity validation logs and upright pixels across rotation, resizing and window replacement. Exercise both profiles that will ship. |
| Recovery | Check repeated Home and resume, task reclamation, foreground memory pressure, manual lock and unlock, and interruptions. Record synthetic device loss separately from real driver faults. |
| Interaction | Verify actual IMEs, multilingual composition and selection, password privacy, keyboard dismissal, TalkBack, cutouts, multi-window and large-screen layouts. Include touch exploration and the product's editing actions. |
| Performance | Use a release build without validation. Track frame times, memory, power and thermal behavior over a representative session. Compare runs with device-specific product budgets and a known good baseline. |
| Delivery | Verify the final signed package on each target, archive matching symbols and build identifiers, and confirm crash reporting, rollout and rollback procedures. |

Archive the revision, artifact hashes, logs and any untested cases together.
A device lane needs a connected target and must fail on missing hardware
or a skipped test. Review the [support tiers](../../adr/0202-platform-support-tiers-and-thin-backends.md)
before changing any claim. A local run covers only its recorded configuration.

### Enable the Android release check

Leave the source repository variable `OPTICS_ANDROID_RELEASE_GATE` unset
or set to `false` while the lab is unavailable. Once maintainers require
hardware evidence for every source release, complete these steps.

1. Qualify the Portico private controller and its nightly budgets.
   Protect the source repository's release tags and the controller's
   default branch. Restrict changes to both workflows.
2. Create the [GitHub environment](https://docs.github.com/en/actions/how-tos/deploy/configure-and-manage-deployments/manage-environments)
   `android-qualification` in the source repository. Restrict deployments
   to version tags. Set two **environment secrets**. Use
   `OPTICS_ANDROID_LAB_REPO` for the private controller's `owner/repo`
   and `OPTICS_ANDROID_LAB_READ` for an expiring fine-grained token scoped
   only to the controller with Actions read and repository metadata read.
   Keep these secrets out of the writer and the lab runner.
3. Set the source **repository variable** `OPTICS_ANDROID_RELEASE_GATE` to
   `true`. For each candidate, hold Optics main at the release commit and
   run `nightly` before tagging. Confirm `source.commit` (Optics) and `source.portico_commit` (Portico) in the `optics-android-matrix-v2` report.
   Leave the revision in place until publication so a newer run cannot
   supersede it with results for a different commit.

The [release workflow](../../../.github/workflows/release.yml) checks the
latest `Android nightly` on the controller's default branch. The
[verifier](../../../tools/android/release_gate.py) matches the current
attempt, controller identity, artifact size, SHA-256 and exact Optics
revision. It recomputes device coverage, timing and memory limits from
the private report, then checks for a newer run or retry. A missing token,
expired artifact, failed, pending or skipped nightly, or different source
revision blocks publication. Manual checks and calibration cannot substitute
for a nightly. Diagnose failures in the private controller, rerun the
nightly on the same source revision and retry the release workflow.
Record the decision and coverage gap if maintainers disable this gate.

### Metal 4 status

**No resources available** for Metal GPU qualification.
[macOS CI requires manual approval](testing.md#macos-verification-status). Report only
checks performed on the release revision and disclose missing coverage in
the release notes. Rendering and presentation require hardware verification.
There is no Metal hardware gate for tagging.

### Linux DMA-BUF Zero-Copy Gate

Keep the Lavapipe integration job required. It exercises the Vulkan path on
GPU-less runners and checks the ownership contract when a DMA-BUF import is
refused. A production deployment that promises zero-copy import of NV12 with
separate plane buffers also requires a successful import and pixel comparison
on each supported producer, target GPU, driver, and modifier combination.

On Linux hardware with accessible `/dev/udmabuf`, run the following
prerequisite check from the repository root with release tests enabled.

```bash
OPTICS_TEST_REQUIRE_GPU=1 OPTICS_TEST_REQUIRE_VALIDATION=1 \
  OPTICS_TEST_REQUIRE_UDMABUF=1 \
  VK_LAYER_SETTINGS_PATH="$PWD/tools/config/vk_layer_settings.txt" \
  meson test -C build-release dmabuf dmabuf_ycbcr --print-errorlogs
```

This requires linear BGRA and NV12 import. Video comparisons cover direct
draws and vector patterns, including P010 where supported. A shared
allocation does not establish separate-plane support.

Have the production exporter
launch this verifier as a child process, passing its actual plane file
descriptors as inherited descriptors and waiting for the child to exit.
Use a known test frame with visibly different luma and chroma regions. Keep
the exported frame alive and prevent buffer reuse until the child is done.

```bash
OPTICS_TEST_REQUIRE_VALIDATION=1 \
  VK_LAYER_SETTINGS_PATH="$PWD/tools/config/vk_layer_settings.txt" \
  build-release/libs/gfx/tests/vulkan/test_dmabuf_ycbcr --producer \
  "$target_drm_node" "$width" "$height" "$modifier" \
  "$y_fd" "$y_offset" "$y_stride" "$uv_fd" "$uv_offset" "$uv_stride" \
  "$expected_rgba" ${sync_fd:+"$sync_fd"}
```

- Pass the target DRM render node, the exported modifier, and the byte offset
  and row stride of each plane. The plane descriptors must refer to different
  DMA-BUF allocations. The verifier selects the Vulkan device matching the
  DRM node and requires an integrated or discrete GPU.
- `expected_rgba` is an independently generated, tightly packed, row-major
  RGBA8 reference with opaque alpha, using the import path's default BT.709
  limited-range decoding. The verifier requires a regular file with exactly
  `width × height × 4` bytes and varied colour pixels, renders it through the same
  canvas and compares every channel of the readback within two 8-bit steps.
- Pass the acquire sync-file descriptor when used by the production exporter.
  Otherwise the exporter must finish writing before launching the verifier.
  Inherit the plane and optional fence descriptors across `exec` and make
  the exporter propagate the verifier's exit status.

Run under the release runner's timeout. Record the producer version, Optics
commit, and verifier output, including the selected GPU, driver, and modifier.
A missing input, unsupported import, or pixel mismatch fails this gate.
Record the two release results separately:

- **Rejection-path safety passed**: Linux CI Lavapipe lane (`dmabuf_ycbcr`,
  `dmabuf_producer_cli`, `device_hardware`) plus the `dmabuf_unwind` unit
  fault-injection suite.
- **Target-hardware disjoint zero-copy passed**: `--producer` run with a real
  producer on each supported target GPU, driver, and modifier combination. A
  green Lavapipe run does not satisfy this gate.

For the [independent colour plane path](../../adr/0237-independent-dmabuf-planes.md),
also inspect the Vulkan trace. Require two single-plane image bindings to
the original DMA-BUF allocations and one GPU wait per producer fence.
Change luma and chroma on consecutive reuses and check the readback against
the new reference. Check both ownership transfers for each image and
retirement after the final submission. Compare file descriptors and live
device memory against a warmed-up idle baseline. Record P010 checks separately
from the NV12 producer command.

When the product allows a copy fallback, exercise it separately and report
it as a separate result.

## Manual Pre-Release Smoke Run

Run `./build-release/examples/getting_started/custom_effect /tmp/optics.ppm`
on Linux. Require exit status 0, the reported 480 × 320 dimensions and
a readable PPM. Repeat with validation. Windowed smoke tests live in Portico.

## Create the Source Artifact

The Linux x86-64 [CI job](../../../.github/workflows/linux.yml) and the tag
workflow call the [same qualification script](../../../tools/ci/qualify-release.sh).
The runner [stages Slang](../../../tools/ci/setup-linux.sh) 2026.21 and
the script stages DXC v1.10.2611. Both downloads have pinned SHA-256 values.
The runner supplies SPIRV-Tools. Retain the logged tool versions and digest.

To reproduce the checks locally, start at the root of a clean release
checkout with the Linux test dependencies, libclang, Cargo, jq, GNU tar
and xz. Set `SLANG_ROOT` and `DXC_ROOT` to the unpacked tool directories.
Keep Slang off the parent shell's PATH. Use a new output directory.

```bash
set -eu
cargo fetch --locked
PATH="$SLANG_ROOT/bin:$DXC_ROOT/bin:$PATH" LD_LIBRARY_PATH="$DXC_ROOT/lib" \
  bash tools/ci/build-shader-archive.sh build-archive
bash tools/ci/check-shader-archive.sh build-archive/*.tar.xz
(cd build-archive && sha256sum --check ./*.sha256sum)
```

The [builder](../../../tools/ci/build-shader-archive.sh) runs the Meson
dist hook twice and records the source commit in each tree's `REVISION`.
It compares all generated files, normalizes archive order,
timestamps and ownership, and compares the complete compressed archives.
It tests source mode with the bundle present and compares Vulkan outputs.
This establishes repeatability on that host. Keep the platform and hardware
checks above for runtime behavior.

CI disconnects the [consumer check](../../../tools/ci/check-shader-archive.sh)
from the network with a Linux network namespace. The check verifies every
target, builds the workspace example, runs an independent Rust application
with both path and Git dependencies and tests installed C and C++ consumers.
The [Cargo dist script](../../../tools/ci/cargo-directory.py) records hashes
of the staged crate files for directory source replacement. The gate checks
every crate and uses [the consumer tool](../../../tools/prepare-source.py)
to resolve frozen Git tag and revision lockfiles without access to a Git
server. It verifies offline cache reuse and rejects mismatched revisions,
modified cache files, stale sources and corrupt or incomplete shader
inputs. See the [downstream guide](../../how-to/use-release-archive.md)
for the supported archive layout.

## Tag and Publish

**Pushing a stable tag authorizes public release.** Restrict version tag
creation, updates and deletion to maintainers in repository settings.
The workflow checks the actor's admin or maintain role. Repository rules
also protect against a tag pointing to a modified workflow.

Review the hardware results and coverage limits. Prepare exactly one
nonempty `## [VERSION] - YYYY-MM-DD` changelog section. The workflow uses
that section as the public notes. Push the release commit to main first.
Wait for Checks, Linux, Windows, Android, WASI and Rust push runs to
succeed on that exact SHA. If enabled, verify the [Android nightly](#enable-the-android-release-check)
on the same commit. Push one new annotated tag from the clean release checkout.

```bash
set -euo pipefail
version=$(meson introspect --projectinfo meson.build | jq -er .version)
python3 tools/ci/release-notes.py "v$version" https://github.com/formastack/optics < CHANGELOG.md
git tag -a "v$version" -m "Optics $version"
git push origin "refs/tags/v$version"
```

The read-only job checks the tag, CI results, versions and release notes,
then qualifies the archive. The writer verifies the transferred files
against the job digests. It creates a temporary draft, uploads
`optics-VERSION.tar.xz` and `optics-VERSION.tar.xz.sha256sum`, downloads
both by ID and checks them again. It checks the tag and draft asset IDs
before publishing and verifies the public downloads afterwards.

### Recover a failed release

- Before a draft exists, correct transient failures and retry the workflow
  for the same tag. If CI was still running, wait for both results first.
- An existing draft or public release blocks a new upload. Inspect the
  run and draft before removing an incomplete draft. Only remove a draft
  after confirming it belongs to that failed run. Retry with the same tag.
- If the final public download fails, check the public files against the
  qualification log. Investigate a mismatch immediately. Never overwrite
  public files or move the tag. Ship source fixes in a new patch version.

Publish Rust crates or system packages separately using the versions in
their manifests and metadata. The Rust crates remain Git/path-distributed until
the publication gate in [Rust Bindings](../../explanation/rust-bindings.md#publication-gate)
is met; do not publish a `-sys` crate that still requires `libclang` on the
consumer's build host.

## Post-release Checks

- The release notes record the [Metal 4 status](#metal-4-status).
- The tag resolves to the tested commit.
- A fresh checkout of the tag passes the release build.
- The source archive checksum matches the published artifact.
- `pkg-config --modversion optics optics-gfx optics-text`
  reports the intended installed metadata after installing into a temporary prefix.
- Runtime C version helpers and published Rust crate versions match the release
  notes.
