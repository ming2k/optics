/*
 * hello_app.c — canonical minimal Optics GUI application (ADR-0171).
 *
 * Demonstrates:
 *   - Launching a native window with optics_app_run (following the system theme);
 *   - Immediate-mode layout and interactive state with optics_ui;
 *   - Handling keyboard input (Esc to close).
 */

#include <optics/app.h>
#include <optics/ui.h>

#include <stdio.h>

static void build(optics_ui *ui, const optics_ui_input *in, void *user) {
    int *clicks = user;

    for (uint32_t k = 0; k < in->key_count; k++) {
        if (in->keys[k].pressed && in->keys[k].key == OPTICS_UI_KEY_ESCAPE) {
            optics_app_quit();
            return;
        }
    }

    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .box = {.flex = 1.0f},
                                   .padding = optics_ui_insets_all(32),
                                   .gap = 16,
                                   .align = OPTICS_UI_CENTER,
                                   .cross = OPTICS_UI_CENTER,
                               });

    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = "Hello, Optics!",
                            .size = 28.0f,
                            .weight = 650.0f,
                        });

    char count[64];
    snprintf(count, sizeof count, "Clicked %d %s", *clicks, *clicks == 1 ? "time" : "times");
    optics_ui_label(ui, &(optics_ui_label_opts){.text = count, .size = 15.0f});

    if (optics_ui_button(ui,
                         &(optics_ui_button_opts){
                             .label = "Click me",
                             .variant = OPTICS_UI_BUTTON_PRIMARY,
                         })
            .clicked) {
        (*clicks)++;
    }

    optics_ui_close(ui);
}

int main(void) {
    int clicks = 0;
    return optics_app_run(&(optics_app_opts){
        .title = "Hello, Optics",
        .app_id = "org.optics.getting-started.hello-app",
        .width = 400,
        .height = 240,
        .build = build,
        .user = &clicks,
    });
}
