#ifndef OPTICS_WINDOW_ANDROID_KEYBOARD_H
#define OPTICS_WINDOW_ANDROID_KEYBOARD_H

#include "android/jni_scope.h"
#include "input/platform_input.h"

/* Owned by the native input thread. The JNI frame keeps the class and
 * method IDs valid from the first hardware key until focus loss. */
typedef struct android_keyboard {
    android_jni_scope scope;
    jclass map_class;
    jmethodID load, get, combine;
    uint32_t accent;
} android_keyboard;

void optics_window_android_keyboard_reset(android_keyboard *keyboard);
[[nodiscard]] bool optics_window_android_key(android_keyboard *keyboard, optics_window_accum *input,
                                             ANativeActivity *activity, const AInputEvent *event);

#endif /* OPTICS_WINDOW_ANDROID_KEYBOARD_H */
