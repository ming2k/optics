/* Drive the actual Android bridges from their registered JNI callbacks.
 * Fake only the framework boundary. The wake queue, UI-host dispatch, UTF-8
 * conversion, session checks and cancellation paths are production code. */
#include "android/accessibility.h"
#include "android/accessibility_tree.h"
#include "android/clipboard.h"
#include "android/ime.h"
#include "android/jni_scope.h"
#include "android/services.h"
#include "input/event_internal.h"
#include "optics_test.h"
#include "platform_wakeup.h"

#include <stdarg.h>

typedef jboolean (*edit_fn)(JNIEnv *, jclass, jlong, jint, jint, jint, jbyteArray, jbyteArray, jint,
                            jint, jint, jint);
typedef jboolean (*action_fn)(JNIEnv *, jobject, jlong, jlong, jint);
static edit_fn edit;
static action_fn action;

static struct {
    bool attached, exception, fail_push, missing_field, fail_call, focused, uri_only;
    int frames, attaches, globals, kicks, walks, publishes, edits, reads, pastes, writes;
    jlong session, token;
    jint cursor, anchor, origin;
    bool password;
    uint64_t clicked, focused_node;
    uint32_t flags;
    jbyte buffer[8192];
    struct fake_bytes bytes;
} state;

static JNIEnv env;
static char component;
static jbyte clip[] = {'A', -16, -97, -104, -128}; /* A + U+1F600 */
static struct fake_bytes clipboard = {.len = sizeof clip, .data = clip};

static jint get_env(JavaVM *vm, void **out, jint version) {
    *out = state.attached ? &env : nullptr;
    return state.attached ? JNI_OK : JNI_EDETACHED;
}
static jint attach(JavaVM *vm, JNIEnv **out, void *args) {
    OT_REQUIRE(!state.attached);
    state.attached = true;
    ++state.attaches;
    *out = &env;
    return JNI_OK;
}
static jint detach(JavaVM *vm) {
    OT_REQUIRE(state.attached && !state.exception && !state.frames);
    state.attached = false;
    return JNI_OK;
}
static jint push(JNIEnv *e, jint n) {
    if (state.fail_push) {
        state.exception = true;
        return -1;
    }
    ++state.frames;
    return JNI_OK;
}
static jobject pop(JNIEnv *e, jobject object) {
    OT_REQUIRE(state.frames > 0 && !state.exception);
    --state.frames;
    return object;
}
static jboolean exception(JNIEnv *e) {
    return state.exception;
}
static void clear(JNIEnv *e) {
    state.exception = false;
}
static jobject retain(JNIEnv *e, jobject object) {
    ++state.globals;
    return object;
}
static void release(JNIEnv *e, jobject object) {
    --state.globals;
}
static jclass get_class(JNIEnv *e, jobject object) {
    OT_REQUIRE(object && !state.exception);
    return object;
}
static jfieldID field(JNIEnv *e, jclass type, const char *name, const char *sig) {
    if (state.missing_field) {
        state.exception = true;
        return nullptr;
    }
    return name;
}
static jobject get_field(JNIEnv *e, jobject object, jfieldID id) {
    return &component;
}
static jmethodID method(JNIEnv *e, jclass type, const char *name, const char *sig) {
    return name;
}
static jint register_methods(JNIEnv *e, jclass cls, const JNINativeMethod *methods, jint count) {
    OT_REQUIRE(count == 1);
    if (!strcmp(methods->name, "nativeEdit")) {
        OT_REQUIRE(!strcmp(methods->signature, "(JIII[B[BIIII)Z"));
        memcpy(&edit, &methods->fnPtr, sizeof edit);
    } else {
        OT_REQUIRE(!strcmp(methods->name, "request") && !strcmp(methods->signature, "(JJI)Z"));
        memcpy(&action, &methods->fnPtr, sizeof action);
    }
    return JNI_OK;
}
static jbyteArray bytes(JNIEnv *e, jsize n) {
    OT_REQUIRE(n >= 0 && (size_t)n <= sizeof state.buffer);
    state.bytes = (struct fake_bytes){.len = n, .data = state.buffer};
    return &state.bytes;
}
static jsize length(JNIEnv *e, jbyteArray a) {
    return a->len;
}
static void set_region(JNIEnv *e, jbyteArray a, jsize start, jsize n, const jbyte *src) {
    OT_REQUIRE(start == 0 && n <= a->len);
    memcpy(a->data, src, (size_t)n);
}
static void get_region(JNIEnv *e, jbyteArray a, jsize start, jsize n, jbyte *out) {
    OT_REQUIRE(start == 0 && n <= a->len);
    memcpy(out, a->data, (size_t)n);
}
static void call_void(JNIEnv *e, jobject object, jmethodID method_id, ...) {
    if (state.fail_call) {
        state.exception = true;
        return;
    }
    va_list args;
    va_start(args, method_id);
    if (!strcmp(method_id, "connect")) {
        state.token = va_arg(args, jlong);
    } else if (!strcmp(method_id, "setPrimaryClip")) {
        ++state.writes;
    } else if (!strcmp(method_id, "publish")) {
        OT_REQUIRE(va_arg(args, jlong) == state.token);
        OT_REQUIRE(va_arg(args, jbyteArray) == &state.bytes);
        ++state.publishes;
    } else {
        OT_REQUIRE(!strcmp(method_id, "update"));
        state.session = va_arg(args, jlong);
        (void)va_arg(args, jint); /* acknowledged revision */
        OT_REQUIRE(va_arg(args, jbyteArray) == &state.bytes);
        state.cursor = va_arg(args, jint);
        state.anchor = va_arg(args, jint);
        state.origin = va_arg(args, jint);
        (void)va_arg(args, int); /* multiline */
        state.password = va_arg(args, int) != 0;
        ++state.edits;
    }
    va_end(args);
}
static jstring string_utf(JNIEnv *e, const char *s) {
    OT_REQUIRE(!strcmp(s, "clipboard") || !strcmp(s, "UTF-8"));
    return &component;
}
static jclass find_class(JNIEnv *e, const char *name) {
    OT_REQUIRE(!strcmp(name, "java/lang/String") || !strcmp(name, "android/content/ClipData"));
    return &component;
}
static jobject construct(JNIEnv *e, jclass type, jmethodID id, ...) {
    OT_REQUIRE(!strcmp(id, "<init>") || !strcmp(id, "newPlainText"));
    return &component;
}
static jobject call_object(JNIEnv *e, jobject object, jmethodID id, const jvalue *args) {
    if (!strcmp(id, "getPrimaryClip")) {
        ++state.reads;
        if (state.fail_call) {
            state.exception = true;
            return nullptr;
        }
    } else if (!strcmp(id, "getText")) {
        if (state.uri_only)
            return nullptr;
    } else if (!strcmp(id, "getBytes")) {
        return &clipboard;
    } else {
        OT_REQUIRE(!strcmp(id, "getSystemService") || !strcmp(id, "getItemAt") ||
                   !strcmp(id, "toString"));
    }
    return &component;
}
static jint item_count(JNIEnv *e, jobject object, jmethodID id, ...) {
    OT_REQUIRE(!strcmp(id, "getItemCount"));
    return 1;
}
static jbyte *elements(JNIEnv *e, jbyteArray array, jboolean *copy) {
    return array->data;
}
static void release_elements(JNIEnv *e, jbyteArray array, jbyte *data, jint mode) {
    OT_EXPECT(mode == JNI_ABORT && data == array->data);
}

static const struct test_env calls = {
    .PushLocalFrame = push,
    .PopLocalFrame = pop,
    .ExceptionCheck = exception,
    .ExceptionClear = clear,
    .NewGlobalRef = retain,
    .DeleteGlobalRef = release,
    .GetObjectClass = get_class,
    .GetFieldID = field,
    .GetObjectField = get_field,
    .FindClass = find_class,
    .GetStaticMethodID = method,
    .NewObject = construct,
    .CallStaticObjectMethod = construct,
    .GetMethodID = method,
    .RegisterNatives = register_methods,
    .NewByteArray = bytes,
    .SetByteArrayRegion = set_region,
    .GetByteArrayRegion = get_region,
    .CallVoidMethod = call_void,
    .GetArrayLength = length,
    .NewStringUTF = string_utf,
    .CallObjectMethodA = call_object,
    .CallIntMethod = item_count,
    .GetByteArrayElements = elements,
    .ReleaseByteArrayElements = release_elements,
};
static const struct test_vm vm_calls = {
    .GetEnv = get_env, .AttachCurrentThread = attach, .DetachCurrentThread = detach};
static JavaVM vm = &vm_calls;
static ANativeActivity activity = {.vm = &vm, .clazz = &component};

static void kick(void *user) {
    ++state.kicks;
}
bool android_services_wake(void) {
    return state.focused;
}
static void walk(void *user, optics_window_a11y_visit_fn visit, void *context) {
    ++state.walks;
    const optics_window_semantics s = {
        .role = OPTICS_WINDOW_ROLE_BUTTON, .name = "Go", .flags = state.flags};
    visit(&s, (optics_gfx_rect){1, 2, 3, 4}, 42, 0, context);
}
static void click(void *user, optics_window_node_id id) {
    state.clicked = id;
}
static void focus(void *user, optics_window_node_id id) {
    state.focused_node = id;
}
static void paste(void *user, const char *utf8, size_t len) {
    OT_REQUIRE(len == sizeof clip);
    OT_EXPECT_MEM_EQ(utf8, clip, len);
    ++state.pastes;
}
static const optics_window_ui_host ui = {
    .a11y_walk = walk, .a11y_activate = click, .a11y_focus = focus, .paste = paste};

static void test_attachment(void) {
    state.fail_push = true;
    android_jni_scope outer, inner;
    OT_EXPECT(!android_jni_open(&activity, &outer));
    OT_EXPECT(!state.exception && !state.attached && !state.frames);
    state.fail_push = false;
    OT_REQUIRE(android_jni_open(&activity, &outer));
    OT_REQUIRE(android_jni_open(&activity, &inner));
    OT_EXPECT(state.frames == 2 && outer.attached && !inner.attached);
    android_jni_close(&inner);
    OT_EXPECT(state.attached && state.frames == 1);
    android_jni_close(&outer);
    OT_EXPECT(!state.attached);

    /* A stock NativeActivity has neither Java component. */
    state.missing_field = true;
    android_accessibility_init(&activity);
    android_ime_init(&activity);
    OT_EXPECT(optics_window_a11y_init() == -1 && !action && !edit);
    OT_EXPECT(!state.exception && !state.attached && !state.frames && !state.globals);
    state.missing_field = false;
}

static void test_accessibility(void) {
    android_accessibility_init(&activity);
    OT_REQUIRE(optics_window_a11y_init() == 0 && action && state.token);
    const jlong token = state.token;
    const int attaches = state.attaches;
    android_accessibility_update(&ui, 2);
    OT_EXPECT(!state.walks && state.attaches == attaches);
    OT_EXPECT(!action(&env, nullptr, token, 42, ANDROID_A11Y_ENABLE));
    OT_EXPECT(!action(&env, nullptr, token, 42, ANDROID_A11Y_CLICK | ANDROID_A11Y_FOCUS));
    OT_REQUIRE(action(&env, nullptr, token, 0, ANDROID_A11Y_ENABLE));
    OT_EXPECT(!optics_window_a11y_is_active() && state.kicks == 1);
    optics_window_platform_wakeup_drain();
    OT_EXPECT(optics_window_a11y_is_active());
    android_accessibility_update(&ui, 2);
    android_accessibility_update(&ui, 2);
    OT_EXPECT(state.walks == 2 && state.publishes == 1);
    android_accessibility_update(&ui, 3);
    OT_EXPECT(state.publishes == 2);
    OT_REQUIRE(action(&env, nullptr, token, 42, ANDROID_A11Y_CLICK));
    OT_REQUIRE(action(&env, nullptr, token, 42, ANDROID_A11Y_FOCUS));
    OT_EXPECT(!state.clicked && !state.focused_node);
    optics_window_platform_wakeup_drain();
    OT_EXPECT(state.clicked == 42 && state.focused_node == 42);
    state.clicked = 0;

    /* A queued click must never hit a newly disabled node, even if Java
     * could not receive the replacement tree and still shows it enabled. */
    OT_REQUIRE(action(&env, nullptr, token, 42, ANDROID_A11Y_CLICK));
    state.flags = OPTICS_WINDOW_A11Y_DISABLED;
    state.fail_call = true;
    OT_EXPECT(optics_window_a11y_update(&ui) == -1);
    optics_window_platform_wakeup_drain();
    OT_EXPECT(!state.clicked && !state.exception);
    state.fail_call = false;
    OT_EXPECT(optics_window_a11y_update(&ui) == 0 && state.publishes == 3);
    state.flags = 0;
    android_accessibility_update(&ui, 2);

    state.focused = false;
    OT_REQUIRE(action(&env, nullptr, token, 42, ANDROID_A11Y_CLICK));
    optics_window_platform_wakeup_drain();
    OT_EXPECT(!state.clicked);
    state.focused = true;
    OT_REQUIRE(action(&env, nullptr, token, 42, ANDROID_A11Y_CLICK));
    android_accessibility_update(nullptr, 1); /* Device restart. */
    optics_window_platform_wakeup_drain();
    OT_EXPECT(!state.clicked && !state.bytes.len);

    /* Queue limits never prevent disabling the service. */
    for (int i = 0; i < 128; ++i)
        OT_REQUIRE(action(&env, nullptr, token, 42, ANDROID_A11Y_CLICK));
    OT_EXPECT(!action(&env, nullptr, token, 42, ANDROID_A11Y_CLICK));
    OT_REQUIRE(action(&env, nullptr, token, 0, ANDROID_A11Y_DISABLE));
    optics_window_platform_wakeup_drain();
    OT_EXPECT(!optics_window_a11y_is_active() && !state.clicked);
    optics_window_a11y_shutdown();
    android_accessibility_init(&activity);
    OT_REQUIRE(state.token && state.token != token);
    OT_REQUIRE(action(&env, nullptr, token, 0, ANDROID_A11Y_ENABLE));
    optics_window_platform_wakeup_drain();
    OT_EXPECT(!optics_window_a11y_is_active());
    optics_window_a11y_shutdown();
}

static optics_window_event_disposition filter_preedit(optics_window_event *ev, void *user) {
    return ev->type == OPTICS_WINDOW_EVENT_PREEDIT ? OPTICS_WINDOW_EVENT_DROP
                                                   : OPTICS_WINDOW_EVENT_PASS;
}

static void test_ime(void) {
    android_ime_init(&activity);
    OT_REQUIRE(edit && state.globals == 1);
    char text[9000];
    memset(text, 'a', sizeof text);
    /* Both window edges fall in the middle of a UTF-8 scalar. */
    memcpy(text + 1, "😀", 4);
    memcpy(text + 8193, "😀", 4);
    optics_window_text_context field_text = {
        .field_id = 77, .utf8 = text, .len = sizeof text, .cursor = 4099, .selection_anchor = 0};
    android_ime_update(&field_text, 2);
    OT_REQUIRE(state.session && state.edits == 1);
    const jlong session = state.session;
    OT_EXPECT(state.origin == 5 && state.cursor == 4094 && state.anchor == state.cursor);
    OT_EXPECT(state.bytes.len == 8193 - 5);
    OT_EXPECT_MEM_EQ(state.buffer, text + 5, (size_t)state.bytes.len);
    android_ime_update(&field_text, 2);
    OT_EXPECT(state.edits == 1);

    struct fake_bytes empty = {};
    struct fake_bytes over = {.len = 1024 * 1024 + 1};
    OT_EXPECT(!edit(&env, nullptr, session, 1, 0, 0, &over, &empty, 0, 0, 0, 0));
    optics_window_accum acc = {};
    optics_window_input in = {};
    optics_window_emit_preedit(&acc, (optics_window_event_preedit){.utf8 = "old", .cursor = 3});
    optics_window_input_drain(&acc, &in, (optics_gfx_point){}, 0);
    OT_REQUIRE(in.preedit_utf8[0] && acc.preedit[0]);
    OT_REQUIRE(edit(&env, nullptr, session, 1, 0, 0, &clipboard, &empty, 0, 0, 0, 0));
    field_text.password = true;
    android_ime_update(&field_text, 2);
    OT_EXPECT(state.session != session && state.password && !state.bytes.len);
    OT_EXPECT(!state.origin && !state.cursor && !state.anchor);
    optics_window_platform_wakeup_drain();
    /* A host can filter preedit notifications. It must not carry the old
     * field's composition into the next editor by dropping a clear. */
    optics_window__event_seam_configure(filter_preedit, nullptr);
    OT_EXPECT(!android_ime_drain(&acc, &in));
    optics_window__event_seam_clear();
    optics_window_input_drain(&acc, &in, (optics_gfx_point){}, 0);
    OT_EXPECT(!android_ime_drain(&acc, &in));
    OT_EXPECT(!in.preedit_utf8[0] && !in.preedit_cursor && !acc.preedit[0]);
    OT_EXPECT(!in.text_utf8[0] && !in.ime_field_id);

    OT_REQUIRE(edit(&env, nullptr, state.session, 1, 0, 0, &clipboard, &empty, 0, -1, -1, 0));
    optics_window_platform_wakeup_drain();
    OT_EXPECT(!android_ime_drain(&acc, &in));
    OT_EXPECT_MEM_EQ(in.text_utf8, clip, sizeof clip);
    OT_EXPECT(!in.ime_selection && in.ime_field_id == 77);
    OT_REQUIRE(edit(&env, nullptr, state.session, 2, 0, 0, &clipboard, &empty, 0, -1, -1, 0));
    optics_window_platform_wakeup_drain();
    android_ime_cancel();
    optics_window_input_drain(&acc, &in, (optics_gfx_point){}, 0);
    OT_EXPECT(!android_ime_drain(&acc, &in) && !in.text_utf8[0] && !state.session);
    android_ime_update(&field_text, 2);
    for (int i = 0; i < 128; ++i)
        OT_REQUIRE(
            edit(&env, nullptr, state.session, i + 1, 0, 0, &clipboard, &empty, 0, -1, -1, 0));
    OT_EXPECT(!edit(&env, nullptr, state.session, 129, 0, 0, &clipboard, &empty, 0, -1, -1, 0));
    /* A focus change before dispatch drops the entire queued batch and
     * releases its quota before the next real edit. */
    state.focused = false;
    optics_window_platform_wakeup_drain();
    state.focused = true;
    OT_EXPECT(!android_ime_drain(&acc, &in) && !in.text_utf8[0]);
    OT_EXPECT(edit(&env, nullptr, state.session, 130, 0, 0, &clipboard, &empty, 0, -1, -1, 0));
    android_ime_shutdown();
    optics_window_platform_wakeup_drain();
    OT_EXPECT(!state.globals);
}

static void test_clipboard(void) {
    android_clipboard cb;
    const optics_window_ui_services service = android_clipboard_services(&cb, &activity);
    const int attaches = state.attaches;
    service.clipboard_set_text("hello", 5, service.user);
    service.clipboard_request_text(service.user);
    OT_EXPECT(!android_clipboard_deliver(&cb, &ui) && state.attaches == attaches);
    cb.allow = true;
    service.clipboard_set_text((const char *)clip, sizeof clip, service.user);
    OT_REQUIRE(state.writes == 1 && state.bytes.len == sizeof clip);
    OT_EXPECT_MEM_EQ(state.bytes.data, clip, sizeof clip);
    OT_EXPECT(!android_clipboard_deliver(&cb, &ui) && !cb.allow);
    service.clipboard_set_text("late", 4, service.user);
    OT_EXPECT(state.writes == 1);
    cb.allow = true;
    service.clipboard_request_text(service.user);
    cb.allow = false; /* Focus lost during the gesture. */
    OT_EXPECT(!android_clipboard_deliver(&cb, &ui) && !cb.pending && !state.reads);
    for (int i = 0; i < 3; ++i) {
        state.fail_call = i == 0;
        state.uri_only = i == 1;
        cb.allow = true;
        service.clipboard_request_text(service.user);
        service.clipboard_request_text(service.user);
        OT_EXPECT(android_clipboard_deliver(&cb, &ui) == (i == 2));
        OT_EXPECT(!cb.pending && !cb.allow && !state.exception);
        OT_EXPECT(!android_clipboard_deliver(&cb, &ui));
    }
    OT_EXPECT(state.reads == 3 && state.pastes == 1);
}

int main(void) {
    env = &calls;
    state.focused = true;
    optics_window_platform_wakeup_set_kick(kick, nullptr);
    test_attachment();
    test_accessibility();
    test_ime();
    test_clipboard();
    optics_window_platform_wakeup_set_kick(nullptr, nullptr);
    OT_EXPECT(!action(&env, nullptr, 1, 42, ANDROID_A11Y_CLICK));
    OT_EXPECT(!edit(&env, nullptr, 1, 1, 0, 0, &clipboard, &clipboard, 0, -1, -1, 0));
    OT_EXPECT(!state.exception && !state.attached && !state.frames && !state.globals);
    return OT_REPORT();
}
