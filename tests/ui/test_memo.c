#include <optics/gfx/canvas_cpu.h>
#include <optics/ui.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
            return 1;                                                                              \
        }                                                                                          \
    } while (0)

static optics_ui_input make_input(float cx, float cy) {
    return (optics_ui_input){
        .size = sizeof(optics_ui_input),
        .cursor = {cx, cy},
        .display_size = {640.0f, 480.0f},
        .dt_seconds = 1.0f / 60.0f,
    };
}

int main(void) {
    optics_ui *ui = nullptr;
    CHECK(optics_ui_create(&(optics_ui_desc){.size = sizeof(optics_ui_desc)}, &ui) ==
          OPTICS_GFX_OK);

    int build_runs = 0;

    /* Frame 1: first build -> cache miss. */
    optics_ui_input in = make_input(600.0f, 450.0f);
    optics_ui_begin(ui, &in);
    if (optics_ui_memo_begin(ui, &(optics_ui_memo_opts){.id = "panel", .version = 1})) {
        build_runs++;
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "Hello Memo"});
        optics_ui_button(ui, &(optics_ui_button_opts){.label = "Action"});
        optics_ui_memo_end(ui);
    }
    optics_ui_end(ui);
    CHECK(build_runs == 1);

    optics_ui_scene_snapshot *snap1 = nullptr;
    CHECK(optics_ui_snapshot_create(ui, &snap1) == OPTICS_GFX_OK);
    CHECK(snap1 != nullptr);
    CHECK(optics_ui_snapshot_activate(ui, snap1) == OPTICS_GFX_OK);
    optics_ui_snapshot_release(snap1);

    optics_ui_node *root = optics_ui_root(ui);
    CHECK(root != nullptr);
    optics_ui_node *memo_node = optics_ui_node_first_child(root);
    CHECK(memo_node != nullptr);
    optics_gfx_rect r1 = optics_ui_node_bounds(memo_node);
    CHECK(r1.w > 0.0f && r1.h > 0.0f);

    /* Frame 2: same version, pointer outside -> cache hit, body skipped. */
    optics_ui_begin(ui, &in);
    if (optics_ui_memo_begin(ui, &(optics_ui_memo_opts){.id = "panel", .version = 1})) {
        build_runs++;
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "Hello Memo"});
        optics_ui_button(ui, &(optics_ui_button_opts){.label = "Action"});
        optics_ui_memo_end(ui);
    }
    optics_ui_end(ui);
    CHECK(build_runs == 1);

    optics_ui_node *memo_node2 = optics_ui_node_first_child(optics_ui_root(ui));
    CHECK(memo_node2 == memo_node);
    optics_gfx_rect r2 = optics_ui_node_bounds(memo_node2);
    CHECK(r2.w == r1.w && r2.h == r1.h);
    /* Descendants must still be linked on a cache-hit frame. */
    optics_ui_node *first_child = optics_ui_node_first_child(memo_node2);
    CHECK(first_child != nullptr);
    CHECK(optics_ui_node_next_sibling(first_child) != nullptr);

    /* Render cache-hit snapshot on CPU canvas to verify draw commands & arena strings. */
    optics_ui_scene_snapshot *snap2 = nullptr;
    CHECK(optics_ui_snapshot_create(ui, &snap2) == OPTICS_GFX_OK);
    CHECK(snap2 != nullptr);
    optics_gfx_canvas *cpu = nullptr;
    CHECK(optics_gfx_canvas_create(
              &(optics_gfx_canvas_desc){
                  .type = OPTICS_GFX_TYPE_CANVAS_DESC,
                  .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                  .width = 640,
                  .height = 480,
              },
              &cpu) == OPTICS_GFX_OK);
    CHECK(optics_gfx_canvas_begin(cpu, nullptr) == OPTICS_GFX_OK);
    CHECK(optics_ui_snapshot_submit(snap2, cpu) == OPTICS_GFX_OK);
    CHECK(optics_gfx_canvas_end(cpu) == OPTICS_GFX_OK);
    optics_gfx_canvas_release(cpu);
    CHECK(optics_ui_snapshot_activate(ui, snap2) == OPTICS_GFX_OK);
    optics_ui_snapshot_release(snap2);

    /* Frame 3: version bump -> cache miss, body re-runs. */
    optics_ui_begin(ui, &in);
    if (optics_ui_memo_begin(ui, &(optics_ui_memo_opts){.id = "panel", .version = 2})) {
        build_runs++;
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "Updated Memo"});
        optics_ui_button(ui, &(optics_ui_button_opts){.label = "Action"});
        optics_ui_memo_end(ui);
    }
    optics_ui_end(ui);
    CHECK(build_runs == 2);

    /* Frame 4: pointer inside memo bounds -> cache bypassed so interaction stays live. */
    optics_ui_input hover_in = make_input(r1.x + r1.w * 0.5f, r1.y + r1.h * 0.5f);
    optics_ui_begin(ui, &hover_in);
    if (optics_ui_memo_begin(ui, &(optics_ui_memo_opts){.id = "panel", .version = 2})) {
        build_runs++;
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "Updated Memo"});
        optics_ui_button(ui, &(optics_ui_button_opts){.label = "Action"});
        optics_ui_memo_end(ui);
    }
    optics_ui_end(ui);
    CHECK(build_runs == 3);

    /* Frame 5: scale change -> cache bypassed. */
    optics_ui_set_scale(ui, 2.0f);
    optics_ui_begin(ui, &in);
    if (optics_ui_memo_begin(ui, &(optics_ui_memo_opts){.id = "panel", .version = 2})) {
        build_runs++;
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "Updated Memo"});
        optics_ui_button(ui, &(optics_ui_button_opts){.label = "Action"});
        optics_ui_memo_end(ui);
    }
    optics_ui_end(ui);
    CHECK(build_runs == 4);

    /* Frame 6: text_family change -> cache bypassed. */
    optics_ui_set_text_family(ui, OPTICS_UI_TEXT_FAMILY_MONO);
    optics_ui_begin(ui, &in);
    if (optics_ui_memo_begin(ui, &(optics_ui_memo_opts){.id = "panel", .version = 2})) {
        build_runs++;
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "Updated Memo"});
        optics_ui_button(ui, &(optics_ui_button_opts){.label = "Action"});
        optics_ui_memo_end(ui);
    }
    optics_ui_end(ui);
    CHECK(build_runs == 5);

    /* Frame 7: theme change -> cache bypassed. */
    optics_ui_theme t = optics_ui_theme_dark();
    t.padding += 4.0f;
    optics_ui_set_theme(ui, t);
    optics_ui_begin(ui, &in);
    if (optics_ui_memo_begin(ui, &(optics_ui_memo_opts){.id = "panel", .version = 2})) {
        build_runs++;
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "Updated Memo"});
        optics_ui_button(ui, &(optics_ui_button_opts){.label = "Action"});
        optics_ui_memo_end(ui);
    }
    optics_ui_end(ui);
    CHECK(build_runs == 6);

    /* Frame 8: mismatched optics_ui_memo_end must not pop a non-memo container. */
    optics_ui_begin(ui, &in);
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.box.id = "outer_row"});
    optics_ui_memo_end(ui); /* mismatched; must be ignored */
    optics_ui_label(ui, &(optics_ui_label_opts){.text = "Inside Row"});
    optics_ui_close(ui);
    optics_ui_end(ui);
    optics_ui_node *outer_row = optics_ui_node_first_child(optics_ui_root(ui));
    CHECK(outer_row != nullptr);
    CHECK(optics_ui_node_first_child(outer_row) != nullptr);

    optics_ui_release(ui);
    return 0;
}
