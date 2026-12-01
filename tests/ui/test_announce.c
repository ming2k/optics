/* test_announce.c — live-region channel ring semantics (ADR-0191). */

#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui.h>
#include <stdio.h>
#include <string.h>

static void push(optics_ui *ui, const char *text, optics_ui_announcement_priority prio) {
    optics_ui_announce(ui, &(optics_ui_announce_opts){.text = text, .priority = prio});
}

static bool take(optics_ui *ui, char *out, size_t cap, optics_ui_announcement_priority *prio) {
    return optics_ui_take_announcement(
        ui, &(optics_ui_take_announcement_opts){.out = out, .capacity = cap, .out_priority = prio});
}

int main(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(ui != nullptr);

    char text[512];
    optics_ui_announcement_priority prio = OPTICS_UI_ANNOUNCEMENT_POLITE;

    /* Empty ring drains nothing. */
    OT_EXPECT(!take(ui, text, sizeof text, &prio));

    /* FIFO order and priority preservation. */
    push(ui, "Saved", OPTICS_UI_ANNOUNCEMENT_POLITE);
    push(ui, "Disk full", OPTICS_UI_ANNOUNCEMENT_ASSERTIVE);
    optics_ui_stats stats = {};
    OT_EXPECT(optics_ui_get_stats(ui, &stats));
    OT_EXPECT(stats.pending_announcements == 2);
    OT_EXPECT(take(ui, text, sizeof text, &prio));
    OT_EXPECT(strcmp(text, "Saved") == 0);
    OT_EXPECT(prio == OPTICS_UI_ANNOUNCEMENT_POLITE);
    OT_EXPECT(take(ui, text, sizeof text, &prio));
    OT_EXPECT(strcmp(text, "Disk full") == 0);
    OT_EXPECT(prio == OPTICS_UI_ANNOUNCEMENT_ASSERTIVE);
    OT_EXPECT(!take(ui, text, sizeof text, &prio));

    /* A full ring drops the OLDEST: the newest message survives. */
    for (int i = 0; i < 5; i++) {
        char msg[16];
        snprintf(msg, sizeof msg, "m%d", i);
        push(ui, msg, OPTICS_UI_ANNOUNCEMENT_POLITE);
    }
    OT_EXPECT(take(ui, text, sizeof text, nullptr));
    OT_EXPECT(strcmp(text, "m1") == 0);
    OT_EXPECT(take(ui, text, sizeof text, nullptr));
    OT_EXPECT(strcmp(text, "m2") == 0);
    OT_EXPECT(take(ui, text, sizeof text, nullptr));
    OT_EXPECT(take(ui, text, sizeof text, nullptr));
    OT_EXPECT(strcmp(text, "m4") == 0);
    OT_EXPECT(!take(ui, text, sizeof text, nullptr));

    /* The drain buffer bounds the copy; the ring keeps the rest. */
    char big[400];
    memset(big, 'x', sizeof big - 1);
    big[sizeof big - 1] = '\0';
    push(ui, big, OPTICS_UI_ANNOUNCEMENT_POLITE);
    char small[8];
    OT_EXPECT(take(ui, small, sizeof small, nullptr));
    OT_EXPECT(strlen(small) == sizeof small - 1);
    OT_EXPECT(!take(ui, text, sizeof text, nullptr)); /* consumed, not re-queued */

    /* Truncation never splits a UTF-8 sequence: "é" is two bytes, so a
     * 3-byte drain buffer (2 + NUL) cannot hold "aé" and stops at "a". */
    push(ui, "a\xc3\xa9\xc3\xa9", OPTICS_UI_ANNOUNCEMENT_POLITE);
    char tiny[3];
    OT_EXPECT(take(ui, tiny, sizeof tiny, nullptr));
    OT_EXPECT(strcmp(tiny, "a") == 0);
    {
        char longer[OPTICS_UI_ANNOUNCEMENT_TEXT_MAX + 8];
        longer[0] = 'a';
        for (size_t i = 1; i + 1 < sizeof longer; i += 2) {
            longer[i] = (char)0xc3;
            longer[i + 1] = (char)0xa9;
        }
        longer[sizeof longer - 1] = '\0';
        push(ui, longer, OPTICS_UI_ANNOUNCEMENT_POLITE);
        char got[OPTICS_UI_ANNOUNCEMENT_TEXT_MAX];
        OT_EXPECT(take(ui, got, sizeof got, nullptr));
        const size_t g = strlen(got);
        OT_EXPECT(g <= OPTICS_UI_ANNOUNCEMENT_TEXT_MAX - 1u);
        OT_EXPECT(g % 2 == 1); /* 'a' plus whole two-byte sequences only */
    }

    /* An unknown priority is delivered as polite. */
    push(ui, "p", (optics_ui_announcement_priority)7);
    optics_ui_announcement_priority p7 = OPTICS_UI_ANNOUNCEMENT_ASSERTIVE;
    OT_EXPECT(take(ui, text, sizeof text, &p7));
    OT_EXPECT(p7 == OPTICS_UI_ANNOUNCEMENT_POLITE);

    /* Inert arguments. */
    optics_ui_announce(nullptr, &(optics_ui_announce_opts){.text = "x"});
    optics_ui_announce(ui, nullptr);
    optics_ui_announce(ui, &(optics_ui_announce_opts){.text = ""});
    OT_EXPECT(!optics_ui_take_announcement(ui, nullptr));
    OT_EXPECT(!take(ui, nullptr, 8, nullptr));
    OT_EXPECT(!take(ui, text, 0, nullptr));

    optics_ui_release(ui);
    return OT_REPORT();
}
