/* test_app_api.c — argument validation on the public entry points.
 *
 * Headless: every call here must fail fast WITHOUT opening a window or
 * connecting to a compositor.
 *
 *   - optics_window_run(NULL) is rejected at the dispatcher before any backend
 *     work. (A non-NULL config always dispatches to the live backend and
 *     opens a window, so it is NOT exercised here.)
 *   - file and folder pickers reject a NULL buffer / zero capacity without
 *     contacting the desktop portal.
 */

#include "input/cursor_image.h"
#include "optics_test.h"
#include <optics/window.h>

static bool host_start(optics_gfx_device *device, void *user) {
    return device != nullptr && user != nullptr;
}

static void host_stop(optics_gfx_device *device, void *user) {
    (void)device;
    (void)user;
}

static void host_record(optics_gfx_encoder *enc, float scale, void *user) {
    (void)enc;
    (void)scale;
    (void)user;
}

static void test_cursor_images(void) {
    static const uint8_t pixels[4 * 96 * 96] = {};
    optics_window_cursor_image_opts opts = {
        .width = 24,
        .height = 24,
        .hotspot_x = 2,
        .hotspot_y = 3,
        .count = 4,
        .variants = {pixels, pixels, pixels, pixels},
        .byte_counts = {4 * 24 * 24, 4 * 48 * 48, 4 * 72 * 72, 4 * 96 * 96},
    };
    OT_EXPECT(optics_window_cursor_image_bytes(&opts) == 69120);
    OT_EXPECT(!optics_window_set_cursor_image(OPTICS_WINDOW_CURSOR_DEFAULT, &opts));
    OT_EXPECT(optics_window_cursor_density(4, 1.f) == 1);
    OT_EXPECT(optics_window_cursor_density(4, 1.25f) == 2);
    OT_EXPECT(optics_window_cursor_density(4, 3.f) == 3);
    OT_EXPECT(optics_window_cursor_density(2, 3.f) == 2);
    opts.byte_counts[3]--;
    OT_EXPECT(!optics_window_cursor_image_bytes(&opts));
    opts.count = 1;
    OT_EXPECT(optics_window_cursor_image_bytes(&opts) == 2304);
    opts.hotspot_x = opts.width;
    OT_EXPECT(!optics_window_cursor_image_bytes(&opts));
    opts.hotspot_x = 0;
    opts.width = opts.height = UINT32_MAX;
    OT_EXPECT(!optics_window_cursor_image_bytes(&opts));
}

int main(void) {
    test_cursor_images();
    /* Lifecycle callbacks are part of the public, designated-init API.
     * Do not run this config headlessly; assigning it catches declaration
     * and function-signature regressions at compile time. */
    int user = 1;
    optics_window_opts lifecycle_config = {
        .start = host_start,
        .stop = host_stop,
        .record = host_record,
        .user = &user,
    };
    OT_EXPECT(lifecycle_config.start != nullptr);
    OT_EXPECT(lifecycle_config.stop != nullptr);
    OT_EXPECT(lifecycle_config.record != nullptr);

    /* optics_window_run: NULL config is rejected before any backend work. */
    OT_EXPECT(optics_window_run(nullptr) != 0);

    /* Safe outside a running app; the dispatcher/backend seam treats this
     * exactly like a request made after the window has closed. */
    optics_window_request_animation_frame();
    optics_window_minimize();
    optics_window_maximize();
    optics_window_unmaximize();
    optics_window_fullscreen();
    optics_window_unfullscreen();
    optics_window_restore();
    optics_window_focus();
    optics_window_start_move();
    optics_window_start_resize(OPTICS_WINDOW_RESIZE_LEFT);
    optics_window_set_title("inactive");
    optics_window_set_min_size(nullptr);
    optics_window_set_max_size(nullptr);
    OT_EXPECT(optics_window_get_state().decoration == OPTICS_WINDOW_DECORATION_NONE);

    /* optics_window_record_mark_static: same headless contract — a no-op without an
     * active app, and never a crash. */
    optics_window_record_mark_static();

    /* DnD safety outside a running app (ADR-0086) */
    OT_EXPECT(!optics_window_dnd_is_active());
    optics_window_dnd_cancel();
    OT_EXPECT(optics_window_dnd_start(nullptr) != 0);

    /* Pickers reject NULL buffers / zero capacity before contacting the
     * portal. A valid buffer would open a live desktop picker. */
    OT_EXPECT(optics_window_pick_file(nullptr) != 0);
    char buf[16];
    OT_EXPECT(optics_window_pick_file(
                  &(optics_window_file_dialog_opts){.out_path = buf, .out_cap = 0}) != 0);
    OT_EXPECT(optics_window_pick_file(&(optics_window_file_dialog_opts){
                  .out_path = nullptr, .out_cap = sizeof buf}) != 0);

    /* Accessibility headless safety and lazy active query (ADR-0103) */
    OT_EXPECT(optics_window_a11y_update(nullptr) != 0);
    bool active_before = optics_window_a11y_is_active();
    (void)active_before;
    optics_window_a11y_shutdown();
    OT_EXPECT(!optics_window_a11y_is_active());
    OT_EXPECT(optics_window_pick_folder(nullptr) != 0);
    OT_EXPECT(optics_window_pick_folder(
                  &(optics_window_file_dialog_opts){.out_path = buf, .out_cap = 0}) != 0);
    OT_EXPECT(optics_window_pick_folder(&(optics_window_file_dialog_opts){
                  .out_path = nullptr, .out_cap = sizeof buf}) != 0);
    OT_EXPECT(optics_window_pick_save_path(nullptr) != 0);
    OT_EXPECT(optics_window_pick_save_path(
                  &(optics_window_file_dialog_opts){.out_path = buf, .out_cap = 0}) != 0);
    OT_EXPECT(optics_window_pick_save_path(&(optics_window_file_dialog_opts){
                  .out_path = nullptr, .out_cap = sizeof buf}) != 0);
    OT_EXPECT(optics_window_pick_files(nullptr) == OPTICS_WINDOW_PICK_UNAVAILABLE);
    OT_EXPECT(optics_window_pick_files(
                  &(optics_window_file_dialog_opts){.out_path = buf, .out_cap = 0}) != 0);
    OT_EXPECT(optics_window_pick_files(&(optics_window_file_dialog_opts){
                  .out_path = nullptr, .out_cap = sizeof buf}) != 0);

    /* Activation token creation outside a running app returns -1 (ADR-0099) */
    OT_EXPECT(!optics_window_activate_with_token(nullptr));
    OT_EXPECT(!optics_window_activate_with_token(""));
    OT_EXPECT(!optics_window_activate_with_token("inactive"));
    char tok_buf[64];
    OT_EXPECT(optics_window_create_activation_token(nullptr) != 0);
    OT_EXPECT(optics_window_create_activation_token(&(optics_window_create_activation_token_opts){
                  .out_buf = tok_buf, .out_cap = 0}) != 0);
    OT_EXPECT(optics_window_create_activation_token(&(optics_window_create_activation_token_opts){
                  .out_buf = nullptr, .out_cap = sizeof tok_buf}) != 0);
    OT_EXPECT(optics_window_create_activation_token(&(optics_window_create_activation_token_opts){
                  .app_id = "org.example.App",
                  .out_buf = tok_buf,
                  .out_cap = sizeof tok_buf,
              }) != 0);

    return OT_REPORT();
}
