#ifndef OPTICS_WINDOW_ANDROID_SERVICES_H
#define OPTICS_WINDOW_ANDROID_SERVICES_H

#include <stdbool.h>

/* Glue-looper callbacks only. Reject input delivered across a lifecycle
 * boundary and schedule a frame even if the UI was quiescent. */
[[nodiscard]] bool android_services_wake(void);

#endif
