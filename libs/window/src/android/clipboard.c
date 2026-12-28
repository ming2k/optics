#include "android/clipboard.h"
#include "android/jni_scope.h"
#include "ui_host.h"

/* A failed service call leaves a pending exception. Stop at that point and
 * clear it at the local-frame boundary. No clipboard data enters diagnostics. */
static jmethodID method(JNIEnv *env, jobject object, const char *name, const char *signature) {
    jclass cls = (*env)->GetObjectClass(env, object);
    return cls ? (*env)->GetMethodID(env, cls, name, signature) : nullptr;
}

static jobject call_object(JNIEnv *env, jobject object, const char *name, const char *signature,
                           const jvalue *args) {
    jmethodID id = method(env, object, name, signature);
    if (!id)
        return nullptr;
    jobject value = (*env)->CallObjectMethodA(env, object, id, args);
    return (*env)->ExceptionCheck(env) ? nullptr : value;
}

static jobject clipboard_manager(JNIEnv *env, ANativeActivity *activity) {
    jstring name = (*env)->NewStringUTF(env, "clipboard");
    if (!name)
        return nullptr;
    return call_object(env, activity->clazz, "getSystemService",
                       "(Ljava/lang/String;)Ljava/lang/Object;", &(jvalue){.l = name});
}

/* JNI's NewStringUTF/GetStringUTFChars use modified UTF-8. Only the ASCII
 * constants above and below use that encoding. Explicit byte arrays preserve
 * all Unicode scalars in the length-delimited text from the window seam. */
static void write_text(JNIEnv *env, jobject manager, const char *utf8, jsize length) {
    jbyteArray bytes = (*env)->NewByteArray(env, length);
    if (!bytes)
        return;
    (*env)->SetByteArrayRegion(env, bytes, 0, length, (const jbyte *)utf8);
    if ((*env)->ExceptionCheck(env))
        return;
    jstring charset = (*env)->NewStringUTF(env, "UTF-8");
    if (!charset)
        return;
    jclass string = (*env)->FindClass(env, "java/lang/String");
    if (!string)
        return;
    jmethodID init = (*env)->GetMethodID(env, string, "<init>", "([BLjava/lang/String;)V");
    if (!init)
        return;
    jobject text = (*env)->NewObject(env, string, init, bytes, charset);
    if ((*env)->ExceptionCheck(env) || !text)
        return;
    jclass data = (*env)->FindClass(env, "android/content/ClipData");
    if (!data)
        return;
    jmethodID plain = (*env)->GetStaticMethodID(
        env, data, "newPlainText",
        "(Ljava/lang/CharSequence;Ljava/lang/CharSequence;)Landroid/content/ClipData;");
    if (!plain)
        return;
    jobject clip = (*env)->CallStaticObjectMethod(env, data, plain, (jstring) nullptr, text);
    if ((*env)->ExceptionCheck(env) || !clip)
        return;
    jmethodID set = method(env, manager, "setPrimaryClip", "(Landroid/content/ClipData;)V");
    if (set)
        (*env)->CallVoidMethod(env, manager, set, clip);
}

static jbyteArray read_text(JNIEnv *env, jobject manager) {
    jobject clip =
        call_object(env, manager, "getPrimaryClip", "()Landroid/content/ClipData;", nullptr);
    if (!clip)
        return nullptr;
    jmethodID count = method(env, clip, "getItemCount", "()I");
    if (!count)
        return nullptr;
    const jint items = (*env)->CallIntMethod(env, clip, count);
    if ((*env)->ExceptionCheck(env) || items < 1)
        return nullptr;
    jobject item = call_object(env, clip, "getItemAt", "(I)Landroid/content/ClipData$Item;",
                               &(jvalue){.i = 0});
    if (!item)
        return nullptr;
    /* Read only text stored in the item. Never resolve a URI or an intent. */
    jobject chars = call_object(env, item, "getText", "()Ljava/lang/CharSequence;", nullptr);
    if (!chars)
        return nullptr;
    jobject text = call_object(env, chars, "toString", "()Ljava/lang/String;", nullptr);
    if (!text)
        return nullptr;
    jstring charset = (*env)->NewStringUTF(env, "UTF-8");
    if (!charset)
        return nullptr;
    return call_object(env, text, "getBytes", "(Ljava/lang/String;)[B", &(jvalue){.l = charset});
}

static void set_text(const char *utf8, size_t len, void *user) {
    android_clipboard *clipboard = user;
    if (!clipboard->allow || !utf8 || !len || len > INT32_MAX)
        return;
    android_jni_scope scope;
    JNIEnv *env = android_jni_open(clipboard->activity, &scope);
    if (!env)
        return;
    jobject manager = clipboard_manager(env, clipboard->activity);
    if (manager)
        write_text(env, manager, utf8, (jsize)len);
    android_jni_close(&scope);
}

static void request_text(void *user) {
    android_clipboard *clipboard = user;
    if (clipboard->allow)
        clipboard->pending = true;
}

optics_window_ui_services android_clipboard_services(android_clipboard *clipboard,
                                                     ANativeActivity *activity) {
    *clipboard = (android_clipboard){.activity = activity};
    return (optics_window_ui_services){
        .clipboard_set_text = set_text,
        .clipboard_request_text = request_text,
        .user = clipboard,
    };
}

bool android_clipboard_deliver(android_clipboard *clipboard, const optics_window_ui_host *ui) {
    const bool requested = clipboard->allow && clipboard->pending;
    clipboard->allow = false;
    clipboard->pending = false;
    if (!requested || !ui || !ui->paste)
        return false;

    android_jni_scope scope;
    JNIEnv *env = android_jni_open(clipboard->activity, &scope);
    if (!env)
        return false;
    jobject manager = clipboard_manager(env, clipboard->activity);
    jbyteArray bytes = manager ? read_text(env, manager) : nullptr;
    const jsize length = bytes ? (*env)->GetArrayLength(env, bytes) : 0;
    jbyte *data = length > 0 ? (*env)->GetByteArrayElements(env, bytes, nullptr) : nullptr;
    const bool delivered = data != nullptr;
    if (delivered) {
        optics_window__ui_paste(ui, (const char *)data, (size_t)length);
        (*env)->ReleaseByteArrayElements(env, bytes, data, JNI_ABORT);
    }
    android_jni_close(&scope);
    return delivered;
}
