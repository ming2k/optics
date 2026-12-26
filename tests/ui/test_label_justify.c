#include "../../libs/ui/src/render/drawlist.h"
#include "../../libs/ui/src/store/node.h"
/* test_label_justify.c — label justification draws per-gap runs (ADR-0186). */

#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui.h>

static const optics_ui_input IN0 = {.display_size = {600, 400}, .dt_seconds = 0.016f};

static optics_ui_node *label_node(optics_ui *ui) {
    return optics_ui_find(ui, optics_ui_current_id(ui, "j"));
}

static uint32_t text_cmds(const optics_ui_node *n, float *ys, float *xs, float *adv, uint32_t cap) {
    uint32_t count = 0;
    for (uint32_t i = 0; n && i < n->cmd_count && count < cap; i++) {
        if (n->cmds[i].kind != OPTICS_UI_DRAW_TEXT)
            continue;
        ys[count] = n->cmds[i].rel.y;
        xs[count] = n->cmds[i].rel.x;
        adv[count] = n->cmds[i].text_advance;
        count++;
    }
    return count;
}

/* Runs on one visual line share its y and step right by the distributed gap. */
static bool has_run_pair(float *ys, float *xs, float *adv, uint32_t count) {
    for (uint32_t i = 0; i < count; i++)
        for (uint32_t j = i + 1; j < count; j++)
            if (ys[i] == ys[j] && xs[j] > xs[i] && xs[j] > 0.0f)
                return true;
    (void)adv;
    return false;
}

int main(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(ui != nullptr);

    const char *text = "alpha beta gamma delta epsilon zeta eta theta";
    float ys[64], xs[64], adv[64];

    /* Justified: more than one text command per visual line. */
    optics_ui_begin(ui, &IN0);
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .box = {.id = "j", .max_width = 180.0f},
                            .text = text,
                            .wrap = true,
                            .justify = true,
                        });
    optics_ui_test_end(ui);
    optics_ui_node *n = label_node(ui);
    OT_REQUIRE(n != nullptr);
    uint32_t count = text_cmds(n, ys, xs, adv, 64);
    OT_EXPECT(count >= 2);
    OT_EXPECT(has_run_pair(ys, xs, adv, count));
    /* Every run stays inside the measure. */
    for (uint32_t i = 0; i < count; i++)
        OT_EXPECT(xs[i] + adv[i] <= 181.0f);

    optics_ui_release(ui);
    return OT_REPORT();
}
