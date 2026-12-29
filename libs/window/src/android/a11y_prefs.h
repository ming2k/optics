#ifndef OPTICS_WINDOW_ANDROID_A11Y_PREFS_H
#define OPTICS_WINDOW_ANDROID_A11Y_PREFS_H

#include <android/native_activity.h>

void android_a11y_prefs_sync(ANativeActivity *activity, bool notify);
void android_a11y_prefs_reset(void);

#endif
