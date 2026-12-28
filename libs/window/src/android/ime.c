#include "android/ime.h"
#include "android/ime_edit.h"
#include "android/jni_scope.h"
#include "android/services.h"
#include "platform_wakeup.h"

#include <android/keycodes.h>
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>

/* Keep a bounded cursor-local context. Password fields never enter it. */
#define IME_CONTEXT_RADIUS 4096
#define IME_MAX_QUEUED 128
#define IME_MAX_INSERT (1024 * 1024)

typedef struct android_ime_state {
    ANativeActivity *activity;
    jobject editor;
    jmethodID update;
    uint64_t session, field_id;
    uint32_t revision;
    bool password, multiline, show, changed, clear;
    uint32_t origin, length, cursor, anchor;
    int left, top, bottom;
    char context[2 * IME_CONTEXT_RADIUS];
    android_ime_edit *head, *tail;
} android_ime_state;

static thread_local android_ime_state ime;
static _Atomic uint64_t next_session = 1;
static _Atomic unsigned queued, queued_bytes;

static void release_edit(android_ime_edit *e) {
    if (!e->selection) {
        /* Password commits carry no selection or surrounding context. */
        volatile char *bytes = e->bytes;
        for (uint32_t i = 0; i < e->length; ++i)
            bytes[i] = 0;
    }
    atomic_fetch_sub(&queued_bytes, e->length);
    free(e);
    atomic_fetch_sub(&queued, 1);
}

/* Runs on the glue looper. A closed field or destroyed activity never
 * receives an edit, even if a later activity has reused its address. */
static void receive(void *user) {
    android_ime_edit *e = user;
    if (!ime.session || ime.session != e->session || !android_services_wake()) {
        release_edit(e);
        return;
    }
    if (ime.tail)
        ime.tail->next = e;
    else
        ime.head = e;
    ime.tail = e;
}

/* Java main thread. Copy real UTF-8 (including supplementary characters)
 * before returning to InputConnection. No JNIEnv or View crosses threads. */
static jboolean JNICALL enqueue(JNIEnv *env, jclass cls, jlong session, jint revision, jint before,
                                jint after, jbyteArray insert, jbyteArray preedit, jint composing,
                                jint cursor, jint anchor, jint action) {
    (void)cls;
    if (!session || !insert || !preedit || before < 0 || after < 0 || composing < 0)
        return JNI_FALSE;
    const jsize n = (*env)->GetArrayLength(env, insert);
    jsize m = (*env)->GetArrayLength(env, preedit);
    if (n > IME_MAX_INSERT)
        return JNI_FALSE;
    if (m > OPTICS_WINDOW_PREEDIT_MAX)
        m = OPTICS_WINDOW_PREEDIT_MAX;
    if (atomic_fetch_add(&queued, 1) >= IME_MAX_QUEUED) {
        atomic_fetch_sub(&queued, 1);
        return JNI_FALSE;
    }
    if (atomic_fetch_add(&queued_bytes, (unsigned)n) > IME_MAX_INSERT - (unsigned)n) {
        atomic_fetch_sub(&queued_bytes, (unsigned)n);
        atomic_fetch_sub(&queued, 1);
        return JNI_FALSE;
    }
    android_ime_edit *e = calloc(1, sizeof(*e) + (size_t)n + (size_t)m + 2);
    if (!e) {
        atomic_fetch_sub(&queued_bytes, (unsigned)n);
        atomic_fetch_sub(&queued, 1);
        return JNI_FALSE;
    }
    e->session = (uint64_t)session;
    e->revision = (uint32_t)revision;
    e->before = (uint32_t)before;
    e->after = (uint32_t)after;
    e->length = (uint32_t)n;
    e->selection = cursor >= 0 && anchor >= 0;
    e->cursor = (uint32_t)cursor;
    e->anchor = (uint32_t)anchor;
    e->preedit_cursor = (uint32_t)composing;
    if (action == AKEYCODE_ENTER)
        e->key = OPTICS_WINDOW_KEY_RETURN;
    else if (action == AKEYCODE_DEL)
        e->key = OPTICS_WINDOW_KEY_BACKSPACE;
    else if (action == AKEYCODE_FORWARD_DEL)
        e->key = OPTICS_WINDOW_KEY_DELETE;
    if (n)
        (*env)->GetByteArrayRegion(env, insert, 0, n, (jbyte *)e->bytes);
    if (m && !(*env)->ExceptionCheck(env))
        (*env)->GetByteArrayRegion(env, preedit, 0, m, (jbyte *)(e->bytes + n + 1));
    if ((*env)->ExceptionCheck(env) || optics_window_platform_wakeup_post(receive, e) != 0) {
        release_edit(e);
        return JNI_FALSE;
    }
    return JNI_TRUE;
}

void android_ime_init(ANativeActivity *activity) {
    android_jni_scope scope;
    JNIEnv *env = android_jni_open(activity, &scope);
    if (!env)
        return;
    jclass owner = (*env)->GetObjectClass(env, activity->clazz);
    jfieldID field =
        owner ? (*env)->GetFieldID(env, owner, "opticsEditor", "Lorg/optics/window/OpticsEditor;")
              : nullptr;
    jobject editor = field ? (*env)->GetObjectField(env, activity->clazz, field) : nullptr;
    jclass cls = editor ? (*env)->GetObjectClass(env, editor) : nullptr;
    const JNINativeMethod method =
        android_jni_method("nativeEdit", "(JIII[B[BIIII)Z", (void (*)(void))enqueue);
    if (cls && (*env)->RegisterNatives(env, cls, &method, 1) == JNI_OK) {
        ime.update = (*env)->GetMethodID(env, cls, "update", "(JI[BIIIZZZIII)V");
        if (ime.update) {
            ime.editor = (*env)->NewGlobalRef(env, editor);
            ime.activity = activity;
        }
    }
    android_jni_close(&scope);
}

static void report(void) {
    android_jni_scope scope;
    JNIEnv *env = android_jni_open(ime.activity, &scope);
    if (!env)
        return;
    jbyteArray text = (*env)->NewByteArray(env, (jsize)ime.length);
    if (text && ime.length)
        (*env)->SetByteArrayRegion(env, text, 0, (jsize)ime.length, (const jbyte *)ime.context);
    if (text && !(*env)->ExceptionCheck(env)) {
        (*env)->CallVoidMethod(env, ime.editor, ime.update, (jlong)ime.session, (jint)ime.revision,
                               text, (jint)ime.cursor, (jint)ime.anchor, (jint)ime.origin,
                               ime.multiline, ime.password, ime.show, ime.left, ime.top,
                               ime.bottom);
        if (!(*env)->ExceptionCheck(env))
            ime.changed = ime.show = false;
    }
    android_jni_close(&scope);
}

static void close_session(bool hide) {
    if (!ime.session)
        return;
    while (ime.head) {
        android_ime_edit *e = ime.head;
        ime.head = e->next;
        release_edit(e);
    }
    ime = (android_ime_state){
        .editor = ime.editor, .update = ime.update, .activity = ime.activity, .clear = true};
    if (hide)
        report();
}

void android_ime_cancel(void) {
    close_session(true);
}

void android_ime_shutdown(void) {
    android_ime_cancel();
    if (ime.editor) {
        android_jni_scope scope;
        JNIEnv *env = android_jni_open(ime.activity, &scope);
        if (env) {
            (*env)->DeleteGlobalRef(env, ime.editor);
            android_jni_close(&scope);
        }
    }
    ime = (android_ime_state){};
}

void android_ime_request_show(void) {
    if (ime.session)
        ime.show = true;
}

void android_ime_update(const optics_window_text_context *text, float scale) {
    if (!ime.editor)
        return;
    if (!text || (!text->utf8 && !text->password)) {
        android_ime_cancel();
        return;
    }
    if (ime.field_id != text->field_id || ime.password != text->password ||
        ime.multiline != text->multiline)
        close_session(false); /* Switch editors without a hide/show race. */
    if (!ime.session) {
        ime.session = atomic_fetch_add(&next_session, 1);
        ime.field_id = text->field_id;
        ime.multiline = text->multiline;
        ime.password = text->password;
        ime.show = true;
    }
    const char *bytes = ime.password ? "" : text->utf8;
    const uint32_t len = ime.password ? 0 : text->len;
    const uint32_t cursor = (uint32_t)optics_window_utf8_floor_boundary(bytes, len, text->cursor);
    uint32_t origin = cursor > IME_CONTEXT_RADIUS ? cursor - IME_CONTEXT_RADIUS : 0;
    while (origin < cursor && ((unsigned char)bytes[origin] & 0xc0) == 0x80)
        ++origin;
    const uint32_t end = (uint32_t)optics_window_utf8_floor_boundary(
        bytes, len, (size_t)cursor + IME_CONTEXT_RADIUS);
    const uint32_t anchor =
        text->selection_anchor >= origin && text->selection_anchor <= end
            ? (uint32_t)optics_window_utf8_floor_boundary(bytes, len, text->selection_anchor)
            : cursor;
    const int x = (int)lroundf(text->caret.x * scale);
    const int y = (int)lroundf(text->caret.y * scale);
    const int bottom = (int)lroundf((text->caret.y + text->caret.h) * scale);
    if (!ime.show && !ime.changed && ime.left == x && ime.top == y && ime.bottom == bottom &&
        ime.origin == origin && ime.cursor == cursor - origin && ime.anchor == anchor - origin &&
        ime.length == end - origin && !memcmp(ime.context, bytes + origin, ime.length))
        return;
    ime.left = x;
    ime.top = y;
    ime.bottom = bottom;
    ime.origin = origin;
    ime.length = end - origin;
    ime.cursor = cursor - origin;
    ime.anchor = anchor - origin;
    memcpy(ime.context, bytes + origin, ime.length);
    ime.changed = true;
    report();
}

bool android_ime_drain(optics_window_accum *acc, optics_window_input *in) {
    if (ime.clear) {
        if (acc->preedit[0])
            optics_window_emit_preedit(acc, (optics_window_event_preedit){.utf8 = ""});
        /* A field switch ends composition even if the event filter drops
         * or rewrites the notification. Never transfer it to a new editor. */
        memset(acc->preedit, 0, sizeof acc->preedit);
        acc->preedit_cursor = acc->preedit_sel_lo = acc->preedit_sel_hi = 0;
        memset(in->preedit_utf8, 0, sizeof in->preedit_utf8);
        in->preedit_cursor = in->preedit_sel_lo = in->preedit_sel_hi = 0;
        ime.clear = false;
    }
    if (in->preedit_utf8[0])
        in->ime_field_id = ime.field_id;
    android_ime_edit *e = ime.head;
    if (!e)
        return false;
    if (android_ime_apply(e, acc, in, ime.field_id)) {
        ime.revision = e->revision;
        ime.changed = true;
        ime.head = e->next;
        if (!ime.head)
            ime.tail = nullptr;
        release_edit(e);
    }
    return ime.head != nullptr;
}
