# Qualify an Android build on a device

Use the [Android example](../../how-to/run-on-android.md) to investigate a
single failure. Use the checks below to exercise a candidate across the five
libraries, both Activities and both build profiles. The platform remains
[experimental](../cross-platform.md#android).

## Choose a check

| Change | Verification |
| --- | --- |
| Window or input | Run the desktop service and recovery tests. Exercise the real Activity on a device for changes involving Java, JNI or the looper. |
| Vulkan | Run the desktop Vulkan suite and the Android native suite. Compare the same pixels and shaders on the intended drivers. |
| Build, SDK or package | Run the Python tooling tests and the [hosted Android job](../../../.github/workflows/ci.yml). Inspect the staged SDK and final APKs. |
| Candidate revision | Run the complete device procedure below on each target. Complete [release qualification](release.md#android-device-qualification) separately. |

## Check changes without a phone

From a configured Linux checkout, run the focused checks before the full
[host suite](testing.md#running-tests).

```sh
meson test -C build --print-errorlogs android_tooling test_android_services \
    test_android_recovery test_platform_input test_textedit wsi vulkan_selection
python3 -B -m unittest discover -s tools/android
python3 -B tests/project/test_android_ci.py
```

The second command runs the same tooling cases as `android_tooling` without
Meson or the SDK. The workflow test requires PyYAML. No host test sends
ADB input. The service tests drive the real C callbacks and wake queue
through a private JNI substitute. They cover invalidated editor sessions,
password context, failed Java calls, disabled actions, clipboard reads and
queue limits. Android instrumentation exercises the compiled Java bridge.

The hosted job checks two native test plans with and without the upper
libraries. It also links a consumer against the staged SDK, inspects the
installed Java sources and shrinker rules, and checks the packaged
manifest, JNI signatures, instrumentation, Vulkan layer exports, ELF
dependencies and ZIP contents. It resolves each delivered library's strong
imports against its declared dependencies and the API 33 NDK stubs. It
checks 16 KiB ELF alignment, the writable data after RELRO and the actual
ZIP payload offsets. With the NDK configured, a negative test builds an
API 33 library with API 34 imports. Runtime loading, weak symbol guards and
real 16 KiB execution still require a device.

## Run the complete device procedure

Use a Linux Git checkout with the [Android build prerequisites](../../how-to/run-on-android.md#build-and-install-the-example),
Pillow and the arm64 Khronos validation layer. Select a dedicated unlocked
test phone by serial. Keep the launcher available and allow the demo to
rotate. Do not use the screen during the run. Use the build root that owns
the disposable test key already installed on the device.

```sh
export ANDROID_SERIAL=YOUR_TEST_DEVICE
export OPTICS_ANDROID_VALIDATION_LAYER=/path/to/arm64-v8a/libVkLayer_khronos_validation.so
python3 -B tools/android/qualify.py build-android \
    --validation-layer "$OPTICS_ANDROID_VALIDATION_LAYER" \
    --require-clean --report "build-android/qualification-$(date -u +%Y%m%dT%H%M%SZ).json"
```

The command replaces only `org.optics.demo`, rotates the example, sends
touch and keyboard input, presses Home, reclaims the background demo and
stops it between profiles. It leaves the test-signed release UI installed.
It never unlocks or locks a phone, changes rotation settings or uninstalls
an existing app to bypass a signing mismatch. Use a fresh output directory
and a matching disposable key when changing toolchains.

- The shared-library suite pushes the same staged libraries used by the
  independent NDK consumer. It requires every planned test to run successfully
  on the selected device. It includes the desktop compute, depth, buffer
  and image lifetime tests, GPU versus CPU comparisons, fonts and app tests.
  Each native executable runs separately from the APK's validation layer.
- Validation builds require a live layer. The UI run checks accessibility,
  composition and simulated surface and device loss in a separate process.
  It also samples visible animation and PSS for at least 60 seconds.
- Both release builds are signed locally for testing under `tested/`.
  The unsigned APKs remain in `release/`. The probe requires validation off.
  Add `--frame-times` to require the optional [display interval sample](../../how-to/run-on-android.md#prepare-release-artifacts)
  on devices that expose the buffer layer.
- Each of the four variants runs ten rotation and Home cycles by default.
  Every cycle must present the rotated surface and then present a newer
  generation after detachment. A new PID must restore the rotation count.
  A missing GPU, skipped test, changed APK, lost focus during input or
  unexpected error fails the run.

For development, omit `--require-clean` to allow local changes and use
`--cycles 2 --soak-seconds 10` for a short run. Reports mark dirty checkouts.
A short run checks the integration only. Performance decisions need the
[controlled measurement procedure](../standards/performance.md#evidence).

## Read the evidence

Choose a new report path for each attempt. The command writes a schema 1
JSON report only after all profiles succeed. Use the exit status of this
invocation. A previous report cannot satisfy a failed retry.

- Compare `source.commit` and `source.dirty` first. Keep results for different
  revisions separate. Archive the candidate artifacts alongside the report.
- Check `native.passed` against Meson's Android test plan. Match the five
  hashes in `native.libraries` to the installed SDK. Meson removes build
  search paths during installation, which can change library digests.
- Read each entry in `runs` for the APK digest, model, API, page size,
  driver, validation state and transition history. Release entries record
  both the unsigned and installed digests. A distributor signature changes
  the installed digest. Verify that package separately.
- Inspect the failed step locally if the command exits early. Meson records
  native failures under `check-sdk/meson-logs`. Raw logs can include the
  runner environment. Keep those logs private. Screenshots stay in memory.

## Provision a dedicated runner

Use a separate **private** controller repository. The public repository
must have no access to the runner. Read [ADR-0226](../../adr/0226-android-device-qualification.md)
and [GitHub's security guide](https://docs.github.com/en/actions/reference/security/secure-use#hardening-for-self-hosted-runners)
before granting USB access.

1. Restrict controller write access to trusted lab operators. Protect its
   default branch and Optics `main`. Only deploy the
   [controller template](../../../tools/android/ci-android-device.yml) as
   `.github/workflows/ci-android-device.yml` in the controller. Review template
   updates with changes to the report format and release verifier. Never
   run pull requests on this machine.
2. Register a dedicated Linux x64 runner **only** with the controller.
   Add the label `optics-android`. Use a restricted account with no personal
   data, production signing credentials or release permissions. Install the
   [build prerequisites](../../how-to/run-on-android.md#build-and-install-the-example),
   Python 3.10+, Pillow and the arm64 validation layer. Provide writable
   temporary storage for five build trees. Clean temporary storage after
   interrupted jobs. Keep the runner service's environment in sync with
   the account used for preflight.
3. Assign dedicated arm64 phones by ADB serial. Each phone must be authorized,
   unlocked and able to stay awake on power for the **entire** job, including
   time spent waiting for other phones. Verify the launcher, orientation
   requests and a stable refresh rate. The probe checks wakefulness and
   focus. It sends no wake, lock or unlock commands and changes no settings.
4. Generate one disposable key with the [debug packager](../../../tools/android/build.py)
   and keep it for repeated installs on every phone. Keep all configuration
   files outside the checkout, readable only by the runner account. Pin the
   validated toolchain and layer versions for reproducible comparisons.

Example service environment and `devices.json` with placeholder serials follow.

```sh
export ANDROID_HOME=/opt/android-sdk
export NDK_HOME="$ANDROID_HOME/ndk/29.0.14206865"
export OPTICS_ANDROID_VALIDATION_LAYER=/opt/optics-lab/libVkLayer_khronos_validation.so
export OPTICS_ANDROID_TEST_KEY=/opt/optics-lab/debug.keystore
export OPTICS_ANDROID_DEVICES=/opt/optics-lab/devices.json
export OPTICS_ANDROID_BUDGETS=/opt/optics-lab/budgets.json
```

```json
{"phone-a": "SERIAL_A", "phone-b": "SERIAL_B"}
```

Use stable anonymous labels. The inventory selects every target explicitly.
Other connected devices stay idle. Do not put serials in labels. A duplicate
entry, missing phone, emulator, unsupported ABI or failed preflight stops
the run. The following two checks can run before registering the runner.
The first works without a phone. It signs and verifies a temporary probe
APK and checks the layer. The second adds read-only ADB checks.

```sh
python3 -B tools/android/lab.py --host-only
python3 -B tools/android/lab.py
```

## Run the device matrix

Dispatch the controller on its default branch. It checks out Optics
`main` and records the checked-out SHA separately from the controller's
own revision. For a local rehearsal use a clean checkout of that revision
and choose a fresh report path outside the checkout.

```sh
python3 -B tools/android/matrix.py --mode check \
    --report "$(mktemp -d)/matrix.json"
```

| Mode | Required observations | Purpose |
| --- | --- | --- |
| `check` | Both Adreno and Mali, API 33+ on all phones | Validate setup, native suite and Activity behavior |
| `calibrate` | Same GPU coverage plus API 33 and 36, 4 KiB and 16 KiB, release UI timings and PSS | Establish measurements for review |
| `nightly` | All calibration checks plus approved limits on every phone | Regression and optional release check |

Coverage is collective. One phone may cover several requirements. The
reported GPU and driver determine the family, independently of the label.
Every assigned phone runs the complete device procedure above, including
ten cycles per variant and a 60-second validation UI sample. One fresh
build supplies all four packages and all five staged libraries. The runner
checks each installed APK, every native result and matching hashes before
producing a single `optics-android-matrix-v1` report. The controller runs
one job at a time with a 330-minute timeout. Only a completed `matrix.json`
is uploaded privately for 14 days. Inspect failures in private job logs.
Never upload raw Meson logs, screenshots, the inventory or signing keys.

## Calibrate and enable nightly checks

Run `calibrate` repeatedly on a known good revision. Keep charge, thermal
conditions, display mode and workload stable. Review variation with the
[performance procedure](../standards/performance.md#evidence). In each
30-minute release UI session, inspect the following measurements.

- There are 31 separate four-second windows spanning the session. Each
  requires at least 30 fresh presentation intervals from the same visible
  SurfaceFlinger layer. Its history is bounded. These are samples of actual
  presentation intervals, with no claim to cover every frame or GPU time.
  Use the worst window's nearest-rank P95 and P99 independently. Require a
  constant reported display period.
- Inspect peak PSS across all polls. Growth is the increase from the
  median of the first five polls after a 60-second warm-up to the median
  of the last five, floored at zero. A missing sample history or a gap
  longer than 30 seconds fails the run.

Prepare a private budget file from the calibration report. The following
command preserves the exact device and driver identities and deliberately
leaves all four limits unset. Review and fill them with integer product
limits before installing the file at `OPTICS_ANDROID_BUDGETS`. P95 must be
positive and at most P99. Peak PSS must be positive. Growth may be zero.

```sh
jq -e 'select(.mode == "calibrate") | .measurements |
  map_values({model, sdk, page_size, gpu, display_period_ns,
              limits: {p95_ns: null, p99_ns: null,
                       peak_pss_kib: null, growth_pss_kib: null}})' matrix.json
```

Review budget changes separately from the code under test. Recalibrate
after a driver, OS, device or display mode change. Nightly fails on missing
or extra labels, mismatched identities, invalid limits or any overrun.
Keep the raw report, approved budget and baseline revision together.

Run a manual `nightly` first. Then set the **controller** variable
`OPTICS_ANDROID_DEVICE_NIGHTLY=true` for the daily 18:17 UTC schedule
(02:17 Singapore time the next day). Unset it to stop scheduling hardware
work. The separate [release check](release.md#enable-the-android-release-check)
remains off until explicitly configured in the source repository.
