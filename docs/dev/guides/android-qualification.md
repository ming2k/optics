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
dependencies and ZIP contents. Cross-compilation exercises no device.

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

The [device workflow](../../../.github/workflows/ci-android-device.yml)
uses a self-hosted Linux x64 runner labelled `optics-android`. Limit runner
access to this trusted workflow on the default branch. Keep personal
devices, production credentials and release signing keys off the runner.
Provision the toolchain, Slang, ADB and Pillow in the runner account.
Set `ANDROID_HOME`, `ANDROID_SERIAL`, `OPTICS_ANDROID_VALIDATION_LAYER`
and `OPTICS_ANDROID_TEST_KEY` in its environment. The last variable points
to an absolute path outside the checkout containing a disposable
`debug.keystore` generated by the [debug packager](../../../tools/android/build.py).
Use the same test key for repeated installs on that phone.

Dispatch the workflow on the default branch. Setting the repository
variable `OPTICS_ANDROID_DEVICE_CI` to `true` also opts into pushes to
the default branch when named `main` or `master`. Pull requests run hosted
checks only. The device job serializes runs and uploads only the completed
JSON report. A missing or skipped device job supplies no hardware evidence.
