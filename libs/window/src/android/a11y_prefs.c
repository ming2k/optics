#include "android/a11y_prefs.h"
#include "a11y/a11y_prefs_internal.h"
#include "android/jni_scope.h"

#include <math.h>
#include <pthread.h>

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static optics_window_a11y_prefs g_cached = {.text_scale = 1.0f};
static bool g_initialized;
static optics_window_a11y_prefs_changed_fn g_host_cb;
static void *g_host_user;
static optics_window_a11y_prefs_changed_fn g_backend_cb;
static void *g_backend_user;

static float sanitize_text_scale(float raw) {
    if (!isfinite(raw) || raw <= 0.0f)
        return 1.0f;
    if (raw < 0.5f)
        return 0.5f;
    if (raw > 3.0f)
        return 3.0f;
    return raw;
}

static bool prefs_equal(optics_window_a11y_prefs a, optics_window_a11y_prefs b) {
    return a.reduced_motion == b.reduced_motion && a.high_contrast == b.high_contrast &&
           fabsf(a.text_scale - b.text_scale) < 1e-4f;
}

static optics_window_a11y_prefs read_activity_prefs(ANativeActivity *activity) {
    optics_window_a11y_prefs out = {.text_scale = 1.0f};
    if (!activity)
        return out;
    android_jni_scope scope;
    JNIEnv *env = android_jni_open(activity, &scope);
    if (!env)
        return out;

    /* Read Configuration.fontScale (Android sp / dp multiplier). */
    jclass act_cls = (*env)->GetObjectClass(env, activity->clazz);
    jmethodID get_res = act_cls ? (*env)->GetMethodID(env, act_cls, "getResources",
                                                      "()Landroid/content/res/Resources;")
                                : nullptr;
    jobject res = get_res ? (*env)->CallObjectMethod(env, activity->clazz, get_res) : nullptr;
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        res = nullptr;
    }
    if (res) {
        jclass res_cls = (*env)->GetObjectClass(env, res);
        jmethodID get_cfg = res_cls ? (*env)->GetMethodID(env, res_cls, "getConfiguration",
                                                          "()Landroid/content/res/Configuration;")
                                    : nullptr;
        jobject cfg = get_cfg ? (*env)->CallObjectMethod(env, res, get_cfg) : nullptr;
        if ((*env)->ExceptionCheck(env)) {
            (*env)->ExceptionClear(env);
            cfg = nullptr;
        }
        if (cfg) {
            jclass cfg_cls = (*env)->GetObjectClass(env, cfg);
            jfieldID fs_field =
                cfg_cls ? (*env)->GetFieldID(env, cfg_cls, "fontScale", "F") : nullptr;
            if (fs_field)
                out.text_scale = sanitize_text_scale((*env)->GetFloatField(env, cfg, fs_field));
            if ((*env)->ExceptionCheck(env))
                (*env)->ExceptionClear(env);
        }
    }

    /* Read Settings.Global.animator_duration_scale == 0 (reduced_motion) and
     * Settings.Secure.high_text_contrast_enabled != 0 (high_contrast). */
    jmethodID get_cr = act_cls ? (*env)->GetMethodID(env, act_cls, "getContentResolver",
                                                     "()Landroid/content/ContentResolver;")
                               : nullptr;
    jobject cr = get_cr ? (*env)->CallObjectMethod(env, activity->clazz, get_cr) : nullptr;
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        cr = nullptr;
    }
    if (cr) {
        jclass global_cls = (*env)->FindClass(env, "android/provider/Settings$Global");
        jmethodID get_float = global_cls
                                  ? (*env)->GetStaticMethodID(
                                        env, global_cls, "getFloat",
                                        "(Landroid/content/ContentResolver;Ljava/lang/String;F)F")
                                  : nullptr;
        if (get_float) {
            jstring key = (*env)->NewStringUTF(env, "animator_duration_scale");
            if (key) {
                const float anim_scale =
                    (*env)->CallStaticFloatMethod(env, global_cls, get_float, cr, key, 1.0f);
                if (!(*env)->ExceptionCheck(env) && isfinite(anim_scale) && anim_scale <= 0.0f)
                    out.reduced_motion = true;
            }
        }
        if ((*env)->ExceptionCheck(env))
            (*env)->ExceptionClear(env);

        jclass secure_cls = (*env)->FindClass(env, "android/provider/Settings$Secure");
        jmethodID get_int = secure_cls
                                ? (*env)->GetStaticMethodID(
                                      env, secure_cls, "getInt",
                                      "(Landroid/content/ContentResolver;Ljava/lang/String;I)I")
                                : nullptr;
        if (get_int) {
            jstring key = (*env)->NewStringUTF(env, "high_text_contrast_enabled");
            if (key) {
                const jint high_contrast =
                    (*env)->CallStaticIntMethod(env, secure_cls, get_int, cr, key, 0);
                if (!(*env)->ExceptionCheck(env) && high_contrast != 0)
                    out.high_contrast = true;
            }
        }
        if ((*env)->ExceptionCheck(env))
            (*env)->ExceptionClear(env);
    }

    android_jni_close(&scope);
    return out;
}

void android_a11y_prefs_sync(ANativeActivity *activity, bool notify) {
    const optics_window_a11y_prefs next = read_activity_prefs(activity);
    optics_window_a11y_prefs_changed_fn backend_cb = nullptr;
    void *backend_user = nullptr;
    optics_window_a11y_prefs_changed_fn host_cb = nullptr;
    void *host_user = nullptr;
    bool changed = false;

    pthread_mutex_lock(&g_mu);
    changed = !g_initialized || !prefs_equal(g_cached, next);
    g_cached = next;
    g_initialized = true;
    if (notify && changed) {
        backend_cb = g_backend_cb;
        backend_user = g_backend_user;
        host_cb = g_host_cb;
        host_user = g_host_user;
    }
    pthread_mutex_unlock(&g_mu);

    if (notify && changed) {
        if (backend_cb)
            backend_cb(&next, backend_user);
        if (host_cb)
            host_cb(&next, host_user);
    }
}

void android_a11y_prefs_reset(void) {
    pthread_mutex_lock(&g_mu);
    g_cached = (optics_window_a11y_prefs){.text_scale = 1.0f};
    g_initialized = false;
    g_backend_cb = nullptr;
    g_backend_user = nullptr;
    pthread_mutex_unlock(&g_mu);
}

OPTICS_WINDOW_API optics_window_a11y_prefs optics_window_a11y_prefs_query(void) {
    pthread_mutex_lock(&g_mu);
    const optics_window_a11y_prefs out =
        g_initialized ? g_cached : (optics_window_a11y_prefs){.text_scale = 1.0f};
    pthread_mutex_unlock(&g_mu);
    return out;
}

OPTICS_WINDOW_API int optics_window_a11y_prefs_watch(optics_window_a11y_prefs_changed_fn cb,
                                                     void *user) {
    if (!cb)
        return -1;
    pthread_mutex_lock(&g_mu);
    g_host_cb = cb;
    g_host_user = user;
    pthread_mutex_unlock(&g_mu);
    return 0;
}

OPTICS_WINDOW_API void optics_window_a11y_prefs_unwatch(void) {
    pthread_mutex_lock(&g_mu);
    g_host_cb = nullptr;
    g_host_user = nullptr;
    pthread_mutex_unlock(&g_mu);
}

int optics_window_a11y_prefs__watch_backend(optics_window_a11y_prefs_changed_fn cb, void *user) {
    if (!cb)
        return -1;
    pthread_mutex_lock(&g_mu);
    g_backend_cb = cb;
    g_backend_user = user;
    pthread_mutex_unlock(&g_mu);
    return 0;
}

void optics_window_a11y_prefs__unwatch_backend(void) {
    pthread_mutex_lock(&g_mu);
    g_backend_cb = nullptr;
    g_backend_user = nullptr;
    pthread_mutex_unlock(&g_mu);
}
