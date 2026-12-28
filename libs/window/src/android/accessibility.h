#ifndef OPTICS_WINDOW_ANDROID_ACCESSIBILITY_H
#define OPTICS_WINDOW_ANDROID_ACCESSIBILITY_H

#include <android/native_activity.h>
#include <optics/window/host.h>

/* NativeActivity glue looper only. Shutdown uses optics_window_a11y_shutdown. */
void android_accessibility_init(ANativeActivity *activity);
void android_accessibility_update(const optics_window_ui_host *ui, float scale);

#endif
