#include "../../libs/ui/src/render/drawlist.h"
#include "../../libs/ui/src/store/node.h"
#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui/patterns.h>
#include <string.h>

static const optics_ui_input IN0 = {.display_size = {400, 200}, .dt_seconds = 0.016f};

typedef struct scan {
    const optics_ui_semantics *label;
} scan;

static void visit(const optics_ui_semantics *s, optics_gfx_rect bounds, optics_ui_id id,
                  optics_ui_id parent, void *user) {
    (void)bounds;
    (void)id;
    (void)parent;
    scan *sc = user;
    if (s->role == OPTICS_UI_ROLE_LABEL && !sc->label)
        sc->label = s;
}

int main(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(ui != nullptr);

    optics_ui_begin(ui, &IN0);
    (void)optics_ui_badge(ui, &(optics_ui_badge_opts){
                                  .box = {.id = "b"},
                                  .text = "New",
                                  .tone = 0xffcc3333u,
                              });
    optics_ui_test_end(ui);

    /* It is a label: same semantics, same text, and it measured wider than the
     * bare run because of the pill padding. */
    scan sc = {};
    optics_ui_accessibility_walk(ui, visit, &sc);
    OT_REQUIRE(sc.label != nullptr);
    OT_EXPECT(strcmp(sc.label->name, "New") == 0);

    /* The pill is the container "b": it paints the tone and wraps the text
     * (it does not stretch across the 400 px display). */
    optics_ui_node *n = optics_ui_find(ui, optics_ui_current_id(ui, "b"));
    OT_REQUIRE(n != nullptr);
    bool saw_tone = false;
    for (uint32_t i = 0; i < n->cmd_count; i++)
        saw_tone |= n->cmds[i].kind == OPTICS_UI_DRAW_RECT && n->cmds[i].color == 0xffcc3333u;
    OT_EXPECT(saw_tone);
    const optics_gfx_rect box = optics_ui_node_bounds(n);
    OT_EXPECT(box.w > 0.0f && box.h > 0.0f);
    OT_EXPECT(box.w < 120.0f);
    OT_REQUIRE(n->first_child != nullptr);
    bool saw_text = false;
    for (uint32_t i = 0; i < n->first_child->cmd_count; i++)
        saw_text |= n->first_child->cmds[i].kind == OPTICS_UI_DRAW_TEXT;
    OT_EXPECT(saw_text);

    /* Quiet mode builds too (outlined: tone hairline, no fill). */
    optics_ui_begin(ui, &IN0);
    (void)optics_ui_badge(ui, &(optics_ui_badge_opts){
                                  .text = "Beta",
                                  .quiet = true,
                                  .size = 10.0f,
                              });
    optics_ui_test_end(ui);
    OT_EXPECT(optics_ui_test_overflow(ui) == 0);

    /* A caller's own style atom wins over the badge default: an explicit
     * background paints instead of the tone. */
    optics_ui_begin(ui, &IN0);
    (void)optics_ui_badge(
        ui, &(optics_ui_badge_opts){
                .box = {.id = "styled", .style = {.fields = OPTICS_UI_STYLE_BG, .bg = 0xff102030u}},
                .text = "Own",
                .tone = 0xffcc3333u,
            });
    optics_ui_test_end(ui);
    optics_ui_node *sn = optics_ui_find(ui, optics_ui_current_id(ui, "styled"));
    OT_REQUIRE(sn != nullptr);
    bool own_bg = false, tone_bg = false;
    for (uint32_t i = 0; i < sn->cmd_count; i++) {
        if (sn->cmds[i].kind != OPTICS_UI_DRAW_RECT)
            continue;
        own_bg |= sn->cmds[i].color == 0xff102030u;
        tone_bg |= sn->cmds[i].color == 0xffcc3333u;
    }
    OT_EXPECT(own_bg);
    OT_EXPECT(!tone_bg);

    /* Inert without a context. */
    (void)optics_ui_badge(nullptr, nullptr);

    optics_ui_release(ui);
    return OT_REPORT();
}
