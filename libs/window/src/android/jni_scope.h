#ifndef OPTICS_WINDOW_ANDROID_JNI_SCOPE_H
#define OPTICS_WINDOW_ANDROID_JNI_SCOPE_H

#include <android/native_activity.h>
#include <stdbool.h>
#include <string.h>

/* JNI stores function addresses in an object-pointer slot. Copy the address
 * representation explicitly so strict C builds avoid a function/object cast. */
static inline JNINativeMethod android_jni_method(const char *name, const char *signature,
                                                 void (*entry)(void)) {
    JNINativeMethod method = {.name = name, .signature = signature};
    static_assert(sizeof entry == sizeof method.fnPtr, "JNI native method address width");
    memcpy(&method.fnPtr, &entry, sizeof entry);
    return method;
}

/* ANativeActivity.env belongs to the Java main thread. Each service running on
 * the native glue looper must obtain that thread's environment instead. Nested
 * scopes borrow the existing attachment and own only their local references. */
typedef struct android_jni_scope {
    JNIEnv *env;
    JavaVM *vm;
    bool attached;
} android_jni_scope;

static inline void android_jni_close(android_jni_scope *scope) {
    JNIEnv *env = scope->env;
    if (env) {
        if ((*env)->ExceptionCheck(env))
            (*env)->ExceptionClear(env);
        (*env)->PopLocalFrame(env, nullptr);
    }
    if (scope->attached)
        (*scope->vm)->DetachCurrentThread(scope->vm);
    *scope = (android_jni_scope){};
}

[[nodiscard]] static inline JNIEnv *android_jni_open(ANativeActivity *activity,
                                                     android_jni_scope *scope) {
    JavaVM *vm = activity->vm;
    *scope = (android_jni_scope){.vm = vm};
    void *raw = nullptr;
    jint result = (*vm)->GetEnv(vm, &raw, JNI_VERSION_1_6);
    JNIEnv *env = raw;
    if (result == JNI_EDETACHED) {
        if ((*vm)->AttachCurrentThread(vm, &env, nullptr) != JNI_OK)
            return nullptr;
        scope->attached = true;
    } else if (result != JNI_OK) {
        return nullptr;
    }
    if ((*env)->PushLocalFrame(env, 32) != JNI_OK) {
        (*env)->ExceptionClear(env);
        android_jni_close(scope);
        return nullptr;
    }
    scope->env = env;
    return env;
}

#endif /* OPTICS_WINDOW_ANDROID_JNI_SCOPE_H */
