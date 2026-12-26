/* segmented.c — segmented control pattern implementation. */

#include "../internal.h"
#include "../store/node.h"
#include "../style/style.h"
#include <optics/ui/patterns.h>

#include <math.h>
#include <stdio.h>

bool optics_ui_segmented_control(optics_ui *ui, const optics_ui_segmented_opts *opts) {
    if (!opts)
        return false;
    const char *id_str = opts->id;
    const optics_ui_segmented_item *items = opts->items;
    const uint32_t item_count = opts->item_count;
    uint32_t *selected_index = opts->selected_index;

    if (!ui || !items || item_count == 0 || !selected_index)
        return false;

    optics_ui_push_id(ui, id_str ? id_str : "segmented");

    const bool compact = opts && opts->compact;
    const float h = (opts && opts->height > 0.0f)
                        ? opts->height
                        : optics_ui__control_height(ui, compact ? 28.0f : 32.0f);
    const float theme_r = ui->theme.corner_radius > 0.0f ? ui->theme.corner_radius : 6.0f;
    const float radius = compact ? fminf(theme_r, 6.0f) : theme_r;
    const float seg_pad = compact ? 8.0f : 12.0f;
    const float border_w = ui->theme.border_width;
    const optics_gfx_color border_color = ui->theme.color_border;
    const bool outlined = isfinite(border_w) && border_w > 0.0f && (border_color >> 24) != 0;
    const float well_spacing = 3.0f;
    /* The frame stroke is centred on the grid bounds. Its inner half is
     * the entire inset for joined segments. */
    const float track_pad = outlined ? border_w * 0.5f : well_spacing;
    const float inner_radius = fmaxf(0.0f, radius - track_pad);

    optics_gfx_color bg = border_w > 0.0f ? ui->theme.color_bg : ui->theme.color_surface_sunken;

    /* Raised neutral thumb inside a recessed well (Accent Scarcity: reserve
     * `color_accent` for primary CTAs and state toggles). On a light borderless
     * well (`color_surface_sunken`), the thumb lifts to `color_surface_elevated`
     * (crisp white); on dark or outlined tracks it lifts to `color_active`. */
    uint8_t bg_r = 0, bg_g = 0, bg_b = 0, bg_a = 0;
    optics_gfx_color_unpack(ui->theme.color_bg, &bg_r, &bg_g, &bg_b, &bg_a);
    const bool light_canvas = ((uint32_t)bg_r + (uint32_t)bg_g + (uint32_t)bg_b) > 384u;
    const optics_gfx_color thumb_bg =
        (!outlined && light_canvas && (ui->theme.color_surface_elevated >> 24) != 0)
            ? ui->theme.color_surface_elevated
            : ui->theme.color_active;
    const optics_gfx_color inactive_fg = optics_ui__lerp_color(bg, ui->theme.color_fg, 0.78f);

    /* Outer equal-track grid (ADR-0194): guarantees flush-fitted, equal-width
     * segments both when stretched by a parent column (sidebar) and when
     * hugging intrinsic width in a row, with zero manual child height math. */
    optics_ui_grid_opts grid_opts = {
        .box =
            {
                /* Stable identity for the track surface, independent of
                 * sibling order (ADR-0026). */
                .id = "track_body",
                .height = h,
            },
        .columns = (int)item_count,
        .col_gap = outlined ? 0.0f : well_spacing,
        .padding = optics_ui_insets_all(track_pad),
        .align = OPTICS_UI_STRETCH,
        .cross = OPTICS_UI_STRETCH,
        .corner_radii = optics_gfx_corner_radii_uniform(radius),
        .border_width = outlined ? border_w : 0.0f,
        .bg = bg,
        .border = outlined ? border_color : 0,
    };

    optics_ui_grid_begin(ui, &grid_opts);

    bool changed = false;
    uint32_t curr_sel = *selected_index;

    for (uint32_t i = 0; i < item_count; i++) {
        const optics_ui_segmented_item *item = &items[i];
        bool is_selected = (i == curr_sel);
        char item_id[32];
        snprintf(item_id, sizeof(item_id), "seg_%u", i);

        optics_ui_button_opts btn = {
            .box =
                {
                    .id = item_id,
                    .style =
                        {
                            .bg_pressed = thumb_bg,
                            .fg = is_selected ? ui->theme.color_fg : inactive_fg,
                            .padding = seg_pad,
                            .corner_radius = inner_radius,
                            .fields = OPTICS_UI_STYLE_BG_PRESSED | OPTICS_UI_STYLE_FG |
                                      OPTICS_UI_STYLE_PADDING | OPTICS_UI_STYLE_CORNER_RADIUS,
                        },
                },
            .label = item->label,
            .icon = item->icon,
            .variant = OPTICS_UI_BUTTON_SUBTLE,
            .active = is_selected,
        };

        if (opts && opts->min_item_width > 0.0f) {
            btn.box.min_width = opts->min_item_width;
        }

        optics_ui_button_join join = OPTICS_UI_BUTTON_JOIN_NONE;
        if (outlined) {
            btn.box.style.fields |= OPTICS_UI_STYLE_BORDER_WIDTH;
            if (i > 0)
                join |= OPTICS_UI_BUTTON_JOIN_LEFT;
            if (i + 1 < item_count)
                join |= OPTICS_UI_BUTTON_JOIN_RIGHT;
        }
        optics_ui_response resp = optics_ui__button(ui, &btn, join);

        if (!item->disabled && resp.clicked && !is_selected) {
            *selected_index = i;
            changed = true;
        }
    }

    optics_ui_grid_end(ui);
    optics_ui_pop_id(ui);

    return changed;
}
