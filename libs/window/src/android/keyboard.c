/* Physical keys use Android's active device layout, independently of IME input. */
#include "android/keyboard.h"
#include "input/platform_keymap.h"
#include "input/platform_text.h"

#define PIN_KEY(name) static_assert(OPTICS_WINDOW_ANDROID_##name == AKEYCODE_##name, #name)
PIN_KEY(BACK);
PIN_KEY(DPAD_UP);
PIN_KEY(DPAD_DOWN);
PIN_KEY(DPAD_LEFT);
PIN_KEY(DPAD_RIGHT);
PIN_KEY(DPAD_CENTER);
PIN_KEY(TAB);
PIN_KEY(ENTER);
PIN_KEY(DEL);
PIN_KEY(ESCAPE);
PIN_KEY(FORWARD_DEL);
PIN_KEY(MOVE_HOME);
PIN_KEY(MOVE_END);
PIN_KEY(F1);
PIN_KEY(F12);
PIN_KEY(NUMPAD_0);
PIN_KEY(NUMPAD_9);
PIN_KEY(NUMPAD_DOT);
PIN_KEY(NUMPAD_ENTER);
#undef PIN_KEY

void optics_window_android_keyboard_reset(android_keyboard *keyboard) {
    android_jni_close(&keyboard->scope);
    *keyboard = (android_keyboard){};
}

static bool ensure_keymap(android_keyboard *keyboard, ANativeActivity *activity) {
    if (keyboard->scope.env)
        return true;
    JNIEnv *env = android_jni_open(activity, &keyboard->scope);
    if (!env)
        return false;
    jclass cls = (*env)->FindClass(env, "android/view/KeyCharacterMap");
    keyboard->map_class = cls;
    if (cls)
        keyboard->load =
            (*env)->GetStaticMethodID(env, cls, "load", "(I)Landroid/view/KeyCharacterMap;");
    if (keyboard->load)
        keyboard->get = (*env)->GetMethodID(env, cls, "get", "(II)I");
    if (keyboard->get)
        keyboard->combine = (*env)->GetStaticMethodID(env, cls, "getDeadChar", "(II)I");
    if (keyboard->combine)
        return true;
    optics_window_android_keyboard_reset(keyboard);
    return false;
}

/* A keyboard can be replaced or its layout reconfigured between events. */
static bool characters(android_keyboard *keyboard, const AInputEvent *event, uint32_t *base,
                       uint32_t *effective) {
    JNIEnv *env = keyboard->scope.env;
    jobject map = (*env)->CallStaticObjectMethod(env, keyboard->map_class, keyboard->load,
                                                 AInputEvent_getDeviceId(event));
    if ((*env)->ExceptionCheck(env) || !map) {
        (*env)->ExceptionClear(env);
        return false;
    }
    const int32_t code = AKeyEvent_getKeyCode(event);
    const int32_t meta = AKeyEvent_getMetaState(event);
    *base = (uint32_t)(*env)->CallIntMethod(env, map, keyboard->get, code, 0);
    *effective = *base;
    if (!(*env)->ExceptionCheck(env) && meta != 0)
        *effective = (uint32_t)(*env)->CallIntMethod(env, map, keyboard->get, code, meta);
    (*env)->DeleteLocalRef(env, map);
    if (!(*env)->ExceptionCheck(env))
        return true;
    (*env)->ExceptionClear(env);
    return false;
}

static void emit_scalar(optics_window_accum *input, uint32_t cp) {
    char bytes[4];
    const size_t n = optics_window_encode_text_cp(cp, bytes);
    if (n)
        optics_window_emit_text(input, bytes, n);
}

static void commit(android_keyboard *keyboard, optics_window_accum *input, uint32_t cp) {
    /* KeyCharacterMap.COMBINING_ACCENT marks dead keys. Keep a pending
     * accent until the next printable key or focus loss. */
    const uint32_t dead = UINT32_C(0x80000000);
    if (cp & dead) {
        if (keyboard->accent)
            emit_scalar(input, keyboard->accent);
        keyboard->accent = cp & ~dead;
        return;
    }
    if (!optics_window_cp_is_text(cp))
        return;
    if (keyboard->accent) {
        JNIEnv *env = keyboard->scope.env;
        jint combined = (*env)->CallStaticIntMethod(env, keyboard->map_class, keyboard->combine,
                                                    (jint)keyboard->accent, (jint)cp);
        if ((*env)->ExceptionCheck(env)) {
            (*env)->ExceptionClear(env);
            combined = 0;
        }
        if (combined)
            cp = (uint32_t)combined;
        else
            emit_scalar(input, keyboard->accent);
        keyboard->accent = 0;
    }
    emit_scalar(input, cp);
}

bool optics_window_android_key(android_keyboard *keyboard, optics_window_accum *input,
                               ANativeActivity *activity, const AInputEvent *event) {
    const int32_t code = AKeyEvent_getKeyCode(event);
    const int32_t action = AKeyEvent_getAction(event);
    const bool down = action == AKEY_EVENT_ACTION_DOWN;
    if (code == AKEYCODE_BACK || (!down && action != AKEY_EVENT_ACTION_UP))
        return false;
    const int32_t meta = AKeyEvent_getMetaState(event);
    uint32_t mods = 0;
    if (meta & AMETA_SHIFT_ON)
        mods |= OPTICS_WINDOW_MOD_SHIFT;
    if (meta & AMETA_ALT_ON)
        mods |= OPTICS_WINDOW_MOD_ALT;
    if (meta & AMETA_CTRL_ON)
        mods |= OPTICS_WINDOW_MOD_CTRL;
    if (meta & AMETA_META_ON)
        mods |= OPTICS_WINDOW_MOD_SUPER;
    if (mods != input->mods)
        optics_window_emit_modifiers(input, mods);
    if (code == AKEYCODE_SHIFT_LEFT || code == AKEYCODE_SHIFT_RIGHT || code == AKEYCODE_ALT_LEFT ||
        code == AKEYCODE_ALT_RIGHT || code == AKEYCODE_CTRL_LEFT || code == AKEYCODE_CTRL_RIGHT ||
        code == AKEYCODE_META_LEFT || code == AKEYCODE_META_RIGHT)
        return true;

    const bool num_lock = (meta & AMETA_NUM_LOCK_ON) != 0;
    int key = optics_window_key_from_android((uint32_t)code, 0, num_lock);
    const bool repeat = down && AKeyEvent_getRepeatCount(event) > 0;
    /* Named keys never insert text. Handle them without attaching to ART. */
    if (key > 0x7e) {
        if (down)
            keyboard->accent = 0;
        optics_window_emit_key(input, key, down, repeat);
        return true;
    }
    uint32_t base, effective;
    if (!ensure_keymap(keyboard, activity) || !characters(keyboard, event, &base, &effective))
        base = effective = 0;
    if (!key)
        key = optics_window_key_from_android((uint32_t)code, base, num_lock);
    if (key)
        optics_window_emit_key(input, key, down, repeat);
    if (down && effective && !(mods & (OPTICS_WINDOW_MOD_CTRL | OPTICS_WINDOW_MOD_SUPER)))
        commit(keyboard, input, effective);
    return key || base || effective;
}
