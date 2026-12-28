#ifndef OPTICS_WINDOW_ANDROID_PRESENTER_H
#define OPTICS_WINDOW_ANDROID_PRESENTER_H

#include "frame/frame_mailbox.h"

#include <android/looper.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>

/* One worker per live NativeWindow. Surface mutation and packet teardown
 * only happen after join, including on an out-of-date swapchain. */
typedef struct android_presenter {
    const optics_window_opts *opts;
    ALooper *looper;
    optics_gfx_device *device;
    optics_gfx_surface *surface;
    optics_gfx_canvas *canvas;
    optics_gfx_surface_info info;
    uint32_t generation;
    optics_window_present_state state;
    atomic_bool retry, presented;

    pthread_t thread;
    sem_t ready;
    bool threaded;
    atomic_bool stopping, notified;
    _Atomic(optics_gfx_result) error;
    optics_window_frame_mailbox mailbox;
} android_presenter;

void android_presenter_start(android_presenter *p);
void android_presenter_stop(android_presenter *p);
[[nodiscard]] optics_gfx_result
android_presenter_publish(android_presenter *p, const optics_window_frame_packet_desc *desc);
void android_log_failure(const char *stage, optics_gfx_result result);

#endif
