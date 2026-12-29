# Run Optics on Android

Use the [NativeActivity example](../../examples/android/main.c) to run
Canvas alone or the full C stack on an arm64-v8a phone. The example targets
Android API 36 and requires API 33 or later. Check the
[Vulkan device requirements](../explanation/vulkan-backend.md#device-selection)
before assuming a phone will work. In particular, a Vulkan 1.3 driver with
only 128 bytes of push constants cannot run the current shaders.

## Build and install the example

On a Linux build host, install Python 3, Meson 1.8+, Ninja, pkg-config, JDK 17
with `javac` and `keytool`, and Slang (`slangc` on PATH) for a Git
checkout. The full stack uses the Meson wraps for the text dependencies.
Allow network access for a first build or populate the package cache.
Set `ANDROID_HOME` to your Android SDK and run from the repository root.

```sh
"$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager" \
    'ndk;29.0.14206865' 'platforms;android-36' 'build-tools;36.0.0' 'platform-tools'
export PATH="$ANDROID_HOME/platform-tools:$PATH"
python3 tools/android/build.py build-android
adb devices
adb install -r build-android/ui/optics.apk
adb shell am start -W -n org.optics.demo/org.optics.window.OpticsActivity
```

The NDK must support C23 `#embed`. The cross file generator checks
`NDK_HOME`, `ANDROID_NDK_HOME` and the SDK's side-by-side r29 installation.
Use a fresh build root if the toolchain changes. The packager links the
libraries into one `liboptics_demo.so`, checks the NativeActivity entry
point, aligns the APK for 16 KiB pages and verifies its debug signature.
Keep the disposable `build-android/debug.keystore` local. Both variants
share the same application ID and signing key within one build root.

The demo has an animated orbit, a bilingual label, an editable name and
a rotation button. Tap the field to open the keyboard and Done to dismiss it.
Touch and drag to move the light. Tap the top-left icon or press R to
request a quarter turn when the editor is unfocused. To test without fonts, UI
or the app shell, use the same commands with the Canvas build.

```sh
python3 tools/android/build.py build-android --canvas
adb install -r build-android/canvas/optics.apk
adb shell am start -W -n org.optics.demo/android.app.NativeActivity
```

## Verify presentation and recovery

Download the Android binaries from a
[Khronos validation layer release](https://github.com/KhronosGroup/Vulkan-ValidationLayers/releases)
and extract the arm64-v8a library. For a local validation build, pass its
path to the packager. Leave the layer out of distributable builds.

```sh
python3 tools/android/build.py build-android \
    --validation-layer /path/to/arm64-v8a/libVkLayer_khronos_validation.so
adb install -r build-android/ui/optics.apk
python3 -B tools/android/smoke.py --apk build-android/ui/optics.apk \
    --cycles 10 --require-validation --pixels --keyboard \
    --services --process-restart --soak-seconds 60 --report build-android/device.json
```

The `--apk` option checks the installed package digest before sending
input and again before reporting success. Select one unlocked test device
with `ANDROID_SERIAL` if necessary. Use the example built from this checkout.
Keep the demo fullscreen and allow it to change orientation. The debug
example keeps the screen on while visible. The script restarts only the
demo, alternates touch and R with `--keyboard`, presses Home and
relaunches it. It never locks the phone or changes rotation settings.
`--pixels` requires Pillow and checks the upright marker and background
in memory after launch, rotation and resume. The test also checks the
process, device creation count, orientation, surface destruction, first
presentation, repeated swapchain recreation and error-level log messages.
It expects the OS to destroy the window on Home and retain the process.
A device that keeps the window alive needs a separate window-loss test.

Use `--services` with the debug UI package only. Android instrumentation
exercises the virtual node provider, focus and button activation. It sends
Chinese text, a supplementary Unicode character, composition, deletion and
selection through InputConnection. Closing and reopening the connection
verifies that the native field supplied the final text. A debug-only link
wrapper reports one synthetic native surface loss and one synthetic device
loss after real presents. The test checks the device and surface creation
counts and requires successful presentation after each recovery. The
expected injected device loss is isolated from the normal loop's log.

`--process-restart` uses `am kill` on the background demo after Home,
returns to its existing task, and checks the saved rotation count under a
new PID. `--soak-seconds` checks that the visible scene changes and samples
process proportional set size (PSS). It writes random `OpticsSoak`
checkpoints with the device's `log` command and uses `logcat -T` and
`-e` to detect gaps as older log entries expire. It never clears logcat.
The JSON report contains the APK
hash, model, page size, GPU, driver, checks run, transitions and memory
samples. A short run cannot establish a
thermal or memory baseline. Use the same procedure without `--services` for
Canvas. Omit `--require-validation` when the layer is absent.

Look for `validation=on` and `first present` in the application's log.

```sh
adb logcat -d --pid="$(adb shell pidof org.optics.demo)" -v brief Optics:V vulkan:V '*:S'
```

For release testing, record the device, GPU, OS and driver, check the
text and touch target in both orientations and separately test lock and
unlock on a device you can unlock. Check for GPU validation errors and
long-running thermal or memory regressions independently.

## Test both examples together

From a Linux Git checkout with Pillow, select one dedicated phone and give
each run a new report path. The following short run rebuilds the SDK and
both demos, runs all native tests, then installs validation and locally
test-signed release copies of Canvas and UI in sequence.

```sh
python3 -B tools/android/qualify.py build-android \
    --validation-layer /path/to/arm64-v8a/libVkLayer_khronos_validation.so \
    --cycles 2 --soak-seconds 10 --report build-android/first-run.json
```

The runner stops only `org.optics.demo` between tests. It leaves the UI
release copy installed. Unsigned release artifacts stay under `release/`.
The report records package hashes and measurements after all checks pass.
Omit the cycle and duration options for ten cycles per variant and a
60-second UI animation sample.

## Run native tests on a device

Build with tests enabled in a separate directory. Select one device using
`ANDROID_SERIAL` if more than one is connected.

```sh
python3 -B tools/android/cross.py > /tmp/optics-android.ini
meson setup build-android/check-sdk --cross-file /tmp/optics-android.ini \
    --buildtype=release -Dtests=true -Dtext=true
meson compile -C build-android/check-sdk
python3 -B tools/android/check_sdk.py build-android/check-sdk
meson test -C build-android/check-sdk --suite android --print-errorlogs
```

The SDK check stages a temporary installation and links a C23 consumer
using only its pkg-config metadata and the NDK. Use it with the full shared
build. To keep a copy, run `meson install -C build-android/check-sdk
--skip-subprojects --destdir "$PWD/build-android/sdk"`. The default prefix
under the staging directory is `usr/local`. Each Optics shared library
depends only on Android system libraries and the other required Optics
libraries. The private font archives are linked into `liboptics_text.so`.

The test runner uses a temporary directory under `/data/local/tmp` per test.
It stages the executable and Optics libraries, requires a working GPU,
treats skipped tests as failures and removes the directory afterwards.
It does not install an APK. Tests include GPU rendering against the CPU
reference, compute readback, depth formats, deferred resource destruction,
glyph atlas retirement, text editing and the headless app driver.
Omit `-Dtext=true` and the five-library SDK check to exercise gfx and window
alone. Standalone executables use the NDK system font iterator. In an
Android application the framework
font matcher supplies system styling and fallback.

## Prepare release artifacts

```sh
python3 -B tools/android/build.py build-android --release
python3 -B tools/android/build.py build-android --release --canvas
```

Use `build-android/release/{ui,canvas}/optics-unsigned.apk` for external
signing. The release build rejects `--validation-layer`, has no test runner
or recovery injection hooks and never signs with the debug key. The
packager checks the min and target SDK, native dependencies and exports,
DEX contents and 16 KiB alignment. Archive the matching unstripped
`examples/android/liboptics_demo.so` under each build directory for crash
symbolication. The application owner supplies versioning, identity and
signing credentials. Verify the signed artifact with `apksigner verify`
and repeat the lifecycle checks on your release test devices.

For a short pacing sample on a signed release build, use a device that
exposes the demo's buffer layer in SurfaceFlinger.

```sh
python3 -B tools/android/smoke.py --cycles 4 --pixels --keyboard \
    --process-restart --frame-times --report build-android/presentation.json
```

The probe finds the demo's layer, waits four seconds without capturing
screenshots and reads the recent [actual presentation timestamps](https://android.googlesource.com/platform/frameworks/native/+/refs/heads/main/services/surfaceflinger/FrameTracker.cpp).
It reports adjacent intervals and their nearest-rank percentiles in
nanoseconds. The history has limited capacity. Only fresh, contiguous
samples count. The probe fails when it cannot identify a unique layer or
obtain at least 30 intervals. This measures display cadence. Use a system
trace for GPU costs, input latency and sustained performance.

Combine `--frame-times` and `--soak-seconds 1800` for a 30-minute run.
Keep the phone awake. The report records 31 separate samples in
`presentation_windows`, with screenshots and PSS reads between windows.
`presentation` holds the final window. The reported display period and
intervals are in nanoseconds.

## Integrate the C libraries

For a host with its own event loop, build just the shared graphics library.

```sh
python3 tools/android/cross.py > /tmp/optics-android.ini
meson setup build-android-gfx --cross-file /tmp/optics-android.ini --buildtype=release
meson compile -C build-android-gfx optics_gfx
```

Omit the target name to build window as well. Enabling examples does
not change the installed library set. The cross file accepts `--ndk /path/to/ndk` and `--api 35`. Set
`-Dtext=true` at setup for all five libraries. Hosts using NDK
`native_app_glue` bind the looper in `android_main` before `optics_app_run`
or `optics_window_run`.

```c
optics_window_android_bind(&(optics_window_android_opts){.app = app});
```

From Rust (`#[cfg(target_os = "android")]`), use `optics_window::android`
(`BindOpts`, `SaveStateCallback`, `ContentRect`, `bind`, `unbind`,
`content_rect`) to bind the `android_app` pointer before calling
`optics_app::Application::run` and query upright visible content insets.

The binding copies the options and borrows the glue object until Activity
destruction. Run one Optics window at a time per process. The
[manifest](../../examples/android/AndroidManifest.xml) handles configuration
changes in a single Activity. To handle process recreation, validate and copy
`app->savedState` before entering the loop. The optional `save_state` callback
returns borrowed bytes and their size for the glue to copy. Keep this small,
versioned and free of secrets. Store durable application data separately.
Set `recover_device` only if the host can repeat its complete start and stop
sequence using application state alone. This permits one device restart
during a run. Window recreation on a healthy device needs no such opt-in.

For soft input and accessibility, compile the Java sources installed under
`share/optics/android/java` with the app, include the accompanying
`consumer-rules.pro` when shrinking, and use
`org.optics.window.OpticsActivity` or a subclass with your native library
metadata. The transparent View delegates layout, painting and text ownership
to C. It forwards system bars, display cutouts and keyboard insets. Its
editor works with UTF-16 on Android and UTF-8 byte offsets in the host.
Surrounding text is bounded to 4 KiB on each side of the caret. Password
fields suppress surrounding text. The provider exposes virtual roles,
labels, bounds, focus and activation. Editing through accessibility actions
and a full TalkBack workflow need separate qualification.

With a custom window loop, create the device once with
`presentation = OPTICS_GFX_NATIVE_SURFACE_ANDROID`. Chain an
`optics_gfx_surface_native_desc` of that kind to the surface descriptor.
Pass a live `ANativeWindow *` in `handle_a` and leave `handle_b` null.
Create a canvas for that surface. Follow the
[frame lifecycle](record-and-present-a-frame.md) and handle both acquire
and present results.

| Event or result | Action |
| --- | --- |
| Pause | Suspend frame production. Keep the window until the OS destroys it. |
| Window destruction | Stop submissions, join the presenter, wait for GPU work and release all canvas and surface references before returning. Keep the device and device resources. |
| New window | Create a new surface and canvas on the existing device. Invalidate prior damage. |
| `OPTICS_GFX_ERROR_TIMEOUT` | Retry frame acquisition later. For a zero-sized window, wait for the next size change. |
| `OPTICS_GFX_ERROR_SURFACE_LOST` | Resize the current surface when drawable and inspect the new surface info. |
| `OPTICS_GFX_ERROR_NATIVE_SURFACE_LOST` | Release the surface and recreate it for a valid native window. |
| `OPTICS_GFX_ERROR_DEVICE_LOST` | Stop using this device. Reinitialize the graphics context and rebuild its resources. |

Canvas pre-rotates the default window target. Custom GPU passes and damage
use physical buffer pixels. Use `optics_gfx_surface_transform` for upright
coordinates. The window layer supplies logical dimensions and the Android
density scale. For content insets, query `optics_window_android_content_rect`.
Shader binaries are embedded. Pass assets from `AAssetManager` as bytes to
the relevant API, for example `optics_text_register_font_family` for fonts.
The native host supports touch, hardware keys and text clipboard requests.
Touch contacts carry `OPTICS_WINDOW_POINTER_TOUCH` / `OPTICS_UI_POINTER_TOUCH`
modality so widgets suppress desktop hover and hover tooltips, and
`optics_ui_scroll_begin` supports direct touch drag and momentum fling
([ADR-0230](../adr/0230-touch-modality-scroll-physics-and-android-host-integration.md)).
`optics_window_a11y_prefs_query()` reads Android `Configuration.fontScale`,
`Settings.Global.animator_duration_scale`, and
`Settings.Secure.high_text_contrast_enabled`. Application navigation policy
(such as API 33+ `OnBackInvokedCallback` Predictive Back interception) belongs
in the embedder's `OpticsActivity` subclass, waking the Optics loop via
`optics_window_post_to_main_thread` (`Application::post`).
Stock NativeActivity omits the Java editor and virtual node provider.
See [ADR-0225](../adr/0225-android-native-vulkan.md) and
[ADR-0230](../adr/0230-touch-modality-scroll-physics-and-android-host-integration.md)
for the boundaries.
