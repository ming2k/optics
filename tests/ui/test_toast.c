/* test_toast.c — bounded notification queue and its band stack (ADR-0188). */

#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui/patterns.h>

#include <string.h>

static uint32_t frame(optics_ui *ui, optics_ui_toast_queue *q, float dt) {
    optics_ui_input in = {.display_size = {400, 300}, .dt_seconds = dt};
    optics_ui_begin(ui, &in);
    const uint32_t n = optics_ui_toast(ui, &(optics_ui_toast_opts){.queue = q});
    optics_ui_test_end(ui);
    return n;
}

static void push(optics_ui_toast_queue *q, const char *text, optics_ui_toast_level level,
                 float duration) {
    optics_ui_toast_push(q, &(optics_ui_toast_desc){
                                .text = text,
                                .level = level,
                                .duration_s = duration,
                            });
}

int main(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(ui != nullptr);

    optics_ui_toast_queue q = {};

    /* Push copies and stamps identity + default duration. */
    push(&q, "Saved", OPTICS_UI_TOAST_SUCCESS, 1.0f);
    OT_EXPECT(q.count == 1);
    OT_EXPECT(strcmp(q.items[0].text, "Saved") == 0);
    OT_EXPECT(q.items[0].level == OPTICS_UI_TOAST_SUCCESS);
    OT_EXPECT(q.items[0].remaining_s == 1.0f);
    OT_EXPECT(q.items[0].serial == 0);

    /* Two toasts render; one expires first and is dropped before layout. */
    push(&q, "Disk almost full", OPTICS_UI_TOAST_WARNING, 0.5f);
    OT_EXPECT(frame(ui, &q, 0.016f) == 2);

    /* The stack is a BAND_NOTIFY overlay docked bottom-right. A hit inside a
     * card resolves to the card's child, which inherits the band from the ABS
     * root at capture time; walk up to the placed ancestor. */
    optics_ui_node *hit = optics_ui_node_at(ui, (optics_gfx_point){200.0f, 261.0f});
    OT_REQUIRE(hit != nullptr);
    optics_ui_band band = OPTICS_UI_BAND_BASE;
    for (optics_ui_node *n = hit; n; n = optics_ui_node_parent(n)) {
        if (optics_ui_node_band(n) != OPTICS_UI_BAND_BASE) {
            band = optics_ui_node_band(n);
            break;
        }
    }
    OT_EXPECT(band == OPTICS_UI_BAND_NOTIFY);

    OT_EXPECT(frame(ui, &q, 0.6f) == 1); /* warning expired */
    OT_EXPECT(strcmp(q.items[0].text, "Saved") == 0);
    OT_EXPECT(frame(ui, &q, 0.5f) == 0); /* success expired */
    OT_EXPECT(q.count == 0);

    /* Capacity: a burst drops the OLDEST, never the newest. */
    push(&q, "m0", OPTICS_UI_TOAST_INFO, 10.0f);
    push(&q, "m1", OPTICS_UI_TOAST_INFO, 10.0f);
    push(&q, "m2", OPTICS_UI_TOAST_INFO, 10.0f);
    push(&q, "m3", OPTICS_UI_TOAST_INFO, 10.0f);
    push(&q, "m4", OPTICS_UI_TOAST_INFO, 10.0f);
    OT_EXPECT(q.count == OPTICS_UI_TOAST_CAPACITY);
    OT_EXPECT(strcmp(q.items[0].text, "m1") == 0);
    OT_EXPECT(strcmp(q.items[3].text, "m4") == 0);

    /* The close affordance dismisses its card. Render once so the row has a
     * rect, then click the trailing edge of the first card. */
    OT_EXPECT(frame(ui, &q, 0.016f) == OPTICS_UI_TOAST_CAPACITY);
    optics_ui_input in = {.display_size = {400, 300}, .dt_seconds = 0.016f};
    const float stack_h = 4.0f * 46.0f + 3.0f * 8.0f;
    const optics_gfx_point close = {368.0f, 300.0f - 16.0f - stack_h + 23.0f};
    in.cursor = close;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    (void)optics_ui_toast(ui, &(optics_ui_toast_opts){.queue = &q});
    optics_ui_test_end(ui);

    in = (optics_ui_input){.display_size = {400, 300}, .dt_seconds = 0.016f};
    in.cursor = close;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &in);
    (void)optics_ui_toast(ui, &(optics_ui_toast_opts){.queue = &q});
    optics_ui_test_end(ui);
    OT_EXPECT(q.count == OPTICS_UI_TOAST_CAPACITY - 1);
    OT_EXPECT(strcmp(q.items[0].text, "m2") == 0);

    /* Truncation keeps UTF-8 whole: a 3-byte "€" straddling the cap is
     * dropped entirely rather than split. */
    {
        optics_ui_toast_queue u = {};
        char text[OPTICS_UI_TOAST_TEXT_MAX + 4];
        memset(text, 'x', OPTICS_UI_TOAST_TEXT_MAX - 2u);
        memcpy(text + OPTICS_UI_TOAST_TEXT_MAX - 2u, "\xe2\x82\xac", 4); /* € + NUL */
        optics_ui_toast_push(&u, &(optics_ui_toast_desc){.text = text});
        OT_EXPECT(strlen(u.items[0].text) == OPTICS_UI_TOAST_TEXT_MAX - 2u);
    }

    /* Contract: null queue/text is inert. */
    optics_ui_toast_push(nullptr, &(optics_ui_toast_desc){.text = "x"});
    optics_ui_toast_push(&q, nullptr);
    optics_ui_toast_push(&q, &(optics_ui_toast_desc){.text = ""});
    OT_EXPECT(optics_ui_toast(nullptr, nullptr) == 0);

    optics_ui_release(ui);
    return OT_REPORT();
}
