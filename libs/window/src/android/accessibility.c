/* Android accessibility. The native glue looper owns the UI host and both
 * tree buffers. Java callbacks post only value types through the wake queue. */
#include "android/accessibility.h"
#include "a11y/a11y_internal.h"
#include "android/accessibility_tree.h"
#include "android/jni_scope.h"
#include "android/services.h"
#include "platform_wakeup.h"

#include <stdatomic.h>

const bool optics_window_a11y_bridge_present = true;

typedef struct android_accessibility_bridge {
    ANativeActivity *activity;
    jfieldID field;
    jmethodID connect, publish;
    jlong token;
    bool enabled;
    float scale;
    const optics_window_ui_host *ui;
    android_accessibility_tree current, next;
} android_accessibility_bridge;

static thread_local android_accessibility_bridge bridge;
static atomic_uint_fast64_t next_token = 1;
static atomic_uint queued_actions;

typedef struct android_accessibility_request {
    jlong token;
    uint64_t id;
    uint32_t action;
} android_accessibility_request;

static void clear_trees(void) {
    free(bridge.current.data);
    free(bridge.next.data);
    bridge.current = bridge.next = (android_accessibility_tree){};
}

static void dispatch(void *arg) {
    const android_accessibility_request req = *(android_accessibility_request *)arg;
    free(arg);
    if (req.id)
        atomic_fetch_sub(&queued_actions, 1);
    if (!bridge.token || req.token != bridge.token)
        return;
    if (req.action == ANDROID_A11Y_ENABLE || req.action == ANDROID_A11Y_DISABLE) {
        bridge.enabled = req.action == ANDROID_A11Y_ENABLE;
        if (!bridge.enabled)
            clear_trees();
        else
            (void)android_services_wake();
        return;
    }
    const optics_window_ui_host *ui = bridge.ui;
    if (!bridge.enabled || !ui ||
        !android_accessibility_allows(&bridge.current, req.id, req.action) ||
        !android_services_wake())
        return;
    if (req.action == ANDROID_A11Y_CLICK && ui->a11y_activate)
        ui->a11y_activate(ui->user, req.id);
    else if (req.action == ANDROID_A11Y_FOCUS && ui->a11y_focus)
        ui->a11y_focus(ui->user, req.id);
}

static jboolean JNICALL request(JNIEnv *env, jobject self, jlong token, jlong id, jint action) {
    const bool gate = action == ANDROID_A11Y_ENABLE || action == ANDROID_A11Y_DISABLE;
    if (!token || gate != (id == 0) ||
        (!gate && action != ANDROID_A11Y_CLICK && action != ANDROID_A11Y_FOCUS))
        return JNI_FALSE;
    /* Keep an accessibility service from flooding a paused event loop.
     * Always allow the manager to deactivate the bridge. */
    constexpr unsigned max_queued = 128;
    if (!gate && atomic_fetch_add(&queued_actions, 1) >= max_queued) {
        atomic_fetch_sub(&queued_actions, 1);
        return JNI_FALSE;
    }
    android_accessibility_request *req = malloc(sizeof *req);
    if (req) {
        *req = (android_accessibility_request){token, (uint64_t)id, (uint32_t)action};
        if (!optics_window_platform_wakeup_post(dispatch, req))
            return JNI_TRUE;
        free(req);
    }
    if (!gate)
        atomic_fetch_sub(&queued_actions, 1);
    return JNI_FALSE;
}

static jobject component(JNIEnv *env) {
    return (*env)->GetObjectField(env, bridge.activity->clazz, bridge.field);
}

void android_accessibility_init(ANativeActivity *activity) {
    if (!activity || bridge.token)
        return;
    android_jni_scope scope;
    JNIEnv *env = android_jni_open(activity, &scope);
    if (!env)
        return;
    bridge.activity = activity;
    bridge.scale = 1;
    jclass cls = (*env)->GetObjectClass(env, activity->clazz);
    if (cls)
        bridge.field = (*env)->GetFieldID(env, cls, "opticsAccessibility",
                                          "Lorg/optics/window/OpticsAccessibility;");
    jobject object = bridge.field ? component(env) : nullptr;
    cls = object ? (*env)->GetObjectClass(env, object) : nullptr;
    if (cls)
        bridge.connect = (*env)->GetMethodID(env, cls, "connect", "(J)V");
    if (bridge.connect)
        bridge.publish = (*env)->GetMethodID(env, cls, "publish", "(J[B)V");
    const JNINativeMethod method = android_jni_method("request", "(JJI)Z", (void (*)(void))request);
    if (bridge.publish && (*env)->RegisterNatives(env, cls, &method, 1) == JNI_OK) {
        bridge.token = (jlong)atomic_fetch_add(&next_token, 1);
        (*env)->CallVoidMethod(env, object, bridge.connect, bridge.token);
        if ((*env)->ExceptionCheck(env))
            bridge.token = 0;
    }
    if (!bridge.token)
        bridge = (android_accessibility_bridge){};
    android_jni_close(&scope);
}

OPTICS_WINDOW_API int optics_window_a11y_init(void) {
    return bridge.token ? 0 : -1;
}

OPTICS_WINDOW_API bool optics_window_a11y_is_active(void) {
    return bridge.enabled;
}

static bool publish(const android_accessibility_tree *tree) {
    android_jni_scope scope;
    JNIEnv *env = android_jni_open(bridge.activity, &scope);
    if (!env)
        return false;
    jobject object = component(env);
    const jsize size = (jsize)tree->size;
    jbyteArray bytes = object ? (*env)->NewByteArray(env, size) : nullptr;
    if (bytes && size)
        (*env)->SetByteArrayRegion(env, bytes, 0, size, (const jbyte *)tree->data);
    if (bytes && !(*env)->ExceptionCheck(env))
        (*env)->CallVoidMethod(env, object, bridge.publish, bridge.token, bytes);
    const bool ok = bytes && !(*env)->ExceptionCheck(env);
    android_jni_close(&scope);
    return ok;
}

OPTICS_WINDOW_API int optics_window_a11y_update(const optics_window_ui_host *ui) {
    /* A stale provider tree can still advertise actions on nodes the host
     * just disabled or removed. Resume dispatch only once this walk matches
     * the published tree, including after a failed JNI call. */
    bridge.ui = nullptr;
    if (!bridge.enabled || !ui || !ui->a11y_walk)
        return -1;
    android_accessibility_tree *tree = &bridge.next;
    tree->scale = bridge.scale;
    tree->size = 0;
    tree->failed = false;
    tree->focus = ui->a11y_focus != nullptr;
    tree->click = ui->a11y_activate != nullptr;
    ui->a11y_walk(ui->user, android_accessibility_visit, tree);
    if (tree->failed)
        return -1;
    if (bridge.current.size != tree->size ||
        (tree->size && memcmp(bridge.current.data, tree->data, tree->size))) {
        if (!publish(tree))
            return -1;
        const android_accessibility_tree old = bridge.current;
        bridge.current = *tree;
        bridge.next = old;
    }
    bridge.ui = ui;
    return 0;
}

void android_accessibility_update(const optics_window_ui_host *ui, float scale) {
    /* Device recovery can replace the UI while keeping the Activity. */
    if (!ui) {
        bridge.ui = nullptr;
        if (bridge.enabled && bridge.current.size)
            (void)publish(&(android_accessibility_tree){});
        clear_trees();
        return;
    }
    bridge.scale = scale > 0 && isfinite(scale) ? scale : 1;
    (void)optics_window_a11y_update(ui);
}

OPTICS_WINDOW_API void optics_window_a11y_shutdown(void) {
    if (!bridge.token)
        return;
    bridge.token = 0;
    android_jni_scope scope;
    JNIEnv *env = android_jni_open(bridge.activity, &scope);
    if (env) {
        jobject object = component(env);
        if (object)
            (*env)->CallVoidMethod(env, object, bridge.connect, (jlong)0);
        android_jni_close(&scope);
    }
    clear_trees();
    bridge = (android_accessibility_bridge){};
}

int optics_window_a11y__fd(void) {
    return -1;
}
short optics_window_a11y__poll_events(void) {
    return 0;
}
void optics_window_a11y__pump(void) {}
