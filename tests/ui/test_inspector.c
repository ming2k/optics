/* test_inspector.c — runtime developer inspector (ADR-0189).
 *
 * Covers: F12 press-edge toggle, panel layout in BAND_NOTIFY, element picking
 * through the new node_at accessor, picker exclusion of the inspector's own
 * subtree, every panel building within the arena, and the stats accessor
 * (including the previous frame's damage count during a build).
 */

#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui/inspector.h>

static const optics_ui_input IN0 = {.display_size = {800, 400}, .dt_seconds = 0.016f};

typedef struct host {
    bool open;
    bool picking;
    optics_ui_id selected;
    optics_ui_inspector_panel panel;
    optics_ui_id target;
    optics_ui_id styled;
} host;

static void frame(optics_ui *ui, host *h, const optics_ui_input *in) {
    optics_ui_begin(ui, in);
    h->target = optics_ui_button(ui,
                                 &(optics_ui_button_opts){
                                     .box = {.id = "target", .width = 100.0f, .height = 30.0f},
                                     .label = "target",
                                 })
                    .id;
    /* A widget whose resolved style is worth inspecting. */
    optics_ui_push_style(ui, (optics_ui_style){.fields = OPTICS_UI_STYLE_BG, .bg = 0xff112233u});
    h->styled = optics_ui_label(ui,
                                &(optics_ui_label_opts){
                                    .box = {.id = "styled"},
                                    .text = "Styled",
                                    .size = 18.0f,
                                })
                    .id;
    optics_ui_pop_style(ui);
    const bool visible = optics_ui_inspector(ui, &(optics_ui_inspector_opts){
                                                     .open = &h->open,
                                                     .picking = &h->picking,
                                                     .selected = &h->selected,
                                                     .panel = &h->panel,
                                                 });
    (void)visible;
    optics_ui_test_end(ui);
}

int main(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(ui != nullptr);

    host h = {.panel = OPTICS_UI_INSPECTOR_TREE};

    /* Frame 1: closed. F12 not pressed, so the inspector is inert. */
    frame(ui, &h, &IN0);
    OT_EXPECT(!h.open);
    optics_ui_stats st = {};
    OT_EXPECT(optics_ui_get_stats(ui, &st));
    OT_EXPECT(st.struct_size == sizeof(optics_ui_stats));
    OT_EXPECT(st.live_nodes > 0);
    const uint32_t nodes_closed = st.live_nodes;
    const optics_ui_id target = h.target;
    OT_EXPECT(target != 0);

    /* node_at before any present-with-inspector: the target is topmost at
     * its own centre. */
    optics_ui_node *hit = optics_ui_node_at(ui, (optics_gfx_point){50, 15});
    OT_EXPECT(hit && optics_ui_node_id(hit) == target);

    /* Frame 2: F12 press edge opens it. */
    optics_ui_input in = IN0;
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_F12, .pressed = true};
    in.key_count = 1;
    frame(ui, &h, &in);
    OT_EXPECT(h.open);
    OT_EXPECT(optics_ui_get_stats(ui, &st));
    OT_EXPECT(st.live_nodes > nodes_closed);

    /* The panel is docked right (800 - 380 = 420) in BAND_NOTIFY; the target
     * at x 0..100 is outside it and still wins its own point. */
    optics_ui_node *target_node = optics_ui_find(ui, target);
    OT_EXPECT(target_node != nullptr);
    OT_EXPECT(optics_ui_node_band(target_node) == OPTICS_UI_BAND_BASE);
    hit = optics_ui_node_at(ui, (optics_gfx_point){50, 15});
    OT_EXPECT(hit && optics_ui_node_id(hit) == target);

    /* Point inside the panel: node_at must return a NOTIFY-band node. */
    hit = optics_ui_node_at(ui, (optics_gfx_point){790, 20});
    OT_EXPECT(hit != nullptr);
    OT_EXPECT(optics_ui_node_band(hit) == OPTICS_UI_BAND_NOTIFY);

    /* Frame 3: arm the picker and click the target. */
    h.picking = true;
    in = IN0;
    in.cursor = (optics_gfx_point){50, 15};
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    frame(ui, &h, &in);
    OT_EXPECT(!h.picking);
    OT_EXPECT(h.selected == target);

    /* Frame 4: arm the picker and click inside the inspector; it must not
     * select one of its own nodes. */
    h.picking = true;
    in = IN0;
    in.cursor = (optics_gfx_point){790, 20};
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    frame(ui, &h, &in);
    OT_EXPECT(!h.picking);
    OT_EXPECT(h.selected == target);

    /* The style probe captures the selected node on the next build (ADR-0189). */
    h.selected = h.styled;
    frame(ui, &h, &IN0);
    frame(ui, &h, &IN0);
    optics_ui_node *styled = optics_ui_find(ui, h.styled);
    OT_REQUIRE(styled != nullptr);
    optics_ui_node_style_info si = {};
    OT_EXPECT(optics_ui_node_style(styled, &si));
    OT_EXPECT(si.id == h.styled);
    OT_EXPECT(si.text_size == 18.0f);
    OT_EXPECT(si.style.bg == 0xff112233u);
    OT_EXPECT((si.style_fields & OPTICS_UI_STYLE_BG) != 0);
    /* A node the probe did not capture answers false. */
    optics_ui_node *plain = optics_ui_find(ui, target);
    OT_REQUIRE(plain != nullptr);
    OT_EXPECT(!optics_ui_node_style(plain, &si));

    /* The tree walks with Up/Down without touching the pointer (ADR-0189). */
    {
        const optics_ui_id before = h.selected;
        optics_ui_input in = IN0;
        in.key_count = 1;
        in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_DOWN, .pressed = true};
        frame(ui, &h, &in);
        OT_EXPECT(h.selected != before);
        const optics_ui_id after_down = h.selected;
        in = IN0;
        in.key_count = 1;
        in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_UP, .pressed = true};
        frame(ui, &h, &in);
        OT_EXPECT(h.selected == before);
        (void)after_down;
    }

    /* Every panel lays out without arena overflow and with a real tree. */
    for (uint32_t p = 0; p < OPTICS_UI_INSPECTOR_PANEL_COUNT; ++p) {
        h.panel = (optics_ui_inspector_panel)p;
        frame(ui, &h, &IN0);
        OT_EXPECT(!optics_ui_overflowed(ui));
        OT_EXPECT(optics_ui_root(ui) != nullptr);
    }

    /* F12 again closes it and the node population returns to roughly the
     * closed count (the panel subtree leaves; the store keeps a high-water
     * capacity by design, so compare the live count after the grace). */
    in = IN0;
    in.keys[0] = (optics_ui_key_event){.key = OPTICS_UI_KEY_F12, .pressed = true};
    in.key_count = 1;
    frame(ui, &h, &in);
    OT_EXPECT(!h.open);
    for (int i = 0; i < 10; ++i)
        frame(ui, &h, &IN0);
    OT_EXPECT(optics_ui_get_stats(ui, &st));
    OT_EXPECT(st.live_nodes <= nodes_closed + 2);

    /* Mid-build stats report the last completed frame's damage count, the
     * same number the host saw between end and begin (not a placeholder 0). */
    {
        optics_ui_input moved = IN0;
        moved.cursor = (optics_gfx_point){50, 15}; /* hover the target: damage */
        frame(ui, &h, &moved);
        const uint32_t after_end = optics_ui_damage_rects(ui, nullptr);
        OT_EXPECT(after_end > 0);
        OT_EXPECT(optics_ui_get_stats(ui, &st));
        OT_EXPECT(st.damage_rects == after_end);

        optics_ui_begin(ui, &IN0);
        OT_EXPECT(optics_ui_get_stats(ui, &st));
        OT_EXPECT(st.damage_rects == after_end);
        optics_ui_test_end(ui);
    }

    optics_ui_release(ui);
    return OT_REPORT();
}
