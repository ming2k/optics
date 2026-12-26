/* Rendering and frame statistics use only the public UI surface. */
#include "panels.h"
#include <math.h>
#include <optics/ui/patterns.h>
#include <stdio.h>

static void dt_kpi_tile(optics_ui *ui, const dt_palette *p, const char *label, const char *value) {
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .box = {.flex = 1.0f},
                                   .padding = optics_ui_insets_xy(8.0f, 6.0f),
                                   .gap = 2.0f,
                                   .cross = OPTICS_UI_STRETCH,
                                   .bg = p->well,
                                   .border = p->border,
                                   .border_width = 1.0f,
                                   .corner_radii = dt_radii(5.0f),
                               });
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = label,
                            .size = 10.5f,
                            .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text_muted}},
                        });
    optics_ui_label(ui, &(optics_ui_label_opts){
                            .text = value,
                            .size = 13.0f,
                            .weight = 600.0f,
                            .box = {.style = {.fields = OPTICS_UI_STYLE_FG, .fg = p->text}},
                        });
    optics_ui_close(ui);
}

/* ---- Panel 2: Rendering ------------------------------------------- */

static void emit_overlay_toggle(optics_ui *ui, const dt_palette *p, optics_gfx_color dot,
                                const char *label, optics_ui_devtools_state *st, uint32_t bit) {
    bool enabled = (st->overlays & bit) != 0;
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 8.0f, .cross = OPTICS_UI_CENTER});
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                   .box = {.width = 10.0f, .height = 10.0f},
                                   .bg = dot,
                                   .border = p->border,
                                   .border_width = 1.0f,
                                   .corner_radii = dt_radii(5.0f),
                               });
    optics_ui_close(ui);
    if (optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){.label = label, .value = &enabled})
            .changed) {
        if (enabled)
            st->overlays |= bit;
        else
            st->overlays &= ~bit;
    }
    optics_ui_close(ui);
}

void optics_ui__devtools_rendering(optics_ui *ui, const dt_palette *p, optics_ui_devtools_state *st,
                                   const optics_ui_devtools_metrics *m) {
    if (!optics_ui_scroll_begin(
            ui, &(optics_ui_scroll_opts){.box = {.id = "dt_render_sc", .flex = 1.0f}}))
        return;

    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.gap = 8.0f, .cross = OPTICS_UI_STRETCH});

    optics_ui__devtools_card_begin(ui, p, "dt_ov_card");
    optics_ui__devtools_section_header(ui, p, "VISUAL OVERLAYS (ZERO DAMAGE)");
    emit_overlay_toggle(ui, p, p->blue, "Selection box & paint rect", st,
                        OPTICS_UI_DEVTOOLS_OVERLAY_SELECTION);
    emit_overlay_toggle(ui, p, p->cyan, "Layout bounds wireframe", st,
                        OPTICS_UI_DEVTOOLS_OVERLAY_LAYOUT_BOUNDS);
    emit_overlay_toggle(ui, p, p->red, "Damage regions highlight", st,
                        OPTICS_UI_DEVTOOLS_OVERLAY_DAMAGE);
    optics_ui_close(ui);

    optics_ui_stats s = {};
    (void)optics_ui_get_stats(ui, &s);

    optics_ui__devtools_card_begin(ui, p, "dt_pipe_card");
    optics_ui__devtools_section_header(ui, p, "RENDERING & TEXT ATLAS");
    char v1[48], v2[48], v3[48], v4[48];
    if (m && m->draw_commands > 0)
        snprintf(v1, sizeof v1, "%u / %u", m->draw_commands, m->passes);
    else
        snprintf(v1, sizeof v1, "n/a");
    snprintf(v2, sizeof v2, "%u", s.text_glyphs);
    snprintf(v3, sizeof v3, "%u", s.text_atlas_pages);
    snprintf(v4, sizeof v4, "%llu", (unsigned long long)s.text_atlas_uploads);

    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 6.0f, .cross = OPTICS_UI_STRETCH});
    dt_kpi_tile(ui, p, "Draws / Passes", v1);
    dt_kpi_tile(ui, p, "Atlas Glyphs", v2);
    optics_ui_close(ui);
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 6.0f, .cross = OPTICS_UI_STRETCH});
    dt_kpi_tile(ui, p, "Atlas Pages", v3);
    dt_kpi_tile(ui, p, "Atlas Uploads", v4);
    optics_ui_close(ui);
    optics_ui_close(ui);

    optics_ui__devtools_card_begin(ui, p, "dt_dmg_card");
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 8.0f, .cross = OPTICS_UI_CENTER});
    optics_ui__devtools_section_header(ui, p, "DAMAGE REGIONS");
    char badge_txt[32];
    if (!m || !m->damage)
        snprintf(badge_txt, sizeof badge_txt, "n/a");
    else if (m->damage_count == 0)
        snprintf(badge_txt, sizeof badge_txt, "full frame");
    else
        snprintf(badge_txt, sizeof badge_txt, "%u rects", m->damage_count);
    optics_ui_badge(ui, &(optics_ui_badge_opts){
                            .text = badge_txt,
                            .tone = m && m->damage_count > 0 ? p->amber : p->text_muted,
                            .quiet = true,
                        });
    optics_ui_close(ui);

    if (m && m->damage && m->damage_count > 0) {
        const uint32_t show = m->damage_count < 16 ? m->damage_count : 16;
        for (uint32_t i = 0; i < show; ++i) {
            const optics_gfx_rect d = m->damage[i];
            char k[16], v[64];
            snprintf(k, sizeof k, "Region %u", i);
            snprintf(v, sizeof v, "(%.0f, %.0f)   %.0f x %.0f", (double)d.x, (double)d.y,
                     (double)d.w, (double)d.h);
            optics_ui__devtools_kv_row(ui, p, k, v);
        }
    }
    optics_ui_close(ui);

    optics_ui_close(ui);
    optics_ui_scroll_end(ui);
}

/* ---- Panel 3: Frame & Engine Invariants --------------------------- */

void optics_ui__devtools_frame(optics_ui *ui, const dt_palette *p,
                               const optics_ui_devtools_state *st,
                               const optics_ui_devtools_metrics *m) {
    if (!optics_ui_scroll_begin(
            ui, &(optics_ui_scroll_opts){.box = {.id = "dt_frame_sc", .flex = 1.0f}}))
        return;

    optics_ui_stats s = {};
    (void)optics_ui_get_stats(ui, &s);

    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.gap = 8.0f, .cross = OPTICS_UI_STRETCH});

    /* Invariant health badges. */
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 6.0f, .wrap = true, .row_gap = 4.0f});
    if (m && m->frame_allocs_known) {
        optics_ui_badge(ui, &(optics_ui_badge_opts){
                                .text = m->frame_allocs == 0 ? "ZERO-ALLOC OK" : "ALLOC VIOLATION",
                                .tone = m->frame_allocs == 0 ? p->green : p->red,
                            });
    } else {
        optics_ui_badge(ui, &(optics_ui_badge_opts){
                                .text = "ALLOC N/A",
                                .tone = p->text_muted,
                                .quiet = true,
                            });
    }
    optics_ui_badge(ui, &(optics_ui_badge_opts){
                            .text = s.overflow ? "OVERFLOW" : "NO OVERFLOW",
                            .tone = s.overflow ? p->red : p->green,
                        });
    optics_ui_badge(ui, &(optics_ui_badge_opts){
                            .text = s.duplicate_count ? "DUP IDS" : "IDS UNIQUE",
                            .tone = s.duplicate_count ? p->red : p->green,
                        });
    optics_ui_close(ui);

    /* CPU / GPU timing + 32-frame sparkline. */
    optics_ui__devtools_card_begin(ui, p, "dt_timing_card");
    optics_ui__devtools_section_header(ui, p, "FRAME TIMING (16.6ms = 60fps)");

    float peak = 0.0f;
    float sum = 0.0f;
    for (uint32_t i = 0; i < st->cpu_history_count; ++i) {
        const float v = st->cpu_history[i];
        if (v > peak)
            peak = v;
        sum += v;
    }
    const float avg = st->cpu_history_count > 0 ? sum / (float)st->cpu_history_count : 0.0f;

    char c_now[32], c_avg[32], c_peak[32], g_now[32];
    if (m && m->cpu_frame_ms > 0.0f) {
        snprintf(c_now, sizeof c_now, "%.2f ms", (double)m->cpu_frame_ms);
        snprintf(c_avg, sizeof c_avg, "%.2f ms", (double)avg);
        snprintf(c_peak, sizeof c_peak, "%.2f ms", (double)peak);
    } else {
        snprintf(c_now, sizeof c_now, "n/a");
        snprintf(c_avg, sizeof c_avg, "n/a");
        snprintf(c_peak, sizeof c_peak, "n/a");
    }
    if (m && m->gpu_frame_ms > 0.0f)
        snprintf(g_now, sizeof g_now, "%.2f ms", (double)m->gpu_frame_ms);
    else
        snprintf(g_now, sizeof g_now, "n/a");

    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 6.0f, .cross = OPTICS_UI_STRETCH});
    dt_kpi_tile(ui, p, "CPU Now", c_now);
    dt_kpi_tile(ui, p, "CPU Avg", c_avg);
    dt_kpi_tile(ui, p, "CPU Peak", c_peak);
    dt_kpi_tile(ui, p, "GPU", g_now);
    optics_ui_close(ui);

    /* Visual bar sparkline over rolling CPU frame history. */
    if (st->cpu_history_count > 0) {
        const float bar_max_h = 36.0f;
        const float ref_ms = peak > 16.6f ? peak : 16.6f;
        optics_ui_row_begin(ui, &(optics_ui_layout_opts){
                                    .box = {.height = bar_max_h + 8.0f},
                                    .padding = optics_ui_insets_xy(6.0f, 4.0f),
                                    .gap = 2.0f,
                                    .cross = OPTICS_UI_END,
                                    .bg = p->well,
                                    .border = p->border,
                                    .border_width = 1.0f,
                                    .corner_radii = dt_radii(4.0f),
                                });
        for (uint32_t i = 0; i < st->cpu_history_count; ++i) {
            const uint32_t idx = (st->cpu_history_head + OPTICS_UI_DEVTOOLS_HISTORY_LEN -
                                  st->cpu_history_count + i) %
                                 OPTICS_UI_DEVTOOLS_HISTORY_LEN;
            const float ms = st->cpu_history[idx];
            float h = (ms / ref_ms) * bar_max_h;
            if (h < 2.0f)
                h = 2.0f;
            if (h > bar_max_h)
                h = bar_max_h;
            const optics_gfx_color col = ms > 16.6f ? p->red : (ms > 8.0f ? p->amber : p->green);
            optics_ui_column_begin(ui, &(optics_ui_layout_opts){
                                           .box = {.flex = 1.0f, .height = h},
                                           .bg = col,
                                           .corner_radii = dt_radii(2.0f),
                                       });
            optics_ui_close(ui);
        }
        optics_ui_close(ui);
    }
    optics_ui_close(ui);

    /* Memory & Store gauges. */
    optics_ui__devtools_card_begin(ui, p, "dt_mem_card");
    optics_ui__devtools_section_header(ui, p, "MEMORY & STORE");

    char line[96];
    const float arena_ratio =
        s.arena_capacity > 0 ? (float)s.arena_used / (float)s.arena_capacity : 0.0f;
    snprintf(line, sizeof line, "%zu / %zu B (%.0f%%)", s.arena_used, s.arena_capacity,
             (double)(arena_ratio * 100.0f));
    optics_ui__devtools_kv_row(ui, p, "Arena", line);
    (void)optics_ui_progress(ui, &(optics_ui_progress_opts){
                                     .box = {.id = "dt_arena_bar"},
                                     .value = arena_ratio,
                                     .thickness = 6.0f,
                                     .label = "Arena usage",
                                 });

    const float node_ratio =
        s.node_capacity > 0 ? (float)s.live_nodes / (float)s.node_capacity : 0.0f;
    snprintf(line, sizeof line, "%u / %u (%.0f%%)", s.live_nodes, s.node_capacity,
             (double)(node_ratio * 100.0f));
    optics_ui__devtools_kv_row(ui, p, "Nodes", line);
    (void)optics_ui_progress(ui, &(optics_ui_progress_opts){
                                     .box = {.id = "dt_node_bar"},
                                     .value = node_ratio,
                                     .thickness = 6.0f,
                                     .label = "Node store usage",
                                 });

    if (m && m->bytes_resident > 0)
        snprintf(line, sizeof line, "%zu KiB", m->bytes_resident / 1024u);
    else
        snprintf(line, sizeof line, "n/a");
    optics_ui__devtools_kv_row(ui, p, "GPU Mem", line);

    snprintf(line, sizeof line, "gen %llu  pres %llu  style %u  ov %u",
             (unsigned long long)s.generation, (unsigned long long)s.presented_generation,
             s.style_depth, s.open_overlays);
    optics_ui__devtools_kv_row(ui, p, "Counters", line);
    optics_ui_close(ui);

    optics_ui_close(ui);
    optics_ui_scroll_end(ui);
}
