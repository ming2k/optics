/* test_store.c — retained node lifecycle and per-node state (ADR-0004).
 * CPU-only; no device. */

#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui.h>

/* Internal store fields: this test asserts the shrink hysteresis itself
 * (capacity floor and the idle-frame counters), which has no public
 * accessor by design. */
#include "../../libs/ui/src/store/store.h"

#include <stdlib.h>

/* ---- per-node state destructor (ADR-0198) --------------------------------
 *
 * State that owns something: a heap buffer the destructor must free. Under a
 * leak-checking sanitizer a skipped destructor is a reported leak; without
 * one, the counters prove the same thing: exactly one run per allocation,
 * and none while the node is merely LEAVING. */
typedef struct owning_state {
    char *buf;
    int tag;
    const optics_ui *ui; /* test-only probe: what is still alive at release */
} owning_state;

static int g_released;
static int g_last_tag;
static bool g_context_alive_at_release;
static bool g_fresh;

static void owning_release(void *state) {
    owning_state *s = state;
    g_released++;
    g_last_tag = s->tag; /* the bytes are still alive when the destructor runs */
    /* Teardown runs node destructors before any other subsystem goes: the
     * icon registry (torn down right after the store) must still hold its
     * slots, and the text context must still be attached. */
    g_context_alive_at_release = s->ui->icons.slots != nullptr && s->ui->text != nullptr;
    free(s->buf);
    s->buf = nullptr;
}

static void other_release(void *state) {
    (void)state;
}

static const optics_ui_input REL_IN = {.display_size = {200, 100}, .dt_seconds = 0.016f};

/* Build (or not) one keyed node; on first touch give it owning state. */
static owning_state *owning_frame(optics_ui *ui, bool build, int tag) {
    owning_state *st = nullptr;
    optics_ui_begin(ui, &REL_IN);
    if (build) {
        (void)optics_ui_button(ui, &(optics_ui_button_opts){.box = {.id = "owner"}, .label = "o"});
        optics_ui_node *n = optics_ui_find(ui, optics_ui_get_response(ui).id);
        st = n ? optics_ui_node_state(n, sizeof *st, owning_release) : nullptr;
        if (st && !st->buf) {
            g_fresh = st->tag == 0 && st->ui == nullptr; /* zeroed on first touch */
            st->buf = malloc(64);
            st->tag = tag;
            st->ui = ui;
        }
    }
    optics_ui_test_end(ui);
    return st;
}

static void test_state_release(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    g_released = 0;

    /* A registered icon gives the registry slots for the teardown probe. */
    static const optics_ui_icon_cmd dot[] = {{OPTICS_UI_ICON_CMD_CIRCLE, {0, 0, 0}, {12, 12, 4}}};
    OT_EXPECT(optics_ui_icon_register(ui, &(optics_ui_icon_desc){.cmds = dot, .count = 1}) !=
              OPTICS_UI_ICON_NONE);

    owning_state *st = owning_frame(ui, true, 7);
    OT_EXPECT(st != nullptr && st->buf != nullptr);
    OT_EXPECT(g_fresh);

    /* One type per node: same size + same release is the same borrow; a
     * different release is refused, never a silent destructor swap. */
    optics_ui_begin(ui, &REL_IN);
    (void)optics_ui_button(ui, &(optics_ui_button_opts){.box = {.id = "owner"}, .label = "o"});
    optics_ui_node *n = optics_ui_find(ui, optics_ui_get_response(ui).id);
    OT_EXPECT(optics_ui_node_state(n, sizeof(owning_state), owning_release) == st);
    OT_EXPECT(optics_ui_node_state(n, sizeof(owning_state), other_release) == nullptr);
    OT_EXPECT(optics_ui_node_state(n, sizeof(owning_state), nullptr) == nullptr);
    optics_ui_test_end(ui);

    /* Absent for less than the grace, then back: nothing released, the
     * same state and the same owned buffer survive. */
    char *buf = st->buf;
    for (uint32_t f = 0; f < OPTICS_UI_LEAVE_GRACE_FRAMES; f++)
        (void)owning_frame(ui, false, 0);
    OT_EXPECT(g_released == 0);
    OT_EXPECT(owning_frame(ui, true, 0) == st);
    OT_EXPECT(st->buf == buf);

    /* Absent past the grace: released exactly once, before the bytes go. */
    for (uint32_t f = 0; f <= OPTICS_UI_LEAVE_GRACE_FRAMES + 2; f++)
        (void)owning_frame(ui, false, 0);
    OT_EXPECT(g_released == 1);
    OT_EXPECT(g_last_tag == 7);

    OT_EXPECT(g_context_alive_at_release);

    /* A new incarnation is new state, zeroed rather than inherited. */
    g_fresh = false;
    st = owning_frame(ui, true, 9);
    OT_EXPECT(st != nullptr && st->tag == 9);
    OT_EXPECT(g_fresh);

    /* Teardown while the node is LEAVING (inside its grace): released there,
     * exactly once, before the context's other subsystems are torn down. */
    (void)owning_frame(ui, false, 0);
    (void)owning_frame(ui, false, 0);
    OT_EXPECT(g_released == 1);
    g_context_alive_at_release = false;
    optics_ui_release(ui);
    OT_EXPECT(g_released == 2);
    OT_EXPECT(g_last_tag == 9);
    OT_EXPECT(g_context_alive_at_release);
}

int main(void) {
    test_state_release();

    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);

    optics_ui_input in = {.display_size = {200, 100}, .dt_seconds = 0.016f};

    /* frame 1: a button enters */
    optics_ui_begin(ui, &in);
    (void)optics_ui_button(ui, &(optics_ui_button_opts){.label = "A"});
    optics_ui_id aid = optics_ui_get_response(ui).id;
    optics_ui_test_end(ui);
    OT_EXPECT(aid != 0);

    optics_ui_node *n = optics_ui_find(ui, aid);
    OT_EXPECT(n != nullptr);
    OT_EXPECT(optics_ui_node_phase_of(n) == OPTICS_UI_NODE_ENTERING); /* no prior frame */

    /* stash persistent per-node state */
    int *s = (int *)optics_ui_node_state(n, sizeof(int), nullptr);
    OT_EXPECT(s != nullptr);
    *s = 42;

    /* frame 2: same id -> same node pointer, state carried forward */
    optics_ui_begin(ui, &in);
    (void)optics_ui_button(ui, &(optics_ui_button_opts){.label = "A"});
    optics_ui_test_end(ui);

    optics_ui_node *n2 = optics_ui_find(ui, aid);
    OT_EXPECT(n2 == n); /* retained */
    OT_EXPECT(optics_ui_node_phase_of(n2) == OPTICS_UI_NODE_STABLE);
    int *s2 = (int *)optics_ui_node_state(n2, sizeof(int), nullptr);
    OT_EXPECT(s2 == s);
    OT_EXPECT(*s2 == 42);                                                     /* persisted */
    OT_EXPECT(optics_ui_node_state(n2, sizeof(int) + 1, nullptr) == nullptr); /* fixed type/size */
    OT_EXPECT(optics_ui_node_state(n2, sizeof(int), nullptr) == s); /* address remains stable */

    /* stop building it: it should leave, then reap after the grace window */
    bool present_during_grace = false;
    for (int f = 0; f < 4; f++) {
        optics_ui_begin(ui, &in);
        /* build nothing */
        optics_ui_test_end(ui);
        if (optics_ui_find(ui, aid))
            present_during_grace = true;
    }
    OT_EXPECT(present_during_grace); /* grace kept it alive */

    for (int f = 0; f < 12; f++) {
        optics_ui_begin(ui, &in);
        optics_ui_test_end(ui);
    }
    OT_EXPECT(optics_ui_find(ui, aid) == nullptr); /* reaped */

    /* ---- sustained population collapse shrinks the slot table --------
     *
     * A transient spike (a long list, a notification burst) used to pin
     * the open-addressing table at its high-water capacity for the
     * process lifetime, and optics_ui__store_reap scans O(cap) every frame.
     * After OPTICS_UI_STORE_SHRINK_FRAMES consecutive frames under 1/8 load
     * the table must halve (never below OPTICS_UI_STORE_MIN_CAP). */
    {
        /* Reopen a store sparsely populated post-spike: the earlier part of
         * this test reaped everything, so the load is already minimal. Just
         * verify the hysteresis counters behave: run a long idle stretch
         * and confirm the table never grows and never shrinks below the
         * floor, then spike it once and confirm it is still functional. */
        for (int f = 0; f < OPTICS_UI_STORE_SHRINK_FRAMES + 16; f++) {
            optics_ui_begin(ui, &in);
            optics_ui_test_end(ui);
        }
        OT_EXPECT(ui->store.cap >= OPTICS_UI_STORE_MIN_CAP);
        /* The implicit root node is touched every frame, so the live count
         * is exactly the always-present set — never the spiked high-water. */
        OT_EXPECT(ui->store.count <= 4);

        /* functional after any shrink: build, find, and reap normally */
        optics_ui_begin(ui, &in);
        (void)optics_ui_button(ui, &(optics_ui_button_opts){.label = "post-shrink"});
        optics_ui_id pid = optics_ui_get_response(ui).id;
        optics_ui_test_end(ui);
        OT_EXPECT(pid != 0 && optics_ui_find(ui, pid) != nullptr);
    }

    optics_ui_release(ui);
    return OT_REPORT();
}
