/* test_platform_text.c — UTF-8 boundary-aware truncation (platform_text.c).
 *
 * Headless: these helpers decide how IME commits / preedits / clipboard
 * payloads are clipped into ui's fixed-size input buffers on every
 * backend, so the exact boundary behaviour is pinned down here.
 *
 * platform_text.c is compiled directly into this test (the helpers are
 * internal / hidden-visibility, so they are not exported from liboptics_window.so).
 */

#include "input/platform_text.h"
#include "optics_test.h"

#include <optics/window/host.h>
#include <string.h>

int main(void) {
    /* --- floor_boundary --- */
    /* ASCII: the cap lands wherever it lands. */
    OT_EXPECT(optics_window_utf8_floor_boundary("hello", 5, 3) == 3);
    OT_EXPECT(optics_window_utf8_floor_boundary("hello", 5, 5) == 5);
    OT_EXPECT(optics_window_utf8_floor_boundary("hello", 5, 9) == 5); /* len <= cap wins */
    OT_EXPECT(optics_window_utf8_floor_boundary("hello", 5, 0) == 0);
    /* "héllo" = h C3 A9 l l o (6 bytes). Cap 2 would cut é in half → 1. */
    OT_EXPECT(optics_window_utf8_floor_boundary("h\xc3\xa9llo", 6, 2) == 1);
    OT_EXPECT(optics_window_utf8_floor_boundary("h\xc3\xa9llo", 6, 3) == 3); /* exact fit */
    /* "日本" = 6 bytes; cap 4 backs off to the 日 boundary at 3. */
    OT_EXPECT(optics_window_utf8_floor_boundary("\xe6\x97\xa5\xe6\x9c\xac", 6, 4) == 3);
    /* cap lands exactly on a continuation byte start edge: no backoff */
    OT_EXPECT(optics_window_utf8_floor_boundary("\xe6\x97\xa5\xe6\x9c\xac", 6, 3) == 3);

    /* --- append --- */
    char buf[8];

    /* appends within capacity */
    buf[0] = '\0';
    OT_EXPECT(optics_window_utf8_append(buf, sizeof buf, "abc", 3) == 3);
    OT_EXPECT_STR_EQ(buf, "abc");

    /* appends on a code-point boundary when full */
    OT_EXPECT(optics_window_utf8_append(buf, sizeof buf,
                                        "\xc3\xa9"
                                        "zzw",
                                        5) == 4); /* ézz, w cut */
    OT_EXPECT_STR_EQ(buf, "abc\xc3\xa9zz");

    /* no room left: appends nothing, buffer stays NUL-terminated */
    OT_EXPECT(optics_window_utf8_append(buf, sizeof buf, "x", 1) == 0);
    OT_EXPECT_STR_EQ(buf, "abc\xc3\xa9zz");

    /* oversized single append is boundary-truncated, not dropped */
    buf[0] = '\0';
    OT_EXPECT(optics_window_utf8_append(buf, 5,
                                        "a\xc3\xa9"
                                        "bcd",
                                        6) == 4); /* room = 4: "aéb" */
    OT_EXPECT_STR_EQ(buf, "a\xc3\xa9"
                          "b");

    /* --- copy --- */
    optics_window_utf8_copy(buf, sizeof buf, "h\xc3\xa9llo");
    OT_EXPECT_STR_EQ(buf, "h\xc3\xa9llo");
    optics_window_utf8_copy(buf, 4, "h\xc3\xa9llo"); /* cap-1 = 3: "hé" exactly */
    OT_EXPECT_STR_EQ(buf, "h\xc3\xa9");
    optics_window_utf8_copy(buf, 3, "h\xc3\xa9llo"); /* cap-1 = 2: é splits → "h" */
    OT_EXPECT_STR_EQ(buf, "h");
    optics_window_utf8_copy(buf, sizeof buf, nullptr);
    OT_EXPECT_STR_EQ(buf, "");

    /* --- optics_window_input staging sizes (the buffers the backends clip into) ---
     * text_utf8 grew to 256 for full-sentence IME conversion and preedit to
     * OPTICS_WINDOW_PREEDIT_MAX=256; the Wayland accumulator mirrors these sizes and
     * static_asserts against them, so pin the ui side here. */
    OT_EXPECT(sizeof((optics_window_input *)0)->text_utf8 == 256);
    OT_EXPECT(sizeof((optics_window_input *)0)->preedit_utf8 == 256);
    OT_EXPECT(OPTICS_WINDOW_PREEDIT_MAX == 256);

    /* A full-sentence IME commit staged at the new size: 300 bytes into a
     * 256 buffer keeps 255 (NUL takes the last byte), boundary-clean. */
    char big[sizeof((optics_window_input *)0)->text_utf8];
    char src[300];
    memset(src, 'a', sizeof src - 1);
    src[sizeof src - 1] = '\0';
    big[0] = '\0';
    OT_EXPECT(optics_window_utf8_append(big, sizeof big, src, sizeof src - 1) == sizeof big - 1);
    OT_EXPECT(strlen(big) == sizeof big - 1);
    /* …and with a multi-byte char straddling the edge: 252 × 'a' + "日本"
     * (6 bytes) = 258 bytes; room is 255, so 日 lands whole at 252–254 and
     * 本 is dropped whole — the cut stays on the code-point boundary. */
    big[0] = '\0';
    memset(src, 'a', 252);
    memcpy(src + 252, "\xe6\x97\xa5\xe6\x9c\xac", 6);
    src[258] = '\0';
    OT_EXPECT(optics_window_utf8_append(big, sizeof big, src, 258) == 255);
    OT_EXPECT(strlen(big) == 255);
    OT_EXPECT(memcmp(big + 252, "\xe6\x97\xa5", 3) == 0);

    /* --- text memento (report-only-on-change for IME surrounding text) --- */
    char *mem = nullptr;
    size_t mem_len = 0;
    uint32_t mem_cursor = 0;

    /* first report: always due */
    OT_EXPECT(optics_window_text_memento_update(&mem, &mem_len, &mem_cursor, "hello", 5, 5) ==
              true);
    OT_EXPECT(mem_len == 5 && mem_cursor == 5);
    OT_EXPECT(mem && memcmp(mem, "hello", 5) == 0);
    /* identical text + cursor: not due */
    OT_EXPECT(optics_window_text_memento_update(&mem, &mem_len, &mem_cursor, "hello", 5, 5) ==
              false);
    /* cursor moved: due */
    OT_EXPECT(optics_window_text_memento_update(&mem, &mem_len, &mem_cursor, "hello", 5, 3) ==
              true);
    OT_EXPECT(mem_cursor == 3);
    /* text changed, same cursor: due */
    OT_EXPECT(optics_window_text_memento_update(&mem, &mem_len, &mem_cursor, "hellp", 5, 3) ==
              true);
    OT_EXPECT(memcmp(mem, "hellp", 5) == 0);
    /* length changed: due */
    OT_EXPECT(optics_window_text_memento_update(&mem, &mem_len, &mem_cursor, "hellp!", 6, 3) ==
              true);
    OT_EXPECT(mem_len == 6);
    /* empty text is a valid report */
    OT_EXPECT(optics_window_text_memento_update(&mem, &mem_len, &mem_cursor, "", 0, 0) == true);
    OT_EXPECT(mem_len == 0 && mem_cursor == 0);
    OT_EXPECT(optics_window_text_memento_update(&mem, &mem_len, &mem_cursor, "", 0, 0) == false);
    /* clear forgets the copy: the next report is due even if identical */
    optics_window_text_memento_clear(&mem, &mem_len, &mem_cursor);
    OT_EXPECT(mem == nullptr && mem_len == 0 && mem_cursor == 0);
    OT_EXPECT(optics_window_text_memento_update(&mem, &mem_len, &mem_cursor, "", 0, 0) == true);
    optics_window_text_memento_clear(&mem, &mem_len, &mem_cursor);

    /* --- optics_window_cp_is_text: what the backends deliver as committed text ---
     *
     * C0 controls are not text (the key event carries them), and neither
     * is DEL 0x7f — the Delete keysym's xkb UTF-8 mapping and Win32's
     * WM_CHAR for Ctrl+Backspace are both exactly 0x7f. This is the
     * regression pin for the "Delete inserts garbage" bug. */
    OT_EXPECT(optics_window_cp_is_text(0x00) == false);   /* NUL */
    OT_EXPECT(optics_window_cp_is_text(0x08) == false);   /* BS — BackSpace key */
    OT_EXPECT(optics_window_cp_is_text(0x09) == false);   /* HT — Tab key */
    OT_EXPECT(optics_window_cp_is_text(0x0a) == false);   /* LF */
    OT_EXPECT(optics_window_cp_is_text(0x0d) == false);   /* CR — Return key */
    OT_EXPECT(optics_window_cp_is_text(0x1b) == false);   /* ESC */
    OT_EXPECT(optics_window_cp_is_text(0x1f) == false);   /* US — last C0 */
    OT_EXPECT(optics_window_cp_is_text(0x7f) == false);   /* DEL — Delete key / Ctrl+BS */
    OT_EXPECT(optics_window_cp_is_text(0x20) == true);    /* space is text */
    OT_EXPECT(optics_window_cp_is_text(0x41) == true);    /* 'A' */
    OT_EXPECT(optics_window_cp_is_text(0x7e) == true);    /* '~' — last printable ASCII */
    OT_EXPECT(optics_window_cp_is_text(0x80) == true);    /* C1 stays text (IME/WM_CHAR) */
    OT_EXPECT(optics_window_cp_is_text(0x00e9) == true);  /* é */
    OT_EXPECT(optics_window_cp_is_text(0x4e2d) == true);  /* 中 */
    OT_EXPECT(optics_window_cp_is_text(0x1f600) == true); /* 😀 */

    /* Native keyboard commits encode complete scalar values only. */
    char bytes[4];
    OT_EXPECT(optics_window_encode_text_cp('A', bytes) == 1 && bytes[0] == 'A');
    OT_EXPECT(optics_window_encode_text_cp(0xe9, bytes) == 2 && memcmp(bytes, "\xc3\xa9", 2) == 0);
    OT_EXPECT(optics_window_encode_text_cp(0x4e2d, bytes) == 3 &&
              memcmp(bytes, "\xe4\xb8\xad", 3) == 0);
    OT_EXPECT(optics_window_encode_text_cp(0x1f600, bytes) == 4 &&
              memcmp(bytes, "\xf0\x9f\x98\x80", 4) == 0);
    OT_EXPECT(optics_window_encode_text_cp('\t', bytes) == 0);
    OT_EXPECT(optics_window_encode_text_cp(0x7f, bytes) == 0);
    OT_EXPECT(optics_window_encode_text_cp(0xd800, bytes) == 0);
    OT_EXPECT(optics_window_encode_text_cp(0xdfff, bytes) == 0);
    OT_EXPECT(optics_window_encode_text_cp(0x110000, bytes) == 0);

    return OT_REPORT();
}
