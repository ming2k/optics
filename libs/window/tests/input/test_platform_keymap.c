/* test_platform_keymap.c — the native-key → key-id policy (ADR-0202).
 *
 * Headless, on every platform: platform_keymap.c holds each backend's mapping.
 *
 *   1. Closed vocabulary: sweeping every native code each platform can
 *      deliver, the result is always 0, printable non-uppercase ASCII, or an
 *      OPTICS_WINDOW_KEY_* sentinel. A raw native code can never leak out.
 *   2. Parity: the same physical key, described the way each platform
 *      describes it, gets the same id on Wayland, Win32 and Cocoa.
 *   3. Regressions: the divergences the per-backend switches had.
 *
 * platform_keymap.c is compiled directly (its symbols are internal).
 */

#include "input/platform_keymap.h"
#include "optics_test.h"

#include <optics/window/event.h>

static const int sentinels[] = {
    OPTICS_WINDOW_KEY_ESCAPE,    OPTICS_WINDOW_KEY_TAB,    OPTICS_WINDOW_KEY_RETURN,
    OPTICS_WINDOW_KEY_BACKSPACE, OPTICS_WINDOW_KEY_DELETE, OPTICS_WINDOW_KEY_LEFT,
    OPTICS_WINDOW_KEY_RIGHT,     OPTICS_WINDOW_KEY_HOME,   OPTICS_WINDOW_KEY_END,
    OPTICS_WINDOW_KEY_UP,        OPTICS_WINDOW_KEY_DOWN,   OPTICS_WINDOW_KEY_F1,
    OPTICS_WINDOW_KEY_F2,        OPTICS_WINDOW_KEY_F3,     OPTICS_WINDOW_KEY_F4,
    OPTICS_WINDOW_KEY_F5,        OPTICS_WINDOW_KEY_F6,     OPTICS_WINDOW_KEY_F7,
    OPTICS_WINDOW_KEY_F8,        OPTICS_WINDOW_KEY_F9,     OPTICS_WINDOW_KEY_F10,
    OPTICS_WINDOW_KEY_F11,       OPTICS_WINDOW_KEY_F12,
};

static bool in_vocabulary(int key) {
    if (key == 0)
        return true;
    if (key >= 0x20 && key <= 0x7e)
        return !(key >= 'A' && key <= 'Z');
    for (size_t i = 0; i < sizeof sentinels / sizeof sentinels[0]; i++)
        if (key == sentinels[i])
            return true;
    return false;
}

/* Unmodified characters a platform can hand over with any key: none, a
 * capital, a lowercase letter, a digit, a space, DEL, Latin-1, a CJK
 * character, a Win32 dead key, and an Apple function-key private-use unit. */
static const uint32_t chars[] = {
    0,
    'A',
    'a',
    '1',
    ' ',
    0x7f,
    0xe9,
    0x65e5,
    OPTICS_WINDOW_WIN32_DEAD_CHAR_BIT | '^',
    0xf702 /* NSLeftArrowFunctionKey */,
};
#define N_CHARS (sizeof chars / sizeof chars[0])

/* One physical key as each platform reports it. */
typedef struct key_row {
    const char *name;
    uint32_t xkb_level0, xkb_effective;
    uint32_t win32_vk, win32_char;
    uint32_t mac_keycode, mac_char;
    int expect;
} key_row;

/* US layout. Native values written as numbers on purpose: they are what the
 * platform delivers, independent of the named constants under test. */
static const key_row rows[] = {
    {"Escape", 0xff1b, 0xff1b, 0x1b, 0x1b, 0x35, 0x1b, OPTICS_WINDOW_KEY_ESCAPE},
    {"Tab", 0xff09, 0xff09, 0x09, 0x09, 0x30, 0x09, OPTICS_WINDOW_KEY_TAB},
    {"Shift+Tab", 0xff09, 0xfe20, 0x09, 0x09, 0x30, 0x19, OPTICS_WINDOW_KEY_TAB},
    {"Return", 0xff0d, 0xff0d, 0x0d, 0x0d, 0x24, 0x0d, OPTICS_WINDOW_KEY_RETURN},
    {"Keypad Enter", 0xff8d, 0xff8d, 0x0d, 0x0d, 0x4c, 0x03, OPTICS_WINDOW_KEY_RETURN},
    {"Backspace", 0xff08, 0xff08, 0x08, 0x08, 0x33, 0x7f, OPTICS_WINDOW_KEY_BACKSPACE},
    {"Delete", 0xffff, 0xffff, 0x2e, 0, 0x75, 0xf728, OPTICS_WINDOW_KEY_DELETE},
    {"Left", 0xff51, 0xff51, 0x25, 0, 0x7b, 0xf702, OPTICS_WINDOW_KEY_LEFT},
    {"Right", 0xff53, 0xff53, 0x27, 0, 0x7c, 0xf703, OPTICS_WINDOW_KEY_RIGHT},
    {"Up", 0xff52, 0xff52, 0x26, 0, 0x7e, 0xf700, OPTICS_WINDOW_KEY_UP},
    {"Down", 0xff54, 0xff54, 0x28, 0, 0x7d, 0xf701, OPTICS_WINDOW_KEY_DOWN},
    {"Home", 0xff50, 0xff50, 0x24, 0, 0x73, 0xf729, OPTICS_WINDOW_KEY_HOME},
    {"End", 0xff57, 0xff57, 0x23, 0, 0x77, 0xf72b, OPTICS_WINDOW_KEY_END},
    {"F1", 0xffbe, 0xffbe, 0x70, 0, 0x7a, 0xf704, OPTICS_WINDOW_KEY_F1},
    {"F5", 0xffc2, 0xffc2, 0x74, 0, 0x60, 0xf708, OPTICS_WINDOW_KEY_F5},
    {"F12", 0xffc9, 0xffc9, 0x7b, 0, 0x6f, 0xf70f, OPTICS_WINDOW_KEY_F12},
    {"A", 'a', 'a', 'A', 'A', 0x00, 'a', 'a'},
    {"Shift+A", 'a', 'A', 'A', 'A', 0x00, 'a', 'a'},
    {"Z", 'z', 'z', 'Z', 'Z', 0x06, 'z', 'z'},
    {"1", '1', '1', '1', '1', 0x12, '1', '1'},
    {"Shift+1", '1', '!', '1', '1', 0x12, '1', '1'},
    {"Space", ' ', ' ', 0x20, ' ', 0x31, ' ', ' '},
    {"Period", '.', '.', 0xbe, '.', 0x2f, '.', '.'},
    {"Slash", '/', '/', 0xbf, '/', 0x2c, '/', '/'},
    {"Keypad 7 (Num Lock on)", 0xff95, 0xffb7, 0x67, 0, 0x59, '7', '7'},
    {"Keypad +", 0xffab, 0xffab, 0x6b, '+', 0x45, '+', '+'},
    {"Keypad *", 0xffaa, 0xffaa, 0x6a, '*', 0x43, '*', '*'},
    {"Keypad -", 0xffad, 0xffad, 0x6d, '-', 0x4e, '-', '-'},
    {"Keypad /", 0xffaf, 0xffaf, 0x6f, '/', 0x4b, '/', '/'},
    {"Keypad .", 0xff9f, 0xffae, 0x6e, '.', 0x41, '.', '.'},
    {"Page Up", 0xff55, 0xff55, 0x21, 0, 0x74, 0xf72c, 0},
    {"Insert/Help", 0xff63, 0xff63, 0x2d, 0, 0x72, 0xf746, 0},
    {"Dead acute", 0xfe51, 0xfe51, 0xde, OPTICS_WINDOW_WIN32_DEAD_CHAR_BIT | '\'', 0x27, 0, 0},
    {"Cyrillic ef", 0x6c6, 0x6c6, 'A', 0x444, 0x00, 0x444, 0},
};

static void expect_row(const key_row *r, const char *platform, int got) {
    optics_test_check();
    if (got != r->expect)
        optics_test_fail(__FILE__, __LINE__, r->name, "%s: %s gave %d, want %d", r->name, platform,
                         got, r->expect);
}

int main(void) {
    /* --- 1. closed vocabulary ----------------------------------------- */

    for (uint32_t s = 0; s <= 0xffff; s++) {
        OT_EXPECT(in_vocabulary(optics_window_key_from_xkb(s, s)));
        /* A keypad level-0 with any effective keysym stays in vocabulary. */
        OT_EXPECT(in_vocabulary(optics_window_key_from_xkb(0xff95, s)));
    }
    /* Unicode keysyms (0x01000000 + codepoint) never become ids. */
    OT_EXPECT(optics_window_key_from_xkb(0x010000e9, 0x010000e9) == 0);
    OT_EXPECT(optics_window_key_from_xkb(0x01000061, 0x01000061) == 0);

    for (uint32_t vk = 0; vk <= 0xff; vk++)
        for (size_t c = 0; c < N_CHARS; c++)
            OT_EXPECT(in_vocabulary(optics_window_key_from_win32(vk, chars[c])));

    for (uint32_t kc = 0; kc <= 0x7f; kc++)
        for (size_t c = 0; c < N_CHARS; c++)
            OT_EXPECT(in_vocabulary(optics_window_key_from_mac(kc, chars[c])));

    for (uint32_t kc = 0; kc <= 0x1ff; kc++) {
        for (size_t c = 0; c < N_CHARS; c++) {
            OT_EXPECT(in_vocabulary(optics_window_key_from_android(kc, chars[c], false)));
            OT_EXPECT(in_vocabulary(optics_window_key_from_android(kc, chars[c], true)));
        }
    }

    for (uint32_t cp = 0; cp <= 0x10ffff; cp += (cp < 0x200 ? 1 : 0x101))
        OT_EXPECT(in_vocabulary(optics_window_key_from_char(cp)));

    /* --- 2. parity ---------------------------------------------------- */

    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        const key_row *r = &rows[i];
        int x = optics_window_key_from_xkb(r->xkb_level0, r->xkb_effective);
        int w = optics_window_key_from_win32(r->win32_vk, r->win32_char);
        int m = optics_window_key_from_mac(r->mac_keycode, r->mac_char);
        expect_row(r, "wayland", x);
        expect_row(r, "win32", w);
        expect_row(r, "cocoa", m);
    }

    /* --- 3. regressions ------------------------------------------------ */

    /* Win32 returned the raw VK for unmapped keys: VK_NUMPAD1 (0x61) is 'a',
     * VK_PRIOR (0x21) is '!', VK_INSERT (0x2d) is '-'. */
    OT_EXPECT(optics_window_key_from_win32(0x61, 0) == '1');
    OT_EXPECT(optics_window_key_from_win32(0x21, 0) == 0);
    OT_EXPECT(optics_window_key_from_win32(0x2d, 0) == 0);
    /* Num Lock off: Win32 sends VK_HOME for keypad 7, xkb sends KP_Home. */
    OT_EXPECT(optics_window_key_from_win32(0x24, 0) == OPTICS_WINDOW_KEY_HOME);
    OT_EXPECT(optics_window_key_from_xkb(0xff95, 0xff95) == OPTICS_WINDOW_KEY_HOME);
    /* Cocoa: a capital from the platform is still the lowercase id. */
    OT_EXPECT(optics_window_key_from_mac(0x00, 'A') == 'a');
    /* Wayland: keypad Enter is RETURN, as on Win32 and Cocoa. */
    OT_EXPECT(optics_window_key_from_xkb(0xff8d, 0xff8d) == OPTICS_WINDOW_KEY_RETURN);
    /* Wayland: a non-keypad key ignores the effective keysym, so press and
     * release agree when Shift changes in between. */
    OT_EXPECT(optics_window_key_from_xkb('a', 'A') == optics_window_key_from_xkb('a', 'a'));

    /* Android hardware keys use the active layout. System Back passes
     * through, and Android DEL means Backspace, unlike FORWARD_DEL. */
    OT_EXPECT(optics_window_key_from_android(4, 'x', false) == 0);
    OT_EXPECT(optics_window_key_from_android(29, 'Q', false) == 'q');
    OT_EXPECT(optics_window_key_from_android(29, 0x444, false) == 0);
    OT_EXPECT(optics_window_key_from_android(75, 0x80000060u, false) == 0);
    OT_EXPECT(optics_window_key_from_android(67, 0, false) == OPTICS_WINDOW_KEY_BACKSPACE);
    OT_EXPECT(optics_window_key_from_android(112, 0, false) == OPTICS_WINDOW_KEY_DELETE);
    OT_EXPECT(optics_window_key_from_android(111, 0, false) == OPTICS_WINDOW_KEY_ESCAPE);
    OT_EXPECT(optics_window_key_from_android(61, 0, false) == OPTICS_WINDOW_KEY_TAB);
    OT_EXPECT(optics_window_key_from_android(66, 0, false) == OPTICS_WINDOW_KEY_RETURN);
    OT_EXPECT(optics_window_key_from_android(160, 0, false) == OPTICS_WINDOW_KEY_RETURN);
    OT_EXPECT(optics_window_key_from_android(23, 0, false) == OPTICS_WINDOW_KEY_RETURN);
    OT_EXPECT(optics_window_key_from_android(21, 0, false) == OPTICS_WINDOW_KEY_LEFT);
    OT_EXPECT(optics_window_key_from_android(151, 0, false) == OPTICS_WINDOW_KEY_HOME);
    OT_EXPECT(optics_window_key_from_android(151, 0, true) == '7');
    OT_EXPECT(optics_window_key_from_android(158, 0, false) == OPTICS_WINDOW_KEY_DELETE);
    OT_EXPECT(optics_window_key_from_android(158, 0, true) == '.');
    OT_EXPECT(optics_window_key_from_android(157, '+', false) == '+');
    OT_EXPECT(optics_window_key_from_android(142, 0, false) == OPTICS_WINDOW_KEY_F12);

    return OT_REPORT();
}
