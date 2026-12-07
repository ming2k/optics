/*
 * widget_gallery/main.c — Flagship multi-page Optics UI Showcase (ADR-0171).
 */

#include "gallery.h"

#include <stdio.h>
#include <string.h>

static const char *const NAV_LABELS[WG_PAGE_COUNT] = {
    "Typography", "Controls", "Layout & Data", "Overlays & DnD", "Motion",
};

static const float TEXT_SCALES[3] = {0.90f, 1.00f, 1.15f};

static void wg_init(wg_app *app) {
    *app = (wg_app){
        .page = WG_PAGE_TYPOGRAPHY,
        .nav_route = WG_PAGE_TYPOGRAPHY,
        .pending_route = -1,
        .sidebar_width = 232.0f,
        .dark = true,
        .applied_dark = true,
        .text_scale_idx = 1,
        .applied_text_scale_idx = 1,
        .reduced_motion = false,
        .applied_reduced_motion = false,
        .opt_autosave = true,
        .opt_vsync = true,
        .exposure = 0.65f,
        .contrast = 1.10f,
        .density_idx = 1,
        .combo_choice = 1,
        .palette_open = false,
        .active_tab = 0,
        .tab_count = 3,
        .selected_row = 0,
        .spring_preset = 0,
        .stiffness = 480.0f,
        .damping = 0.90f,
        .target = 0.0f,
    };

    const char *seed = "Optics immediate-mode UI with HarfBuzz shaping & IME support.";
    app->note_len = strlen(seed);
    memcpy(app->note_buf, seed, app->note_len + 1);
    snprintf(app->last_menu_action, sizeof app->last_menu_action, "None yet");
    snprintf(app->last_drop_payload, sizeof app->last_drop_payload, "Drop a draggable card here");

    app->tree_items[0] = (optics_ui_tree_item){.id = 1,
                                               .label = "optics",
                                               .depth = 0,
                                               .is_leaf = false,
                                               .expanded = true,
                                               .badge = "workspace"};
    app->tree_items[1] = (optics_ui_tree_item){.id = 2,
                                               .label = "libs/gfx",
                                               .depth = 1,
                                               .is_leaf = true,
                                               .selected = true,
                                               .badge = "Vulkan"};
    app->tree_items[2] = (optics_ui_tree_item){
        .id = 3, .label = "libs/ui", .depth = 1, .is_leaf = true, .badge = "headless"};
    app->tree_items[3] = (optics_ui_tree_item){
        .id = 4, .label = "libs/window", .depth = 1, .is_leaf = true, .badge = "Wayland"};
    app->tree_items[4] = (optics_ui_tree_item){
        .id = 5, .label = "libs/app", .depth = 1, .is_leaf = true, .badge = "shell"};
    app->tree_items[5] = (optics_ui_tree_item){.id = 6,
                                               .label = "examples",
                                               .depth = 0,
                                               .is_leaf = false,
                                               .expanded = true,
                                               .badge = "4 bins"};
    app->tree_items[6] = (optics_ui_tree_item){.id = 7,
                                               .label = "showcase/widget_gallery",
                                               .depth = 1,
                                               .is_leaf = true,
                                               .badge = "active"};

    app->grid_cols[0] = (optics_ui_datagrid_col){
        .title = "Module", .width = 140.0f, .sortable = true, .resizable = true};
    app->grid_cols[1] = (optics_ui_datagrid_col){
        .title = "Library", .width = 160.0f, .sortable = true, .resizable = true};
    app->grid_cols[2] = (optics_ui_datagrid_col){
        .title = "Dependencies", .width = 180.0f, .sortable = false, .resizable = true};
    app->grid_cols[3] = (optics_ui_datagrid_col){
        .title = "Role", .width = 240.0f, .sortable = false, .resizable = true};
}

static void on_build(optics_ui *ui, const optics_ui_input *in, void *user) {
    /* Cmd+K on macOS, Ctrl+K elsewhere: the same modifier text editing uses. */
    const uint32_t shortcut_mod = optics_ui_get_key_convention(ui) == OPTICS_UI_KEYS_MAC
                                      ? OPTICS_UI_MOD_SUPER
                                      : OPTICS_UI_MOD_CTRL;
    wg_app *app = user;

    for (uint32_t k = 0; k < in->key_count; k++) {
        if (!in->keys[k].pressed)
            continue;
        int key = in->keys[k].key;
        if (key == OPTICS_UI_KEY_ESCAPE) {
            if (app->palette_open) {
                app->palette_open = false;
                continue;
            }
            optics_app_quit();
            return;
        }
        if (key == 'k' && (in->mods & shortcut_mod)) {
            app->palette_open = !app->palette_open;
            app->palette_query[0] = '\0';
            continue;
        }
        if (key >= '1' && key <= '5')
            app->pending_route = key - '1';
        if (key == OPTICS_UI_KEY_BACKSPACE ||
            (key == OPTICS_UI_KEY_LEFT && (in->mods & OPTICS_UI_MOD_ALT)))
            app->pending_nav = 1;
        if (key == OPTICS_UI_KEY_RIGHT && (in->mods & OPTICS_UI_MOD_ALT))
            app->pending_nav = 2;
    }

    /* Apply theme polarity, text scale, and reduced-motion before reading
     * palette tokens or emitting any widgets so a switch transitions
     * atomically across both the sidebar and main area without a 1-frame
     * split (ADR-0193). */
    if (app->dark != app->applied_dark) {
        ds_apply_showcase_theme(ui, app->dark);
        app->applied_dark = app->dark;
    }
    if (app->text_scale_idx != app->applied_text_scale_idx) {
        optics_ui_set_text_scale(ui, TEXT_SCALES[app->text_scale_idx]);
        app->applied_text_scale_idx = app->text_scale_idx;
    }
    if (app->reduced_motion != app->applied_reduced_motion) {
        optics_ui_set_reduced_motion(ui, app->reduced_motion);
        app->applied_reduced_motion = app->reduced_motion;
    }

    const ds_palette p = ds_palette_for(app->dark);

    /* Root horizontal split: Sidebar | Handle | Main Area.
     *
     * The rail is its own plane, one step above the canvas, and stops there:
     * the colour step already separates navigation from content, so it draws
     * no seam. A hairline between two surfaces that are already distinct
     * reads as a leftover border, not as hierarchy.
     *
     * `box.flex = 1` makes the shell fill the display instead of growing to
     * the height of its tallest page: without it the shell is as tall as the
     * content, the sidebar footer lands below the window, and the rail's own
     * scroll never engages. */
    optics_ui_row_begin(
        ui, &(optics_ui_layout_opts){.cross = OPTICS_UI_STRETCH, .box = {.flex = 1.0f}});

    /* Sidebar. Its groups are spaced explicitly (gap = 0): the wordmark stands
     * alone, the section heading sits on top of the list it names, and the
     * appearance block is a separate group at the foot. A single uniform gap
     * cannot say any of that. */
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   /* Horizontal gutter is the LIST gutter; prose
                                    * (wordmark, headings, footer) hangs one
                                    * optical step inside it so a selected row's
                                    * surface can hang past the heading. */
                                   .padding =
                                       (optics_ui_insets){
                                           .top = (float)DS_SPACE_LG,
                                           .right = (float)DS_SPACE_MD,
                                           .bottom = (float)DS_SPACE_LG,
                                           .left = (float)DS_SPACE_MD,
                                       },
                                   .cross = OPTICS_UI_STRETCH,
                                   .bg = p.sidebar_bg,
                                   .box = {.width = app->sidebar_width},
                               });

    optics_ui_row_begin(
        ui, &(optics_ui_layout_opts){.padding = (optics_ui_insets){.left = (float)DS_OPTICAL_HANG,
                                                                   .right = (float)DS_OPTICAL_HANG},
                                     .gap = DS_SPACE_SM,
                                     .cross = OPTICS_UI_CENTER});
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = "Optics",
                            .size = (float)DS_TYPE_VALUE,
                            .weight = 700.0f,
                            .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p.text_primary}},
                        });
    ds_badge(ui, &p, "Gallery");
    optics_ui_close(ui);

    ds_space(ui, DS_SPACE_XL);

    /* Heading + list are one group: 4px apart, on one text gutter, and the
     * list scrolls inside the group so a short window never clips the rail. */
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .gap = DS_SPACE_XS,
                                   .cross = OPTICS_UI_STRETCH,
                                   .box = {.flex = 1.0f},
                               });
    ds_section_label(ui, &p, "SECTIONS");
    if (optics_ui_scroll_begin(
            ui, &(optics_ui_scroll_opts){.box = {.id = "wg_nav_scroll", .flex = 1.0f}})) {
        optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                       .gap = DS_SPACE_XS,
                                       .cross = OPTICS_UI_STRETCH,
                                   });
        for (uint32_t i = 0; i < WG_PAGE_COUNT; i++) {
            bool selected = (app->nav_route == i);
            if (optics_ui_selectable(ui,
                                     &(optics_ui_selectable_opts){
                                         .label = NAV_LABELS[i],
                                         .selected = selected,
                                     })
                    .clicked) {
                app->pending_route = (int32_t)i;
            }
        }
        optics_ui_close(ui);
        optics_ui_scroll_end(ui);
    }
    optics_ui_close(ui);

    ds_space(ui, DS_SPACE_XL);

    /* Appearance controls pinned to the foot of the rail. */
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .padding =
                                       (optics_ui_insets){
                                           .left = (float)DS_OPTICAL_HANG,
                                           .right = (float)DS_OPTICAL_HANG,
                                       },
                                   .gap = DS_SPACE_SM,
                                   .cross = OPTICS_UI_STRETCH,
                               });
    ds_section_label(ui, &p, "APPEARANCE");

    if (optics_ui_button(ui,
                         &(optics_ui_button_opts){
                             .label = app->dark ? "Switch to Light" : "Switch to Dark",
                             .variant = OPTICS_UI_BUTTON_SUBTLE,
                         })
            .clicked) {
        app->dark = !app->dark;
        optics_app_request_frame();
    }

    static const optics_ui_segmented_item scale_items[3] = {
        {.label = "90%"},
        {.label = "100%"},
        {.label = "115%"},
    };
    if (optics_ui_segmented_control(ui, &(optics_ui_segmented_opts){
                                            .id = "wg_text_scale",
                                            .items = scale_items,
                                            .item_count = 3,
                                            .selected_index = &app->text_scale_idx,
                                            .compact = true,
                                        })) {
        optics_app_request_frame();
    }

    if (optics_ui_checkbox(ui,
                           &(optics_ui_checkbox_opts){
                               .label = "Reduced motion",
                               .value = &app->reduced_motion,
                           })
            .changed) {
        optics_app_request_frame();
    }
    optics_ui_close(ui); /* appearance group */

    optics_ui_close(ui); /* sidebar */

    /* Interactive vertical split handle. The rail and the canvas already
     * differ by colour, so the divider draws no stroke at rest: the widened
     * hit area and the resize cursor are the affordance, and the line only
     * exists if a caller styles it. */
    optics_ui_style seam = OPTICS_UI_STYLE_INIT;
    seam.fields = OPTICS_UI_STYLE_BORDER;
    seam.border = optics_gfx_color_rgba(0, 0, 0, 0);
    optics_ui_push_style(ui, seam);
    optics_ui_split_handle(ui, "wg_sidebar_split", &app->sidebar_width,
                           &(optics_ui_split_opts){
                               .min_size = 196.0f,
                               .max_size = 340.0f,
                               .handle_width = 1.0f,
                               .hit_expand = 4.0f,
                           });
    optics_ui_pop_style(ui);

    /* Main scrollable canvas. The page column is capped at a comfortable
     * reading measure and centred: cards stretched across a maximised window
     * produce metre-wide sliders and text lines no one can scan. */
    optics_ui_flex(ui, 1.0f);
    if (optics_ui_scroll_begin(ui, &(optics_ui_scroll_opts){.box = {.id = "wg_main_scroll"}})) {
        optics_ui_row_begin(ui, &(optics_ui_layout_opts){.align = OPTICS_UI_CENTER});
        optics_ui_column_begin(ui,
                               &(optics_ui_layout_opts){
                                   .padding = optics_ui_insets_all(DS_SPACE_XL),
                                   .gap = DS_SPACE_XL,
                                   .cross = OPTICS_UI_STRETCH,
                                   .box = {.flex = 1.0f, .max_width = (float)WG_CONTENT_MAX_WIDTH},
                               });

        /* The page area is a navigation scope (ADR-0188). Route requests made
         * earlier in the frame (sidebar click, number keys, back keys) are
         * applied here because navigation commands are only legal inside an
         * open scope; the stack owns the history and the focus it restores. */
        bool can_back = false;
        bool can_forward = false;
        bool page_changed = false;
        optics_ui_nav_reachable reachable = {};
        if (optics_ui_nav_begin(ui, &(optics_ui_nav_opts){
                                        .id = "wg_nav",
                                        .route_count = WG_PAGE_COUNT,
                                        .route = &app->nav_route,
                                        .layout = {.gap = DS_SPACE_XL, .cross = OPTICS_UI_STRETCH},
                                        .out_back = &can_back,
                                        .out_forward = &can_forward,
                                        .out_changed = &page_changed,
                                        .out_reachable = &reachable,
                                    })) {
            if (app->pending_nav == 1)
                (void)optics_ui_nav_back(ui);
            else if (app->pending_nav == 2)
                (void)optics_ui_nav_forward(ui);
            else if (app->pending_route >= 0 && (uint32_t)app->pending_route != app->nav_route)
                (void)optics_ui_nav_push(ui, (uint32_t)app->pending_route);
            app->pending_nav = 0;
            app->pending_route = -1;
            app->page = (wg_page)app->nav_route;

            switch (app->page) {
            case WG_PAGE_TYPOGRAPHY:
                wg_page_typography(ui, &p, app);
                break;
            case WG_PAGE_CONTROLS:
                wg_page_controls(ui, &p, app);
                break;
            case WG_PAGE_LAYOUT_DATA:
                wg_page_layout_data(ui, &p, app);
                break;
            case WG_PAGE_OVERLAYS_DND:
                wg_page_overlays_dnd(ui, &p, app);
                break;
            case WG_PAGE_MOTION:
                wg_page_motion(ui, &p, app);
                break;
            case WG_PAGE_COUNT:
            default:
                break;
            }

            if (page_changed)
                optics_app_request_frame();
            optics_ui_nav_end(ui);

            /* What a page owns lives while the history can reach the page
             * (ADR-0198). The controls page owns a runtime icon; once no back or
             * forward step leads there, it goes now rather than at exit, and the
             * page registers it again if it returns. */
            bool controls_reachable = false;
            for (uint32_t i = 0; i < reachable.count; i++)
                controls_reachable |= reachable.routes[i] == WG_PAGE_CONTROLS;
            if (!controls_reachable && app->search_icon != OPTICS_UI_ICON_NONE) {
                optics_ui_icon_unregister(ui, app->search_icon);
                app->search_icon = OPTICS_UI_ICON_NONE;
            }
        }

        optics_ui_close(ui); /* page column */
        optics_ui_close(ui); /* centring row */
        optics_ui_scroll_end(ui);
    }

    /* Command palette (ADR-0188): Ctrl+K (Cmd+K on macOS), filtering the five pages. It lives
     * outside the nav scope, so an activation lands on the next frame. */
    if (app->palette_open) {
        static const optics_ui_palette_command palette_cmds[WG_PAGE_COUNT] = {
            {.label = "Typography", .hint = "1"},    {.label = "Controls", .hint = "2"},
            {.label = "Layout & Data", .hint = "3"}, {.label = "Overlays & DnD", .hint = "4"},
            {.label = "Motion", .hint = "5"},
        };
        const optics_ui_palette_result pr =
            optics_ui_palette(ui, &(optics_ui_palette_opts){.id = "wg_palette",
                                                            .open = &app->palette_open,
                                                            .query = app->palette_query,
                                                            .query_cap = sizeof app->palette_query,
                                                            .commands = palette_cmds,
                                                            .command_count = WG_PAGE_COUNT});
        if (pr.activated >= 0) {
            app->pending_route = pr.activated;
            optics_app_request_frame();
        }
    }

    /* Toast stack (ADR-0188): one queue for the whole shell. */
    (void)optics_ui_toast(ui, &(optics_ui_toast_opts){.queue = &app->toasts});

    optics_ui_close(ui); /* root row */
}

static bool on_start(optics_ui *ui, optics_gfx_device *device, void *user) {
    (void)device;
    wg_app *app = user;
    ds_apply_showcase_theme(ui, app->dark);
    app->applied_dark = app->dark;
    optics_ui_set_text_scale(ui, TEXT_SCALES[app->text_scale_idx]);
    app->applied_text_scale_idx = app->text_scale_idx;
    optics_ui_set_reduced_motion(ui, app->reduced_motion);
    app->applied_reduced_motion = app->reduced_motion;
    return true;
}

int main(void) {
    wg_app app;
    wg_init(&app);
    return optics_app_run(&(optics_app_opts){
        .title = "Optics — Widget Gallery",
        .app_id = "org.optics.showcase.widget-gallery",
        .width = 1120,
        .height = 760,
        .dark = app.dark,
        .start = on_start,
        .build = on_build,
        .user = &app,
        .devtools = OPTICS_APP_DEVTOOLS_ON, /* Ctrl+Shift+I / Cmd+Option+I (ADR-0195) */
    });
}
