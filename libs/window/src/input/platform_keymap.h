/* platform_keymap.h — native key → optics key id, for every backend (ADR-0202).
 *
 * The keyboard half of the input vocabulary (OPTICS_WINDOW_KEY_*, see
 * <optics/window/event.h>) is a policy every backend must apply identically:
 * which native keys get an id, and which id. Each backend used to decide that
 * in its own switch, and the three switches disagreed (Win32 leaked raw
 * virtual-key codes — Numpad 1 arrived as 'a', Page Up as '!'; Cocoa kept
 * Shift in the character, so Shift+A arrived as 'A'; Wayland dropped keypad
 * Enter). This TU is the one place that decision lives, tested headlessly on
 * every platform (libs/window/tests/input/test_platform_keymap.c).
 *
 * The rule, the same on every platform:
 *
 *   1. Named keys map from the native key code to their OPTICS_WINDOW_KEY_*
 *      sentinel. Keypad Enter is RETURN; keypad navigation keys (Num Lock off)
 *      are the navigation sentinels; keypad digits and operators are their
 *      ASCII characters.
 *   2. Every other key maps from the character it produces with no modifiers
 *      in the active layout: printable ASCII (0x20-0x7E) is its id, with
 *      letters folded to lowercase ('a', never 'A'). Anything else — a dead
 *      key, a non-ASCII character, a key with no character — has no id and
 *      produces no key event (its text still arrives as committed text).
 *
 * The backend's only job is to read the native code and the unmodified
 * character from its platform and pass them in. The numeric constants below
 * are published platform ABI; each backend pins them against its own platform
 * header with static_assert, so a typo here cannot survive a build of the
 * backend it would break.
 *
 * Pure and dependency-free: no platform headers, no allocation.
 */
#ifndef OPTICS_WINDOW_PLATFORM_KEYMAP_H
#define OPTICS_WINDOW_PLATFORM_KEYMAP_H

#include <stdint.h>

/* ------------------------------------------------------------------ */
/*  Native constants (pinned by each backend against its own headers)  */
/* ------------------------------------------------------------------ */

/* xkbcommon keysyms (<xkbcommon/xkbcommon-keysyms.h>); pinned in wayland/seat.c. */
typedef enum optics_window_xkb_sym : uint32_t {
    OPTICS_WINDOW_XKB_BACKSPACE = 0xff08,
    OPTICS_WINDOW_XKB_TAB = 0xff09,
    OPTICS_WINDOW_XKB_RETURN = 0xff0d,
    OPTICS_WINDOW_XKB_ESCAPE = 0xff1b,
    OPTICS_WINDOW_XKB_HOME = 0xff50,
    OPTICS_WINDOW_XKB_LEFT = 0xff51,
    OPTICS_WINDOW_XKB_UP = 0xff52,
    OPTICS_WINDOW_XKB_RIGHT = 0xff53,
    OPTICS_WINDOW_XKB_DOWN = 0xff54,
    OPTICS_WINDOW_XKB_END = 0xff57,
    OPTICS_WINDOW_XKB_DELETE = 0xffff,
    OPTICS_WINDOW_XKB_ISO_LEFT_TAB = 0xfe20,
    OPTICS_WINDOW_XKB_KP_FIRST = 0xff80, /* XKB_KEY_KP_Space: start of the keypad block */
    OPTICS_WINDOW_XKB_KP_SPACE = 0xff80,
    OPTICS_WINDOW_XKB_KP_TAB = 0xff89,
    OPTICS_WINDOW_XKB_KP_ENTER = 0xff8d,
    OPTICS_WINDOW_XKB_KP_HOME = 0xff95,
    OPTICS_WINDOW_XKB_KP_LEFT = 0xff96,
    OPTICS_WINDOW_XKB_KP_UP = 0xff97,
    OPTICS_WINDOW_XKB_KP_RIGHT = 0xff98,
    OPTICS_WINDOW_XKB_KP_DOWN = 0xff99,
    OPTICS_WINDOW_XKB_KP_END = 0xff9c,
    OPTICS_WINDOW_XKB_KP_DELETE = 0xff9f,
    OPTICS_WINDOW_XKB_KP_EQUAL = 0xffbd,
    OPTICS_WINDOW_XKB_KP_MULTIPLY = 0xffaa,
    OPTICS_WINDOW_XKB_KP_ADD = 0xffab,
    OPTICS_WINDOW_XKB_KP_SEPARATOR = 0xffac,
    OPTICS_WINDOW_XKB_KP_SUBTRACT = 0xffad,
    OPTICS_WINDOW_XKB_KP_DECIMAL = 0xffae,
    OPTICS_WINDOW_XKB_KP_DIVIDE = 0xffaf,
    OPTICS_WINDOW_XKB_KP_0 = 0xffb0, /* KP_0 … KP_9 are contiguous */
    OPTICS_WINDOW_XKB_KP_9 = 0xffb9,
    OPTICS_WINDOW_XKB_KP_LAST = 0xffbd, /* XKB_KEY_KP_Equal: end of the keypad block */
    OPTICS_WINDOW_XKB_F1 = 0xffbe,      /* F1 … F12 are contiguous */
    OPTICS_WINDOW_XKB_F12 = 0xffc9,
} optics_window_xkb_sym;

/* Win32 virtual-key codes (<winuser.h>); pinned in win32/events.c. */
typedef enum optics_window_win32_vk : uint32_t {
    OPTICS_WINDOW_VK_BACK = 0x08,
    OPTICS_WINDOW_VK_TAB = 0x09,
    OPTICS_WINDOW_VK_RETURN = 0x0d,
    OPTICS_WINDOW_VK_ESCAPE = 0x1b,
    OPTICS_WINDOW_VK_END = 0x23,
    OPTICS_WINDOW_VK_HOME = 0x24,
    OPTICS_WINDOW_VK_LEFT = 0x25,
    OPTICS_WINDOW_VK_UP = 0x26,
    OPTICS_WINDOW_VK_RIGHT = 0x27,
    OPTICS_WINDOW_VK_DOWN = 0x28,
    OPTICS_WINDOW_VK_DELETE = 0x2e,
    OPTICS_WINDOW_VK_NUMPAD0 = 0x60, /* NUMPAD0 … NUMPAD9 are contiguous */
    OPTICS_WINDOW_VK_NUMPAD9 = 0x69,
    OPTICS_WINDOW_VK_MULTIPLY = 0x6a,
    OPTICS_WINDOW_VK_ADD = 0x6b,
    OPTICS_WINDOW_VK_SEPARATOR = 0x6c,
    OPTICS_WINDOW_VK_SUBTRACT = 0x6d,
    OPTICS_WINDOW_VK_DECIMAL = 0x6e,
    OPTICS_WINDOW_VK_DIVIDE = 0x6f,
    OPTICS_WINDOW_VK_F1 = 0x70, /* F1 … F12 are contiguous */
    OPTICS_WINDOW_VK_F12 = 0x7b,
} optics_window_win32_vk;

/* MapVirtualKeyW(vk, MAPVK_VK_TO_CHAR) sets the top bit for a dead key. */
#define OPTICS_WINDOW_WIN32_DEAD_CHAR_BIT 0x80000000u

/* Apple hardware key codes (kVK_* in <HIToolbox/Events.h>); pinned in cocoa/view.m. */
typedef enum optics_window_mac_keycode : uint32_t {
    OPTICS_WINDOW_MAC_RETURN = 0x24,
    OPTICS_WINDOW_MAC_TAB = 0x30,
    OPTICS_WINDOW_MAC_DELETE = 0x33, /* backspace */
    OPTICS_WINDOW_MAC_ESCAPE = 0x35,
    OPTICS_WINDOW_MAC_KEYPAD_ENTER = 0x4c,
    OPTICS_WINDOW_MAC_F5 = 0x60,
    OPTICS_WINDOW_MAC_F6 = 0x61,
    OPTICS_WINDOW_MAC_F7 = 0x62,
    OPTICS_WINDOW_MAC_F3 = 0x63,
    OPTICS_WINDOW_MAC_F8 = 0x64,
    OPTICS_WINDOW_MAC_F9 = 0x65,
    OPTICS_WINDOW_MAC_F11 = 0x67,
    OPTICS_WINDOW_MAC_F10 = 0x6d,
    OPTICS_WINDOW_MAC_F12 = 0x6f,
    OPTICS_WINDOW_MAC_HOME = 0x73,
    OPTICS_WINDOW_MAC_FORWARD_DELETE = 0x75,
    OPTICS_WINDOW_MAC_F4 = 0x76,
    OPTICS_WINDOW_MAC_END = 0x77,
    OPTICS_WINDOW_MAC_F2 = 0x78,
    OPTICS_WINDOW_MAC_F1 = 0x7a,
    OPTICS_WINDOW_MAC_LEFT = 0x7b,
    OPTICS_WINDOW_MAC_RIGHT = 0x7c,
    OPTICS_WINDOW_MAC_DOWN = 0x7d,
    OPTICS_WINDOW_MAC_UP = 0x7e,
} optics_window_mac_keycode;

/* Android key codes (<android/keycodes.h>), pinned in android/keyboard.c. */
typedef enum optics_window_android_keycode : uint32_t {
    OPTICS_WINDOW_ANDROID_BACK = 4,
    OPTICS_WINDOW_ANDROID_DPAD_UP = 19,
    OPTICS_WINDOW_ANDROID_DPAD_DOWN = 20,
    OPTICS_WINDOW_ANDROID_DPAD_LEFT = 21,
    OPTICS_WINDOW_ANDROID_DPAD_RIGHT = 22,
    OPTICS_WINDOW_ANDROID_DPAD_CENTER = 23,
    OPTICS_WINDOW_ANDROID_TAB = 61,
    OPTICS_WINDOW_ANDROID_ENTER = 66,
    OPTICS_WINDOW_ANDROID_DEL = 67,
    OPTICS_WINDOW_ANDROID_ESCAPE = 111,
    OPTICS_WINDOW_ANDROID_FORWARD_DEL = 112,
    OPTICS_WINDOW_ANDROID_MOVE_HOME = 122,
    OPTICS_WINDOW_ANDROID_MOVE_END = 123,
    OPTICS_WINDOW_ANDROID_F1 = 131,
    OPTICS_WINDOW_ANDROID_F12 = 142,
    OPTICS_WINDOW_ANDROID_NUMPAD_0 = 144,
    OPTICS_WINDOW_ANDROID_NUMPAD_9 = 153,
    OPTICS_WINDOW_ANDROID_NUMPAD_DOT = 158,
    OPTICS_WINDOW_ANDROID_NUMPAD_ENTER = 160,
} optics_window_android_keycode;

/* ------------------------------------------------------------------ */
/*  Mapping                                                            */
/* ------------------------------------------------------------------ */

/* Rule 2: the key id of a key whose unmodified character is `cp` — printable
 * ASCII, letters lowercased — or 0 when `cp` has no id. */
[[nodiscard]] int optics_window_key_from_char(uint32_t cp);

/* Wayland. `level0` is the key's level-0 keysym in its active layout (the
 * unmodified one); `effective` is the keysym the current modifier state
 * produces. Keypad keys follow `effective`, so Num Lock decides between digit
 * and navigation exactly as it does on Win32; every other key follows
 * `level0`, so press and release agree on the id whatever the modifiers did
 * in between. */
[[nodiscard]] int optics_window_key_from_xkb(uint32_t level0, uint32_t effective);

/* Win32. `vk` is the message's virtual-key code; `unmodified_char` is
 * MapVirtualKeyW(vk, MAPVK_VK_TO_CHAR) (top bit set for a dead key). */
[[nodiscard]] int optics_window_key_from_win32(uint32_t vk, uint32_t unmodified_char);

/* Cocoa. `keycode` is -[NSEvent keyCode]; `unmodified_char` is the single
 * UTF-16 unit of [event charactersByApplyingModifiers:0], or 0 when that
 * string is not exactly one unit long. */
[[nodiscard]] int optics_window_key_from_mac(uint32_t keycode, uint32_t unmodified_char);

/* Android. KeyCharacterMap.get(keycode, 0) supplies the active layout's
 * unmodified character. Num Lock selects keypad digits or navigation. */
[[nodiscard]] int optics_window_key_from_android(uint32_t keycode, uint32_t unmodified_char,
                                                 bool num_lock);

#endif /* OPTICS_WINDOW_PLATFORM_KEYMAP_H */
