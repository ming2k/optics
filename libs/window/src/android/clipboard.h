#ifndef OPTICS_WINDOW_ANDROID_CLIPBOARD_H
#define OPTICS_WINDOW_ANDROID_CLIPBOARD_H

#include <android/native_activity.h>
#include <optics/window/host.h>

/* Event-thread state. Allow clipboard operations only while building a
 * focused frame in response to user input. */
typedef struct android_clipboard {
    ANativeActivity *activity;
    bool allow;
    bool pending;
} android_clipboard;

[[nodiscard]] optics_window_ui_services android_clipboard_services(android_clipboard *clipboard,
                                                                   ANativeActivity *activity);

/* Close the gesture window after the UI frame. Deliver a requested paste
 * outside the frame and report whether the next frame has text to consume. */
[[nodiscard]] bool android_clipboard_deliver(android_clipboard *clipboard,
                                             const optics_window_ui_host *ui);

#endif /* OPTICS_WINDOW_ANDROID_CLIPBOARD_H */
