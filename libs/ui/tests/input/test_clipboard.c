/* test_clipboard.c — host clipboard interface, paste delivery, caret
 * default and the focused-widget text context (ADR-0036). */

#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui.h>
#include <string.h>

/* ---- recording host clipboard ---- */

typedef struct host_clip {
    char copied[64];
    size_t copied_len;
    int request_count;
} host_clip;

static void host_set_text(const char *utf8, size_t len, void *user) {
    host_clip *h = user;
    size_t n = len < sizeof h->copied - 1 ? len : sizeof h->copied - 1;
    memcpy(h->copied, utf8, n);
    h->copied[n] = '\0';
    h->copied_len = n;
}
static void host_request_text(void *user) {
    ((host_clip *)user)->request_count++;
}

static void test_copy_and_request(void) {
    host_clip host = {};
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){.clipboard = {.set_text = host_set_text,
                                                               .request_text = host_request_text,
                                                               .user = &host}},
                               &ui) == OPTICS_GFX_OK);

    /* copy forwards to host.set_text */
    optics_ui_copy(ui, &(optics_ui_copy_opts){.utf8 = "hello", .len = 5});
    OT_EXPECT(host.copied_len == 5);
    OT_EXPECT(strcmp(host.copied, "hello") == 0);

    /* request forwards to host.request_text */
    optics_ui_request_paste(ui);
    optics_ui_request_paste(ui);
    OT_EXPECT(host.request_count == 2);

    /* no-args / zero-len are safe no-ops */
    optics_ui_copy(ui, nullptr);
    optics_ui_copy(ui, &(optics_ui_copy_opts){.utf8 = "x", .len = 0});
    OT_EXPECT(host.copied_len == 5);

    optics_ui_release(ui);
}

static void test_copy_without_clipboard_is_noop(void) {
    /* No clipboard supplied → all clipboard calls must be safe no-ops. */
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_copy(ui, &(optics_ui_copy_opts){.utf8 = "x", .len = 1});
    optics_ui_request_paste(ui);
    optics_ui_paste(ui,
                    &(optics_ui_paste_opts){.utf8 = "y", .len = 1}); /* queues but no consumer */
    optics_ui_release(ui);
}

/* A paste drained into a short buffer ends on a code point boundary. */
static void test_take_paste_keeps_utf8_whole(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_paste(ui, &(optics_ui_paste_opts){.utf8 = "a\xc3\xa9", .len = 3});
    char tiny[3] = {};
    OT_EXPECT(optics_ui_take_paste(ui, &(optics_ui_take_paste_opts){.dst = tiny, .cap = 3}) == 1);
    OT_EXPECT(strcmp(tiny, "a") == 0);
    optics_ui_release(ui);
}

static void test_paste_target_lifetime(void) {
    optics_ui *ui = nullptr;
    OT_REQUIRE(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    char buf[8] = {};
    const optics_ui_take_paste_opts take = {.dst = buf, .cap = sizeof buf};
    const optics_ui_paste_opts payload = {.utf8 = "one", .len = 3};

    /* A second request must never redirect text already in the queue. */
    optics_ui_set_focus(ui, 1);
    optics_ui_request_paste(ui);
    optics_ui_paste(ui, &payload);
    optics_ui_set_focus(ui, 2);
    optics_ui_request_paste(ui);
    OT_EXPECT(optics_ui_take_paste(ui, &take) == 0);
    optics_ui_paste(ui, &payload);
    OT_EXPECT(optics_ui_take_paste(ui, &take) == 3);

    /* A fulfilled or cancelled request leaves direct delivery unbound. */
    optics_ui_set_focus(ui, 0);
    optics_ui_paste(ui, &payload);
    OT_EXPECT(optics_ui_take_paste(ui, &take) == 3);
    optics_ui_set_focus(ui, 1);
    optics_ui_request_paste(ui);
    optics_ui_paste(ui, nullptr);
    optics_ui_set_focus(ui, 0);
    optics_ui_paste(ui, &payload);
    OT_EXPECT(optics_ui_take_paste(ui, &take) == 3);
    OT_EXPECT_STR_EQ(buf, "one");
    OT_EXPECT(optics_ui_take_paste(ui, &take) == 0);
    optics_ui_release(ui);
}

static void test_caret_rect_default_zero(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_input in = {.display_size = {100, 100}, .dt_seconds = 0.016f};
    optics_ui_begin(ui, &in);
    optics_ui_test_end(ui);
    optics_gfx_rect c = optics_ui_caret_rect(ui);
    OT_EXPECT(c.x == 0 && c.y == 0 && c.w == 0 && c.h == 0);
    optics_ui_release(ui);
}

/* ---- focused-widget text context (optics_ui_text_context_get, ADR-0036) ---- */

static void test_text_context_default_null(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_input in = {.display_size = {100, 100}, .dt_seconds = 0.016f};
    optics_ui_begin(ui, &in);
    optics_ui_test_end(ui);
    optics_ui_text_context tc = optics_ui_text_context_get(ui);
    OT_EXPECT(tc.utf8 == nullptr);
    OT_EXPECT(tc.len == 0 && tc.cursor == 0 && tc.multiline == false);
    optics_ui_release(ui);
}

/* A focused single-line field reports its buffer and caret offset.
 * The context clears when the frame contains no text widget. */
static void test_text_context_textfield(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_input in = {.display_size = {100, 100}, .dt_seconds = 0.016f};

    char buf[64] = "hello";
    /* frame 1: enter; frame 2: focus explicitly */
    optics_ui_begin(ui, &in);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf});
    optics_ui_test_end(ui);
    optics_ui_begin(ui, &in);
    optics_ui_set_focus(ui, optics_ui_current_id(ui, "tf"));
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf});
    optics_ui_test_end(ui);

    /* frame 3: caret to end (EOL = 5) */
    optics_ui_input end = in;
    end.key_count = 1;
    end.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_END, .pressed = true};
    optics_ui_begin(ui, &end);
    optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "tf"}, .buf = buf, .cap = sizeof buf});
    optics_ui_test_end(ui);

    optics_ui_text_context tc = optics_ui_text_context_get(ui);
    OT_EXPECT(tc.utf8 == buf);
    OT_EXPECT(tc.len == 5);
    OT_EXPECT(tc.cursor == 5);
    OT_EXPECT(tc.multiline == false);

    /* frame 4: no text widget built — the context is cleared again */
    optics_ui_begin(ui, &in);
    optics_ui_test_end(ui);
    tc = optics_ui_text_context_get(ui);
    OT_EXPECT(tc.utf8 == nullptr);
    OT_EXPECT(tc.len == 0 && tc.cursor == 0 && tc.multiline == false);

    optics_ui_release(ui);
}

/* A focused multiline field reports multiline=true. */
static void test_text_context_textarea(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_input in = {.display_size = {100, 100}, .dt_seconds = 0.016f};

    char buf[64] = "ab\ncd";
    optics_ui_begin(ui, &in);
    optics_ui_textedit(ui, &(optics_ui_textedit_opts){.box = {.id = "ta", .min_height = 80.0f},
                                                      .buf = buf,
                                                      .cap = sizeof buf,
                                                      .multiline = true});
    optics_ui_test_end(ui);
    optics_ui_begin(ui, &in);
    optics_ui_set_focus(ui, optics_ui_current_id(ui, "ta"));
    optics_ui_textedit(ui, &(optics_ui_textedit_opts){.box = {.id = "ta", .min_height = 80.0f},
                                                      .buf = buf,
                                                      .cap = sizeof buf,
                                                      .multiline = true});
    optics_ui_test_end(ui);

    optics_ui_text_context tc = optics_ui_text_context_get(ui);
    OT_EXPECT(tc.utf8 == buf);
    OT_EXPECT(tc.len == 5);
    OT_EXPECT(tc.cursor == 0);
    OT_EXPECT(tc.multiline == true);

    /* no text widget built — cleared again */
    optics_ui_begin(ui, &in);
    optics_ui_test_end(ui);
    tc = optics_ui_text_context_get(ui);
    OT_EXPECT(tc.utf8 == nullptr);

    optics_ui_release(ui);
}

/* App-owned editing surface (custom canvas editor) reports its own surrounding
 * text via optics_ui_set_text_context (ADR-0178). The slice is arena-copied so
 * the caller's stack buffer does not need to outlive the build closure. */
static void test_host_set_text_context(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    optics_ui_input in = {.display_size = {200, 120}, .dt_seconds = 0.016f};

    optics_ui_begin(ui, &in);
    {
        char stack_buf[32] = "hello world";
        optics_ui_set_text_context(ui, &(optics_ui_text_context_opts){.utf8 = stack_buf,
                                                                      .len = 11,
                                                                      .cursor = 999, /* clamped */
                                                                      .multiline = true});
        memset(stack_buf, 'X', sizeof stack_buf);
    }
    optics_ui_test_end(ui);

    optics_ui_text_context tc = optics_ui_text_context_get(ui);
    OT_REQUIRE(tc.utf8 != nullptr);
    OT_EXPECT(tc.len == 11);
    OT_EXPECT(tc.cursor == 11);
    OT_EXPECT(tc.multiline == true);
    OT_EXPECT(memcmp(tc.utf8, "hello world", 11) == 0);

    /* Next frame without reporting clears the context automatically. */
    optics_ui_begin(ui, &in);
    optics_ui_test_end(ui);
    tc = optics_ui_text_context_get(ui);
    OT_EXPECT(tc.utf8 == nullptr);
    OT_EXPECT(tc.len == 0 && tc.cursor == 0 && tc.multiline == false);

    optics_ui_release(ui);
}

/* Arena exhaustion must drop the context, never report `len` bytes over a
 * shorter buffer (the platform IME would read past its end). */
static void test_host_set_text_context_arena_exhaustion(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){.arena_bytes = 4096}, &ui) == OPTICS_GFX_OK);
    optics_ui_input in = {.display_size = {200, 120}, .dt_seconds = 0.016f};
    static char huge[64 * 1024];
    memset(huge, 'a', sizeof huge);

    optics_ui_begin(ui, &in);
    optics_ui_set_text_context(ui, &(optics_ui_text_context_opts){
                                       .utf8 = huge, .len = (uint32_t)sizeof huge, .cursor = 3});
    optics_ui_text_context tc = optics_ui_text_context_get(ui);
    OT_EXPECT(tc.utf8 == nullptr);
    OT_EXPECT(tc.len == 0 && tc.cursor == 0);
    optics_ui_end(ui);
    OT_EXPECT(optics_ui_test_overflow(ui) == OPTICS_UI_OVERFLOW_ARENA);
    optics_ui_release(ui);
}

int main(void) {
    test_paste_target_lifetime();
    test_take_paste_keeps_utf8_whole();
    test_copy_and_request();
    test_copy_without_clipboard_is_noop();
    test_caret_rect_default_zero();
    test_text_context_default_null();
    test_text_context_textfield();
    test_text_context_textarea();
    test_host_set_text_context();
    test_host_set_text_context_arena_exhaustion();
    return OT_REPORT();
}
