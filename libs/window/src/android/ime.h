#ifndef OPTICS_WINDOW_ANDROID_IME_H
#define OPTICS_WINDOW_ANDROID_IME_H

#include "input/platform_input.h"
#include <android/native_activity.h>

/* Native glue thread only. The stock NativeActivity has no editor and keeps
 * the hardware-key path. A Java connection never borrows native pointers. */
void android_ime_init(ANativeActivity *activity);
void android_ime_cancel(void);
void android_ime_shutdown(void);
void android_ime_request_show(void);
void android_ime_update(const optics_window_text_context *text, float scale);
/* Immediately after optics_window_input_drain. A true result schedules
 * another frame for the next ordered edit or UTF-8 commit fragment. */
[[nodiscard]] bool android_ime_drain(optics_window_accum *acc, optics_window_input *in);

#endif /* OPTICS_WINDOW_ANDROID_IME_H */
