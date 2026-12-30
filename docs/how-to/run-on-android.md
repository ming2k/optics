# Cross-compile Optics for Android

Set `ANDROID_HOME` to an SDK with NDK r29. The cross file targets
arm64-v8a, API 33 and Vulkan 1.3. From the Optics root:

```sh
python3 -B tools/android/cross.py > /tmp/optics-android.ini
meson setup build-android-sdk --cross-file /tmp/optics-android.ini -Dtext=true -Dtests=true
meson compile -C build-android-sdk
python3 -B tests/project/test_install_plan.py build-android-sdk
```

Use `-Dtext=false` for graphics only. The host supplies the native window
and manages its lifetime. For full application packaging, development
APKs and device qualification use the sibling Portico Android guide.
