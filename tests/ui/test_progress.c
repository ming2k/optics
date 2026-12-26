#include "../../libs/ui/src/render/drawlist.h"
#include "../../libs/ui/src/store/node.h"
#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui/patterns.h>
#include <string.h>

static const optics_ui_input IN0 = {.display_size = {400, 300}, .dt_seconds = 0.016f};

typedef struct a11y_scan {
    const optics_ui_semantics *progress;
} a11y_scan;

static void visit(const optics_ui_semantics *s, optics_gfx_rect bounds, optics_ui_id id,
                  optics_ui_id parent, void *user) {
    (void)bounds;
    (void)id;
    (void)parent;
    a11y_scan *scan = user;
    if (s->role == OPTICS_UI_ROLE_PROGRESS && !scan->progress)
        scan->progress = s;
}

static optics_ui_node *progress_node(optics_ui *ui) {
    return optics_ui_find(ui, optics_ui_current_id(ui, "p"));
}

int main(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(ui != nullptr);

    optics_ui_begin(ui, &IN0);
    (void)optics_ui_progress(ui, &(optics_ui_progress_opts){
                                     .box = {.id = "p", .width = 200.0f},
                                     .value = 0.25f,
                                 });
    optics_ui_test_end(ui);

    optics_ui_node *n = progress_node(ui);
    OT_REQUIRE(n != nullptr);

    /* Two rects, one per node: the track on the container and the fill on its
     * child row. The fill is a quarter of the width. */
    float fills[4] = {-1.0f, -1.0f, -1.0f, -1.0f};
    int rects = 0;
    const optics_ui_node *fill = optics_ui_node_first_child(n);
    for (const optics_ui_node *node = n; node;) {
        for (uint32_t i = 0; i < node->cmd_count && rects < 4; i++)
            if (node->cmds[i].kind == OPTICS_UI_DRAW_RECT)
                fills[rects++] = node->cmds[i].rel.w;
        node = (node == n) ? fill : nullptr;
    }
    OT_EXPECT(rects >= 2);
    bool saw_fill = false;
    for (int i = 0; i < rects; i++)
        saw_fill |= fills[i] > 49.0f && fills[i] < 51.0f;
    OT_EXPECT(saw_fill);

    /* Role is PROGRESS with the percentage as its value, not a slider. */
    a11y_scan scan = {};
    optics_ui_accessibility_walk(ui, visit, &scan);
    OT_REQUIRE(scan.progress != nullptr);
    OT_EXPECT(strcmp(scan.progress->name, "Progress") == 0);
    OT_EXPECT(strcmp(scan.progress->value, "25%") == 0);

    /* Clamping: over one fills the track; under zero stays empty; a custom
     * label/value_text is announced instead of the percentage. */
    optics_ui_begin(ui, &IN0);
    (void)optics_ui_progress(ui, &(optics_ui_progress_opts){
                                     .box = {.id = "p", .width = 200.0f},
                                     .value = 2.0f,
                                     .label = "Upload",
                                     .value_text = "done",
                                 });
    optics_ui_test_end(ui);
    scan = (a11y_scan){};
    optics_ui_accessibility_walk(ui, visit, &scan);
    OT_REQUIRE(scan.progress != nullptr);
    OT_EXPECT(strcmp(scan.progress->name, "Upload") == 0);
    OT_EXPECT(strcmp(scan.progress->value, "done") == 0);
    n = progress_node(ui);
    float max_fill = 0.0f;
    fill = optics_ui_node_first_child(n);
    for (const optics_ui_node *node = n; node;) {
        for (uint32_t i = 0; i < node->cmd_count; i++)
            if (node->cmds[i].kind == OPTICS_UI_DRAW_RECT)
                max_fill = fmaxf(max_fill, node->cmds[i].rel.w);
        node = (node == n) ? fill : nullptr;
    }
    OT_EXPECT(max_fill > 199.0f && max_fill < 201.0f);

    optics_ui_begin(ui, &IN0);
    (void)optics_ui_progress(ui, &(optics_ui_progress_opts){
                                     .box = {.id = "p", .width = 200.0f},
                                     .value = -3.0f,
                                 });
    optics_ui_test_end(ui);
    n = progress_node(ui);
    int zero_rects = 0;
    float zero_w = 0.0f;
    for (uint32_t i = 0; n && i < n->cmd_count; i++) {
        if (n->cmds[i].kind != OPTICS_UI_DRAW_RECT)
            continue;
        zero_rects++;
        zero_w = fmaxf(zero_w, n->cmds[i].rel.w);
    }
    /* Zero value emits the track only: no degenerate fill command. */
    OT_EXPECT(zero_rects == 1);
    OT_EXPECT(zero_w > 199.0f && zero_w < 201.0f);

    /* Indeterminate: the segment advances with dt, the frame is marked
     * animating, and the announced value is not a percentage. */
    {
        optics_ui_begin(ui, &IN0);
        (void)optics_ui_progress(ui, &(optics_ui_progress_opts){
                                         .box = {.id = "busy", .width = 200.0f},
                                         .indeterminate = true,
                                     });
        optics_ui_test_end(ui);
        OT_EXPECT(optics_ui_anim_pending(ui));
        scan = (a11y_scan){};
        optics_ui_accessibility_walk(ui, visit, &scan);
        OT_REQUIRE(scan.progress != nullptr);
        OT_EXPECT(strcmp(scan.progress->value, "in progress") == 0);

        optics_ui_node *busy = optics_ui_find(ui, optics_ui_current_id(ui, "busy"));
        OT_REQUIRE(busy != nullptr);
        float x0 = -1.0f;
        for (uint32_t i = 0; i < busy->cmd_count; i++)
            if (busy->cmds[i].kind == OPTICS_UI_DRAW_RECT && busy->cmds[i].rel.w < 199.0f)
                x0 = busy->cmds[i].rel.x;
        OT_EXPECT(x0 >= 0.0f);

        optics_ui_input in = IN0;
        in.dt_seconds = 0.5f;
        optics_ui_begin(ui, &in);
        (void)optics_ui_progress(ui, &(optics_ui_progress_opts){
                                         .box = {.id = "busy", .width = 200.0f},
                                         .indeterminate = true,
                                     });
        optics_ui_test_end(ui);
        busy = optics_ui_find(ui, optics_ui_current_id(ui, "busy"));
        float x1 = -1.0f;
        for (uint32_t i = 0; busy && i < busy->cmd_count; i++)
            if (busy->cmds[i].kind == OPTICS_UI_DRAW_RECT && busy->cmds[i].rel.w < 199.0f)
                x1 = busy->cmds[i].rel.x;
        OT_EXPECT(x1 > x0);
    }

    /* Stretched column: default width stretches to fill the container. */
    {
        optics_ui_id sid = 0;
        for (int f = 0; f < 2; f++) {
            optics_ui_begin(ui, &IN0);
            optics_ui_column_begin(
                ui, &(optics_ui_layout_opts){.box = {.width = 360.0f}, .cross = OPTICS_UI_STRETCH});
            sid = optics_ui_progress(ui,
                                     &(optics_ui_progress_opts){
                                         .box = {.id = "stretched"},
                                         .value = 0.5f,
                                     })
                      .id;
            optics_ui_close(ui);
            optics_ui_test_end(ui);
        }
        const optics_ui_node *sn = optics_ui_find(ui, sid);
        OT_REQUIRE(sn != nullptr);
        OT_EXPECT_NEAR(sn->final_rect.w, 360.0f, 0.01f);
        float rect_ws[4] = {};
        int rect_n = 0;
        for (uint32_t i = 0; i < sn->cmd_count && rect_n < 4; i++) {
            if (sn->cmds[i].kind == OPTICS_UI_DRAW_RECT)
                rect_ws[rect_n++] = sn->cmds[i].rel.w;
        }
        OT_REQUIRE(rect_n == 2);
        OT_EXPECT_NEAR(rect_ws[0], 360.0f, 0.01f);
        OT_EXPECT_NEAR(rect_ws[1], 180.0f, 0.01f);
    }

    /* Null context is inert. */
    (void)optics_ui_progress(nullptr, nullptr);

    optics_ui_release(ui);
    return OT_REPORT();
}
