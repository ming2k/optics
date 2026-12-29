/* Internal non-recursive mutex. Never installed. */
#ifndef OPTICS_GFX_CORE_PLATFORM_H
#define OPTICS_GFX_CORE_PLATFORM_H

#include <stdbool.h>

#if defined(__wasi__) && !defined(__wasm_atomics__)
#include <stdlib.h>

/* Single-threaded WASI cannot block on a peer. A second acquisition can
 * only be re-entry, including from a host callback. Fail at the violation
 * instead of silently permitting overlapping access to protected state. */
typedef struct optics_gfx_platform_mutex {
    bool held;
} optics_gfx_platform_mutex;

#define OPTICS_GFX_PLATFORM_MUTEX_INIT {.held = false}

static inline bool optics_gfx_platform_mutex_init(optics_gfx_platform_mutex *m) {
    m->held = false;
    return true;
}

static inline void optics_gfx_platform_mutex_destroy(optics_gfx_platform_mutex *m) {
    if (m->held)
        abort();
}

static inline void optics_gfx_platform_mutex_lock(optics_gfx_platform_mutex *m) {
    if (m->held)
        abort();
    m->held = true;
}

static inline void optics_gfx_platform_mutex_unlock(optics_gfx_platform_mutex *m) {
    if (!m->held)
        abort();
    m->held = false;
}

#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

typedef SRWLOCK optics_gfx_platform_mutex;

#define OPTICS_GFX_PLATFORM_MUTEX_INIT SRWLOCK_INIT

static inline bool optics_gfx_platform_mutex_init(optics_gfx_platform_mutex *m) {
    InitializeSRWLock(m);
    return true;
}

static inline void optics_gfx_platform_mutex_destroy(optics_gfx_platform_mutex *m) {
    (void)m; /* SRWLOCK owns no kernel resources. */
}

static inline void optics_gfx_platform_mutex_lock(optics_gfx_platform_mutex *m) {
    AcquireSRWLockExclusive(m);
}

static inline void optics_gfx_platform_mutex_unlock(optics_gfx_platform_mutex *m) {
    ReleaseSRWLockExclusive(m);
}

#else
#include <pthread.h>

typedef pthread_mutex_t optics_gfx_platform_mutex;

#define OPTICS_GFX_PLATFORM_MUTEX_INIT PTHREAD_MUTEX_INITIALIZER

static inline bool optics_gfx_platform_mutex_init(optics_gfx_platform_mutex *m) {
    return pthread_mutex_init(m, nullptr) == 0;
}

static inline void optics_gfx_platform_mutex_destroy(optics_gfx_platform_mutex *m) {
    pthread_mutex_destroy(m);
}

static inline void optics_gfx_platform_mutex_lock(optics_gfx_platform_mutex *m) {
    pthread_mutex_lock(m);
}

static inline void optics_gfx_platform_mutex_unlock(optics_gfx_platform_mutex *m) {
    pthread_mutex_unlock(m);
}
#endif

#endif /* OPTICS_GFX_CORE_PLATFORM_H */
