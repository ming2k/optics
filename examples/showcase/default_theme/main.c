/*
 * examples/showcase/default_theme/main.c — zero-override audit of Optics'
 * out-of-the-box default themes and widget skins.
 *
 * Structured as a classic desktop Settings application with a resizable tonal
 * sidebar, live keyword filtering, and five distinct interactive pages. Every
 * color and control comes straight from Optics' stock themes
 * (optics_ui_theme_dark, optics_ui_theme_default)
 * with zero custom palette or skin overrides.
 */

#include <optics/app.h>
#include <optics/ui.h>
#include <optics/ui/patterns.h>
#include <optics/window.h>

#include <ctype.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum : uint32_t {
    PAGE_GENERAL = 0,
    PAGE_APPEARANCE = 1,
    PAGE_SECURITY = 2,
    PAGE_NOTIFICATIONS = 3,
    PAGE_ABOUT = 4,
    PAGE_COUNT = 5,
};

enum : uint32_t {
    PRESET_DARK = 0,
    PRESET_LIGHT = 1,
};

typedef struct nav_page {
    const char *title;
    const char *keywords;
} nav_page;

static const nav_page PAGES[PAGE_COUNT] = {
    {"General", "workspace startup launch restore autosave view default"},
    {"Appearance", "theme dark light scale font density motion badges"},
    {"Security", "vault passphrase password reveal lock idle timeout sync encrypted"},
    {"Notifications", "alerts banner sound quiet hours priority digest"},
    {"About", "version license diagnostics updates optics"},
};

typedef struct settings_state {
    bool pace_label;
    uint64_t label_updates;
    uint32_t last_label_page;
    uint32_t page;
    float sidebar_width;
    char search[128];

    /* Appearance */
    uint32_t preset;
    uint32_t applied_preset;
    bool preset_initialized;
    float text_scale;
    bool reduced_motion;

    /* General */
    char workspace_name[128];
    uint32_t start_view;
    bool launch_at_login;
    bool restore_windows;
    bool auto_save;

    /* Security */
    char passphrase[128];
    bool reveal_passphrase;
    bool auto_lock;
    float lock_minutes;
    int sync_mode;

    /* Notifications */
    bool desktop_banners;
    bool alert_sound;
    bool quiet_hours;
    bool notify_security;
    bool notify_sync;
    bool notify_updates;
    int notify_priority;

    char status[160];
} settings_state;

static bool contains_ci(const char *haystack, const char *needle) {
    if (!needle || !needle[0])
        return true;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen)
            return true;
    }
    return false;
}

static const char *preset_name(uint32_t preset) {
    switch (preset) {
    case PRESET_DARK:
        return "Dark";
    case PRESET_LIGHT:
        return "Light";
    default:
        return "Dark";
    }
}

static void apply_preset(optics_ui *ui, settings_state *s) {
    optics_ui_theme th = optics_ui_theme_dark();
    switch (s->preset) {
    case PRESET_DARK:
        th = optics_ui_theme_dark();
        break;
    case PRESET_LIGHT:
        th = optics_ui_theme_default();
        break;
    default:
        break;
    }
    optics_ui_set_theme(ui, th);
    s->applied_preset = s->preset;
    s->preset_initialized = true;
}

static void page_header(optics_ui *ui, const char *title, const char *subtitle) {
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .padding = optics_ui_insets_trbl(0.0f, 0.0f, 4.0f, 0.0f),
                                   .gap = 6.0f,
                                   .cross = OPTICS_UI_STRETCH,
                               });
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = title,
                            .size = 22.0f,
                            .weight = 600.0f,
                        });
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = subtitle,
                            .wrap = true,
                        });
    optics_ui_close(ui);
}

/* Gestalt Law of Proximity: intra-group spacing (6px label-to-control) stays
 * strictly tighter than inter-group spacing (20px field-to-field) and container
 * padding (24-32px). */
static void field_begin(optics_ui *ui, const char *label) {
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.gap = 6.0f, .cross = OPTICS_UI_STRETCH});
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = label,
                            .weight = 500.0f,
                        });
}

static void option_group_begin(optics_ui *ui) {
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.gap = 8.0f, .cross = OPTICS_UI_STRETCH});
}

static void draw_general_page(optics_ui *ui, settings_state *s) {
    page_header(ui, "General", "Workspace identity, startup behavior, and default view.");

    field_begin(ui, "Workspace name");
    optics_ui_textedit(ui, &(optics_ui_textedit_opts){
                               .box = {.id = "workspace_name"},
                               .buf = s->workspace_name,
                               .cap = sizeof s->workspace_name,
                               .placeholder = "Enter workspace name...",
                           });
    optics_ui_close(ui);

    field_begin(ui, "Default start view");
    static const optics_ui_segmented_item VIEWS[] = {
        {.label = "Overview"},
        {.label = "List"},
        {.label = "Compact"},
    };
    optics_ui_row_begin(ui, nullptr);
    optics_ui_segmented_control(ui, &(optics_ui_segmented_opts){
                                        .id = "start_view",
                                        .items = VIEWS,
                                        .item_count = 3,
                                        .selected_index = &s->start_view,
                                        .min_item_width = 96.0f,
                                    });
    optics_ui_close(ui);
    optics_ui_close(ui);

    option_group_begin(ui);
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){
                               .label = "Launch automatically on login",
                               .value = &s->launch_at_login,
                           });
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){
                               .label = "Restore previous windows on startup",
                               .value = &s->restore_windows,
                           });
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){
                               .label = "Auto-save changes",
                               .value = &s->auto_save,
                               .appearance = OPTICS_UI_CHECKBOX_SWITCH,
                           });
    optics_ui_close(ui);

    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 8.0f, .cross = OPTICS_UI_CENTER});
    if (optics_ui_button(ui,
                         &(optics_ui_button_opts){
                             .label = "Save changes",
                             .variant = OPTICS_UI_BUTTON_PRIMARY,
                         })
            .clicked) {
        snprintf(s->status, sizeof s->status, "Saved settings for \"%s\"", s->workspace_name);
    }
    if (optics_ui_button(ui, &(optics_ui_button_opts){.label = "Reset defaults"}).clicked) {
        snprintf(s->workspace_name, sizeof s->workspace_name, "Personal Workspace");
        s->start_view = 0;
        s->launch_at_login = false;
        s->restore_windows = true;
        s->auto_save = true;
        snprintf(s->status, sizeof s->status, "Restored general defaults");
    }
    if (optics_ui_button(ui,
                         &(optics_ui_button_opts){
                             .label = "Export config",
                             .variant = OPTICS_UI_BUTTON_SUBTLE,
                         })
            .clicked) {
        snprintf(s->status, sizeof s->status, "Exported configuration snapshot");
    }
    optics_ui_button(ui, &(optics_ui_button_opts){
                             .box = {.disabled = true},
                             .label = "Archive",
                         });
    optics_ui_close(ui);
}

static void draw_appearance_page(optics_ui *ui, settings_state *s, const optics_ui_theme *th) {
    page_header(ui, "Appearance",
                "Switch between Optics' built-in stock themes with zero custom overrides.");

    field_begin(ui, "Theme preset");
    static const optics_ui_segmented_item PRESETS[] = {
        {.label = "Dark"},
        {.label = "Light"},
    };
    optics_ui_row_begin(ui, nullptr);
    if (optics_ui_segmented_control(ui, &(optics_ui_segmented_opts){
                                            .id = "theme_preset",
                                            .items = PRESETS,
                                            .item_count = 2,
                                            .selected_index = &s->preset,
                                            .min_item_width = 92.0f,
                                        })) {
        snprintf(s->status, sizeof s->status, "Switched theme to %s", preset_name(s->preset));
    }
    optics_ui_close(ui);
    optics_ui_close(ui);

    char scale_lbl[64];
    snprintf(scale_lbl, sizeof scale_lbl, "Text scale: %.0f%%", (double)(s->text_scale * 100.0f));
    field_begin(ui, scale_lbl);
    if (optics_ui_slider(ui,
                         &(optics_ui_slider_opts){
                             .box = {.id = "text_scale_slider"},
                             .value = &s->text_scale,
                             .min = 0.85f,
                             .max = 1.25f,
                             .step = 0.05f,
                         })
            .changed) {
        optics_ui_set_text_scale(ui, s->text_scale);
    }

    optics_ui_progress(ui, &(optics_ui_progress_opts){
                               .box = {.id = "scale_progress"},
                               .value = (s->text_scale - 0.85f) / 0.40f,
                           });
    optics_ui_close(ui);

    if (optics_ui_checkbox(ui,
                           &(optics_ui_checkbox_opts){
                               .label = "Reduce motion",
                               .value = &s->reduced_motion,
                               .appearance = OPTICS_UI_CHECKBOX_SWITCH,
                           })
            .changed) {
        optics_ui_set_reduced_motion(ui, s->reduced_motion);
    }

    field_begin(ui, "Semantic status tones");
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 8.0f, .cross = OPTICS_UI_CENTER});
    optics_ui_badge(ui, &(optics_ui_badge_opts){.text = "Accent"});
    optics_ui_badge(ui, &(optics_ui_badge_opts){.text = "Quiet", .quiet = true});
    optics_ui_badge(ui, &(optics_ui_badge_opts){.text = "Success", .tone = th->color_success});
    optics_ui_badge(ui, &(optics_ui_badge_opts){.text = "Warning", .tone = th->color_warning});
    optics_ui_badge(ui, &(optics_ui_badge_opts){.text = "Error", .tone = th->color_error});
    optics_ui_close(ui);
    optics_ui_close(ui);
}

static void draw_security_page(optics_ui *ui, settings_state *s) {
    page_header(ui, "Security & Vault", "Passphrase strength, locking policy, and vault sync.");

    field_begin(ui, "Master passphrase");
    optics_ui_textedit(ui, &(optics_ui_textedit_opts){
                               .box = {.id = "passphrase"},
                               .buf = s->passphrase,
                               .cap = sizeof s->passphrase,
                               .placeholder = "Enter passphrase...",
                               .password = true,
                               .reveal_password = s->reveal_passphrase,
                           });
    optics_ui_close(ui);

    const size_t plen = strlen(s->passphrase);
    const float strength = plen >= 20 ? 1.0f : (float)plen / 20.0f;
    char strength_lbl[64];
    snprintf(strength_lbl, sizeof strength_lbl, "Passphrase strength: %s (%zu chars)",
             plen >= 16 ? "Strong" : (plen >= 10 ? "Moderate" : "Weak"), plen);
    field_begin(ui, strength_lbl);
    optics_ui_progress(ui, &(optics_ui_progress_opts){
                               .box = {.id = "passphrase_strength"},
                               .value = strength,
                           });
    optics_ui_close(ui);

    option_group_begin(ui);
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){
                               .label = "Reveal passphrase",
                               .value = &s->reveal_passphrase,
                           });
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){
                               .label = "Auto-lock vault when idle",
                               .value = &s->auto_lock,
                               .appearance = OPTICS_UI_CHECKBOX_SWITCH,
                           });
    optics_ui_close(ui);

    char timeout_lbl[64];
    snprintf(timeout_lbl, sizeof timeout_lbl, "Idle timeout: %.0f min", (double)s->lock_minutes);
    field_begin(ui, timeout_lbl);
    optics_ui_slider(ui, &(optics_ui_slider_opts){
                             .box = {.id = "timeout_slider"},
                             .value = &s->lock_minutes,
                             .min = 1.0f,
                             .max = 60.0f,
                             .step = 1.0f,
                         });
    optics_ui_close(ui);

    field_begin(ui, "Vault storage");
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 12.0f, .cross = OPTICS_UI_CENTER});
    bool m0 = (s->sync_mode == 0);
    if (optics_ui_checkbox(ui,
                           &(optics_ui_checkbox_opts){
                               .label = "Local only",
                               .value = &m0,
                               .appearance = OPTICS_UI_CHECKBOX_RADIO,
                           })
            .changed) {
        s->sync_mode = 0;
    }
    bool m1 = (s->sync_mode == 1);
    if (optics_ui_checkbox(ui,
                           &(optics_ui_checkbox_opts){
                               .label = "Encrypted sync",
                               .value = &m1,
                               .appearance = OPTICS_UI_CHECKBOX_RADIO,
                           })
            .changed) {
        s->sync_mode = 1;
    }
    optics_ui_close(ui);
    optics_ui_close(ui);

    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 8.0f, .cross = OPTICS_UI_CENTER});
    if (optics_ui_button(ui,
                         &(optics_ui_button_opts){
                             .label = "Lock vault",
                             .variant = OPTICS_UI_BUTTON_PRIMARY,
                         })
            .clicked) {
        snprintf(s->status, sizeof s->status, "Vault locked");
    }
    if (optics_ui_button(ui, &(optics_ui_button_opts){.label = "Copy recovery key"}).clicked) {
        snprintf(s->status, sizeof s->status, "Recovery key copied to clipboard");
    }
    optics_ui_close(ui);
}

static void draw_notifications_page(optics_ui *ui, settings_state *s) {
    page_header(ui, "Notifications", "Desktop banners, sound cues, and alert priority.");

    option_group_begin(ui);
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){
                               .label = "Show desktop banners",
                               .value = &s->desktop_banners,
                               .appearance = OPTICS_UI_CHECKBOX_SWITCH,
                           });
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){
                               .label = "Play alert sound",
                               .value = &s->alert_sound,
                               .appearance = OPTICS_UI_CHECKBOX_SWITCH,
                           });
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){
                               .label = "Quiet hours (22:00 - 08:00)",
                               .value = &s->quiet_hours,
                               .appearance = OPTICS_UI_CHECKBOX_SWITCH,
                           });
    optics_ui_close(ui);

    field_begin(ui, "Categories");
    option_group_begin(ui);
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){
                               .label = "Security & sign-in alerts",
                               .value = &s->notify_security,
                           });
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){
                               .label = "Background sync status",
                               .value = &s->notify_sync,
                           });
    optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){
                               .label = "Release announcements",
                               .value = &s->notify_updates,
                           });
    optics_ui_close(ui);
    optics_ui_close(ui);

    field_begin(ui, "Delivery threshold");
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 12.0f, .cross = OPTICS_UI_CENTER});
    bool p0 = (s->notify_priority == 0);
    if (optics_ui_checkbox(ui,
                           &(optics_ui_checkbox_opts){
                               .label = "All activity",
                               .value = &p0,
                               .appearance = OPTICS_UI_CHECKBOX_RADIO,
                           })
            .changed) {
        s->notify_priority = 0;
    }
    bool p1 = (s->notify_priority == 1);
    if (optics_ui_checkbox(ui,
                           &(optics_ui_checkbox_opts){
                               .label = "Important only",
                               .value = &p1,
                               .appearance = OPTICS_UI_CHECKBOX_RADIO,
                           })
            .changed) {
        s->notify_priority = 1;
    }
    bool p2 = (s->notify_priority == 2);
    if (optics_ui_checkbox(ui,
                           &(optics_ui_checkbox_opts){
                               .label = "Critical only",
                               .value = &p2,
                               .appearance = OPTICS_UI_CHECKBOX_RADIO,
                           })
            .changed) {
        s->notify_priority = 2;
    }
    optics_ui_close(ui);
    optics_ui_close(ui);

    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 8.0f, .cross = OPTICS_UI_CENTER});
    if (optics_ui_button(ui, &(optics_ui_button_opts){.label = "Send test alert"}).clicked) {
        snprintf(s->status, sizeof s->status, "Test notification dispatched (%s)",
                 s->quiet_hours ? "silenced by quiet hours" : "delivered");
    }
    optics_ui_close(ui);
}

static void draw_about_page(optics_ui *ui, settings_state *s) {
    page_header(ui, "About Optics",
                "Pure C23 2D graphics and immediate-mode UI stack with zero-override stock skins.");

    option_group_begin(ui);
    char line[128];
    snprintf(line, sizeof line, "Active theme preset: %s", preset_name(s->preset));
    optics_ui_label(ui, &(optics_ui_label_opts){.text = line});
    snprintf(line, sizeof line, "Text scale: %.0f%%   |   Reduced motion: %s",
             (double)(s->text_scale * 100.0f), s->reduced_motion ? "On" : "Off");
    optics_ui_label(ui, &(optics_ui_label_opts){.text = line});
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = "Hotkeys: 1-5 switch sections, drag sidebar edge to resize, "
                                    "Esc to quit.",
                            .wrap = true,
                        });
    optics_ui_close(ui);

    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 8.0f, .cross = OPTICS_UI_CENTER});
    if (optics_ui_button(ui, &(optics_ui_button_opts){.label = "Copy diagnostics"}).clicked) {
        snprintf(s->status, sizeof s->status, "Copied diagnostics summary");
    }
    if (optics_ui_button(ui,
                         &(optics_ui_button_opts){
                             .label = "Check for updates",
                             .variant = OPTICS_UI_BUTTON_SUBTLE,
                         })
            .clicked) {
        snprintf(s->status, sizeof s->status, "Optics is up to date");
    }
    optics_ui_close(ui);
}

static void build(optics_ui *ui, const optics_ui_input *in, void *user) {
    settings_state *s = user;

    for (uint32_t k = 0; k < in->key_count; k++) {
        if (!in->keys[k].pressed)
            continue;
        if (in->keys[k].key == OPTICS_UI_KEY_ESCAPE) {
            optics_app_quit();
            return;
        }
        if (in->keys[k].key >= '1' && in->keys[k].key <= '5' &&
            optics_ui_text_context_get(ui).utf8 == nullptr) {
            s->page = (uint32_t)(in->keys[k].key - '1');
        }
    }

    if (!s->preset_initialized || s->applied_preset != s->preset)
        apply_preset(ui, s);

    const optics_ui_theme th = optics_ui_get_theme(ui);

    /* Full-bleed adaptive two-pane layout: tonal sidebar (`color_surface`)
     * + interactive split handle + scrollable main workspace (`color_bg`). */
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){
                                .box = {.flex = 1.0f},
                                .gap = 0.0f,
                                .cross = OPTICS_UI_STRETCH,
                            });

    /* Left sidebar: single calm tonal plane (`color_surface`). Top inset (20px)
     * aligns the filter well visually with the main workspace header (24px),
     * while 16px side insets and a 16px filter-to-list gap keep the navigation
     * column airy yet distinctly denser than the content pane. */
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .box = {.width = s->sidebar_width},
                                   .padding = optics_ui_insets_trbl(20.0f, 16.0f, 16.0f, 16.0f),
                                   .gap = 16.0f,
                                   .cross = OPTICS_UI_STRETCH,
                                   .bg = th.color_surface,
                               });

    optics_ui_textedit(ui, &(optics_ui_textedit_opts){
                               .box = {.id = "filter"},
                               .buf = s->search,
                               .cap = sizeof s->search,
                               .placeholder = "Filter settings...",
                           });

    optics_ui_scroll_begin(ui, &(optics_ui_scroll_opts){
                                   .box = {.id = "nav_list", .flex = 1.0f},
                               });
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .gap = 4.0f,
                                   .cross = OPTICS_UI_STRETCH,
                               });
    uint32_t visible = 0;
    for (uint32_t i = 0; i < PAGE_COUNT; i++) {
        if (!contains_ci(PAGES[i].title, s->search) && !contains_ci(PAGES[i].keywords, s->search)) {
            continue;
        }
        visible++;
        if (optics_ui_selectable(ui,
                                 &(optics_ui_selectable_opts){
                                     .label = PAGES[i].title,
                                     .selected = (s->page == i),
                                     .overflow = OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS,
                                 })
                .clicked) {
            s->page = i;
            s->status[0] = '\0';
        }
    }
    if (visible == 0) {
        optics_ui_label(ui, &(optics_ui_label_opts){.text = "No matching sections."});
    }
    optics_ui_close(ui);
    optics_ui_scroll_end(ui);

    /* Keep the small-region workload visible across page changes and scrolling.
     * Its sequence changes on every build, including extra input wakes. */
    if (s->pace_label) {
        char label[32];
        snprintf(label, sizeof label, "Update %08" PRIu64, ++s->label_updates);
        optics_ui_label(ui, &(optics_ui_label_opts){.text = label});
        optics_window_request_animation_frame();
        if (s->page != s->last_label_page) {
            fprintf(stderr, "pace label page=%u updates=%" PRIu64 " time_ns=%" PRId64 "\n", s->page,
                    s->label_updates, (int64_t)optics_window_now_ns());
            s->last_label_page = s->page;
        }
    }

    /* Sidebar footer */
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 8.0f, .cross = OPTICS_UI_CENTER});
    optics_ui_badge(ui, &(optics_ui_badge_opts){.text = preset_name(s->preset), .quiet = true});
    optics_ui_close(ui);

    optics_ui_close(ui); /* left sidebar */

    /* The colour boundary doubles as the sidebar's resize target. */
    optics_ui_split_handle(ui, "sidebar_split", &s->sidebar_width,
                           &(optics_ui_split_opts){
                               .min_size = 180.0f,
                               .max_size = 320.0f,
                               .hit_expand = 4.0f,
                           });

    /* Right main workspace: scrollable & width-bounded for clean reading measure */
    optics_ui_scroll_begin(ui, &(optics_ui_scroll_opts){
                                   .box = {.id = "main_scroll", .flex = 1.0f},
                               });
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .box = {.max_width = 640.0f},
                                   .padding = optics_ui_insets_trbl(24.0f, 32.0f, 32.0f, 32.0f),
                                   .gap = 20.0f,
                                   .cross = OPTICS_UI_STRETCH,
                               });

    switch (s->page) {
    case PAGE_GENERAL:
        draw_general_page(ui, s);
        break;
    case PAGE_APPEARANCE:
        draw_appearance_page(ui, s, &th);
        break;
    case PAGE_SECURITY:
        draw_security_page(ui, s);
        break;
    case PAGE_NOTIFICATIONS:
        draw_notifications_page(ui, s);
        break;
    case PAGE_ABOUT:
        draw_about_page(ui, s);
        break;
    default:
        break;
    }

    if (s->status[0]) {
        optics_ui_label(ui, &(optics_ui_label_opts){
                                .text = s->status,
                                .wrap = true,
                            });
    }

    optics_ui_close(ui); /* page column */
    optics_ui_scroll_end(ui);
    optics_ui_close(ui); /* root two-pane row */
}

int main(int argc, char **argv) {
    settings_state state = {
        .pace_label = argc == 2 && strcmp(argv[1], "--pace-label") == 0,
        .last_label_page = UINT32_MAX,
        .page = PAGE_GENERAL,
        .sidebar_width = 232.0f,
        .preset = PRESET_DARK,
        .text_scale = 1.0f,
        .workspace_name = "Personal Workspace",
        .restore_windows = true,
        .auto_save = true,
        .passphrase = "correct-horse-battery",
        .auto_lock = true,
        .lock_minutes = 15.0f,
        .desktop_banners = true,
        .notify_security = true,
        .notify_sync = true,
    };

    const int status = optics_app_run(&(optics_app_opts){
        .title = "Optics — Settings (Default Theme)",
        .app_id = "org.optics.showcase.default-theme",
        .width = 920,
        .height = 600,
        .build = build,
        .user = &state,
        .devtools = OPTICS_APP_DEVTOOLS_ON, /* Ctrl+Shift+I / Cmd+Option+I (ADR-0195) */
    });
    if (state.pace_label)
        fprintf(stderr, "pace label updates=%" PRIu64 "\n", state.label_updates);
    return status;
}
