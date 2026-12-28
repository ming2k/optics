/* platform_keymap.c — the one native-key → key-id policy (ADR-0202).
 * See platform_keymap.h for the rule; libs/window/tests/input/test_platform_keymap.c
 * pins it per platform and across platforms. */

#include "input/platform_keymap.h"

#include <optics/window/event.h>

int optics_window_key_from_char(uint32_t cp) {
    if (cp >= 'A' && cp <= 'Z')
        return (int)(cp - 'A' + 'a');
    if (cp >= 0x20 && cp <= 0x7e)
        return (int)cp;
    return 0;
}

/* ---- Android (KeyEvent key codes) ---------------------------------- */

int optics_window_key_from_android(uint32_t keycode, uint32_t unmodified_char, bool num_lock) {
    switch (keycode) {
    case OPTICS_WINDOW_ANDROID_BACK:
        return 0; /* Android owns Back, including the system fallback. */
    case OPTICS_WINDOW_ANDROID_ESCAPE:
        return OPTICS_WINDOW_KEY_ESCAPE;
    case OPTICS_WINDOW_ANDROID_TAB:
        return OPTICS_WINDOW_KEY_TAB;
    case OPTICS_WINDOW_ANDROID_ENTER:
    case OPTICS_WINDOW_ANDROID_DPAD_CENTER:
    case OPTICS_WINDOW_ANDROID_NUMPAD_ENTER:
        return OPTICS_WINDOW_KEY_RETURN;
    case OPTICS_WINDOW_ANDROID_DEL:
        return OPTICS_WINDOW_KEY_BACKSPACE;
    case OPTICS_WINDOW_ANDROID_FORWARD_DEL:
        return OPTICS_WINDOW_KEY_DELETE;
    case OPTICS_WINDOW_ANDROID_DPAD_LEFT:
        return OPTICS_WINDOW_KEY_LEFT;
    case OPTICS_WINDOW_ANDROID_DPAD_RIGHT:
        return OPTICS_WINDOW_KEY_RIGHT;
    case OPTICS_WINDOW_ANDROID_DPAD_UP:
        return OPTICS_WINDOW_KEY_UP;
    case OPTICS_WINDOW_ANDROID_DPAD_DOWN:
        return OPTICS_WINDOW_KEY_DOWN;
    case OPTICS_WINDOW_ANDROID_MOVE_HOME:
        return OPTICS_WINDOW_KEY_HOME;
    case OPTICS_WINDOW_ANDROID_MOVE_END:
        return OPTICS_WINDOW_KEY_END;
    case OPTICS_WINDOW_ANDROID_NUMPAD_DOT:
        return num_lock ? '.' : OPTICS_WINDOW_KEY_DELETE;
    default:
        break;
    }
    if (keycode >= OPTICS_WINDOW_ANDROID_F1 && keycode <= OPTICS_WINDOW_ANDROID_F12)
        return OPTICS_WINDOW_KEY_F1 + (int)(keycode - OPTICS_WINDOW_ANDROID_F1);
    if (keycode >= OPTICS_WINDOW_ANDROID_NUMPAD_0 && keycode <= OPTICS_WINDOW_ANDROID_NUMPAD_9) {
        static const int navigation[10] = {
            [1] = OPTICS_WINDOW_KEY_END,  [2] = OPTICS_WINDOW_KEY_DOWN,
            [4] = OPTICS_WINDOW_KEY_LEFT, [6] = OPTICS_WINDOW_KEY_RIGHT,
            [7] = OPTICS_WINDOW_KEY_HOME, [8] = OPTICS_WINDOW_KEY_UP,
        };
        const unsigned digit = keycode - OPTICS_WINDOW_ANDROID_NUMPAD_0;
        return num_lock ? '0' + (int)digit : navigation[digit];
    }
    return optics_window_key_from_char(unmodified_char);
}

/* ---- Wayland (xkb keysyms) ----------------------------------------- */

static int key_from_xkb_named(uint32_t sym) {
    switch (sym) {
    case OPTICS_WINDOW_XKB_ESCAPE:
        return OPTICS_WINDOW_KEY_ESCAPE;
    case OPTICS_WINDOW_XKB_TAB:
    case OPTICS_WINDOW_XKB_ISO_LEFT_TAB:
    case OPTICS_WINDOW_XKB_KP_TAB:
        return OPTICS_WINDOW_KEY_TAB;
    case OPTICS_WINDOW_XKB_RETURN:
    case OPTICS_WINDOW_XKB_KP_ENTER:
        return OPTICS_WINDOW_KEY_RETURN;
    case OPTICS_WINDOW_XKB_BACKSPACE:
        return OPTICS_WINDOW_KEY_BACKSPACE;
    case OPTICS_WINDOW_XKB_DELETE:
    case OPTICS_WINDOW_XKB_KP_DELETE:
        return OPTICS_WINDOW_KEY_DELETE;
    case OPTICS_WINDOW_XKB_LEFT:
    case OPTICS_WINDOW_XKB_KP_LEFT:
        return OPTICS_WINDOW_KEY_LEFT;
    case OPTICS_WINDOW_XKB_RIGHT:
    case OPTICS_WINDOW_XKB_KP_RIGHT:
        return OPTICS_WINDOW_KEY_RIGHT;
    case OPTICS_WINDOW_XKB_UP:
    case OPTICS_WINDOW_XKB_KP_UP:
        return OPTICS_WINDOW_KEY_UP;
    case OPTICS_WINDOW_XKB_DOWN:
    case OPTICS_WINDOW_XKB_KP_DOWN:
        return OPTICS_WINDOW_KEY_DOWN;
    case OPTICS_WINDOW_XKB_HOME:
    case OPTICS_WINDOW_XKB_KP_HOME:
        return OPTICS_WINDOW_KEY_HOME;
    case OPTICS_WINDOW_XKB_END:
    case OPTICS_WINDOW_XKB_KP_END:
        return OPTICS_WINDOW_KEY_END;
    case OPTICS_WINDOW_XKB_KP_SPACE:
        return ' ';
    case OPTICS_WINDOW_XKB_KP_MULTIPLY:
        return '*';
    case OPTICS_WINDOW_XKB_KP_ADD:
        return '+';
    case OPTICS_WINDOW_XKB_KP_SEPARATOR:
        return ',';
    case OPTICS_WINDOW_XKB_KP_SUBTRACT:
        return '-';
    case OPTICS_WINDOW_XKB_KP_DECIMAL:
        return '.';
    case OPTICS_WINDOW_XKB_KP_DIVIDE:
        return '/';
    case OPTICS_WINDOW_XKB_KP_EQUAL:
        return '=';
    default:
        break;
    }
    if (sym >= OPTICS_WINDOW_XKB_KP_0 && sym <= OPTICS_WINDOW_XKB_KP_9)
        return (int)('0' + (sym - OPTICS_WINDOW_XKB_KP_0));
    if (sym >= OPTICS_WINDOW_XKB_F1 && sym <= OPTICS_WINDOW_XKB_F12)
        return OPTICS_WINDOW_KEY_F1 + (int)(sym - OPTICS_WINDOW_XKB_F1);
    return 0;
}

int optics_window_key_from_xkb(uint32_t level0, uint32_t effective) {
    bool keypad = level0 >= OPTICS_WINDOW_XKB_KP_FIRST && level0 <= OPTICS_WINDOW_XKB_KP_LAST;
    uint32_t sym = keypad ? effective : level0;
    int named = key_from_xkb_named(sym);
    if (named)
        return named;
    /* Latin-1 keysyms equal their codepoints; nothing else in the keysym
     * space is below 0x100. */
    return sym < 0x100 ? optics_window_key_from_char(sym) : 0;
}

/* ---- Win32 (virtual-key codes) ------------------------------------- */

int optics_window_key_from_win32(uint32_t vk, uint32_t unmodified_char) {
    switch (vk) {
    case OPTICS_WINDOW_VK_ESCAPE:
        return OPTICS_WINDOW_KEY_ESCAPE;
    case OPTICS_WINDOW_VK_TAB:
        return OPTICS_WINDOW_KEY_TAB;
    case OPTICS_WINDOW_VK_RETURN: /* main and keypad Enter share the code */
        return OPTICS_WINDOW_KEY_RETURN;
    case OPTICS_WINDOW_VK_BACK:
        return OPTICS_WINDOW_KEY_BACKSPACE;
    case OPTICS_WINDOW_VK_DELETE:
        return OPTICS_WINDOW_KEY_DELETE;
    case OPTICS_WINDOW_VK_LEFT:
        return OPTICS_WINDOW_KEY_LEFT;
    case OPTICS_WINDOW_VK_RIGHT:
        return OPTICS_WINDOW_KEY_RIGHT;
    case OPTICS_WINDOW_VK_UP:
        return OPTICS_WINDOW_KEY_UP;
    case OPTICS_WINDOW_VK_DOWN:
        return OPTICS_WINDOW_KEY_DOWN;
    case OPTICS_WINDOW_VK_HOME:
        return OPTICS_WINDOW_KEY_HOME;
    case OPTICS_WINDOW_VK_END:
        return OPTICS_WINDOW_KEY_END;
    case OPTICS_WINDOW_VK_MULTIPLY:
        return '*';
    case OPTICS_WINDOW_VK_ADD:
        return '+';
    case OPTICS_WINDOW_VK_SEPARATOR:
        return ',';
    case OPTICS_WINDOW_VK_SUBTRACT:
        return '-';
    case OPTICS_WINDOW_VK_DECIMAL:
        return '.';
    case OPTICS_WINDOW_VK_DIVIDE:
        return '/';
    default:
        break;
    }
    if (vk >= OPTICS_WINDOW_VK_NUMPAD0 && vk <= OPTICS_WINDOW_VK_NUMPAD9)
        return (int)('0' + (vk - OPTICS_WINDOW_VK_NUMPAD0));
    if (vk >= OPTICS_WINDOW_VK_F1 && vk <= OPTICS_WINDOW_VK_F12)
        return OPTICS_WINDOW_KEY_F1 + (int)(vk - OPTICS_WINDOW_VK_F1);
    if (unmodified_char & OPTICS_WINDOW_WIN32_DEAD_CHAR_BIT)
        return 0;
    return optics_window_key_from_char(unmodified_char);
}

/* ---- Cocoa (Apple hardware key codes) ------------------------------ */

int optics_window_key_from_mac(uint32_t keycode, uint32_t unmodified_char) {
    switch (keycode) {
    case OPTICS_WINDOW_MAC_ESCAPE:
        return OPTICS_WINDOW_KEY_ESCAPE;
    case OPTICS_WINDOW_MAC_TAB:
        return OPTICS_WINDOW_KEY_TAB;
    case OPTICS_WINDOW_MAC_RETURN:
    case OPTICS_WINDOW_MAC_KEYPAD_ENTER:
        return OPTICS_WINDOW_KEY_RETURN;
    case OPTICS_WINDOW_MAC_DELETE:
        return OPTICS_WINDOW_KEY_BACKSPACE;
    case OPTICS_WINDOW_MAC_FORWARD_DELETE:
        return OPTICS_WINDOW_KEY_DELETE;
    case OPTICS_WINDOW_MAC_LEFT:
        return OPTICS_WINDOW_KEY_LEFT;
    case OPTICS_WINDOW_MAC_RIGHT:
        return OPTICS_WINDOW_KEY_RIGHT;
    case OPTICS_WINDOW_MAC_UP:
        return OPTICS_WINDOW_KEY_UP;
    case OPTICS_WINDOW_MAC_DOWN:
        return OPTICS_WINDOW_KEY_DOWN;
    case OPTICS_WINDOW_MAC_HOME:
        return OPTICS_WINDOW_KEY_HOME;
    case OPTICS_WINDOW_MAC_END:
        return OPTICS_WINDOW_KEY_END;
    case OPTICS_WINDOW_MAC_F1:
        return OPTICS_WINDOW_KEY_F1;
    case OPTICS_WINDOW_MAC_F2:
        return OPTICS_WINDOW_KEY_F2;
    case OPTICS_WINDOW_MAC_F3:
        return OPTICS_WINDOW_KEY_F3;
    case OPTICS_WINDOW_MAC_F4:
        return OPTICS_WINDOW_KEY_F4;
    case OPTICS_WINDOW_MAC_F5:
        return OPTICS_WINDOW_KEY_F5;
    case OPTICS_WINDOW_MAC_F6:
        return OPTICS_WINDOW_KEY_F6;
    case OPTICS_WINDOW_MAC_F7:
        return OPTICS_WINDOW_KEY_F7;
    case OPTICS_WINDOW_MAC_F8:
        return OPTICS_WINDOW_KEY_F8;
    case OPTICS_WINDOW_MAC_F9:
        return OPTICS_WINDOW_KEY_F9;
    case OPTICS_WINDOW_MAC_F10:
        return OPTICS_WINDOW_KEY_F10;
    case OPTICS_WINDOW_MAC_F11:
        return OPTICS_WINDOW_KEY_F11;
    case OPTICS_WINDOW_MAC_F12:
        return OPTICS_WINDOW_KEY_F12;
    default:
        /* Keypad digits and operators produce their ASCII character; a Mac
         * keypad has no Num Lock, so there is no navigation reading. */
        return optics_window_key_from_char(unmodified_char);
    }
}
