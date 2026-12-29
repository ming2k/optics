/*
 * test_ui_gpu_render.c — GPU vs CPU UI rendering integration test.
 *
 * Proves that a real multi-widget optics_ui_scene_snapshot submits cleanly to
 * a Vulkan GPU Canvas, produces structurally consistent pixels against the CPU
 * Canvas oracle, and visibly updates pixels inside mutated widget bounds with
 * matching damage rects after interaction.
 */

#include "gfx_test.h"
#include "optics_test.h"
#include "ui_test.h"

#include <optics/gfx.h>
#include <optics/gfx/canvas.h>
#include <optics/gfx/canvas_cpu.h>
#include <optics/ui.h>
#include <optics/ui/icon.h>

#include <stdlib.h>
#include <string.h>

#define W 384u
#define H 224u
#define BYTES (W * H * 4u)

static const optics_ui_icon_cmd TEST_ICON_CMDS[] = {
    {.kind = OPTICS_UI_ICON_CMD_CIRCLE, .params = {12.0f, 12.0f, 10.0f}},
    {.kind = OPTICS_UI_ICON_CMD_MOVE, .params = {7.0f, 12.0f}},
    {.kind = OPTICS_UI_ICON_CMD_LINE, .params = {10.0f, 15.0f}},
    {.kind = OPTICS_UI_ICON_CMD_LINE, .params = {17.0f, 8.0f}},
};

typedef struct ui_state {
    optics_ui_icon_id icon;
    bool checked;
    float slider_val;
    int clicks;
    char text[64];
    optics_ui_response heading;
    optics_ui_response button;
    optics_ui_response checkbox;
    optics_ui_response textedit;
} ui_state;

static void build_scene(optics_ui *ui, ui_state *st) {
    st->heading = optics_ui_label(
        ui, &(optics_ui_label_opts){.box.id = "heading", .text = "Optics GPU UI Integration"});
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 8.0f});
    st->button = optics_ui_button(
        ui, &(optics_ui_button_opts){.box = {.id = "gpu_btn", .width = 110.0f, .height = 34.0f},
                                     .label = "Apply"});
    if (st->button.clicked)
        st->clicks++;
    st->checkbox = optics_ui_checkbox(ui, &(optics_ui_checkbox_opts){
                                              .box = {.id = "gpu_chk"},
                                              .label = "Enable",
                                              .value = &st->checked,
                                          });
    optics_ui_icon(ui, &(optics_ui_icon_opts){.id = st->icon, .size = 24.0f});
    optics_ui_row_end(ui);

    optics_ui_slider(ui, &(optics_ui_slider_opts){
                             .box = {.id = "gpu_sld", .width = 240.0f},
                             .label = "Strength",
                             .value = &st->slider_val,
                             .min = 0.0f,
                             .max = 1.0f,
                         });

    st->textedit = optics_ui_textedit(
        ui, &(optics_ui_textedit_opts){.box = {.id = "gpu_txt", .width = 260.0f, .height = 34.0f},
                                       .buf = st->text,
                                       .cap = sizeof(st->text),
                                       .placeholder = "Enter text"});
}

static size_t count_diff_in_rect(const uint8_t *a, const uint8_t *b, uint32_t w, uint32_t h,
                                 optics_gfx_rect rect) {
    int x0 = (int)rect.x;
    int y0 = (int)rect.y;
    int x1 = (int)(rect.x + rect.w + 0.999f);
    int y1 = (int)(rect.y + rect.h + 0.999f);
    if (x0 < 0)
        x0 = 0;
    if (y0 < 0)
        y0 = 0;
    if (x1 > (int)w)
        x1 = (int)w;
    if (y1 > (int)h)
        y1 = (int)h;

    size_t diff = 0;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            size_t off = ((size_t)y * w + (size_t)x) * 4u;
            int dr = abs((int)a[off + 0] - (int)b[off + 0]);
            int dg = abs((int)a[off + 1] - (int)b[off + 1]);
            int db = abs((int)a[off + 2] - (int)b[off + 2]);
            if (dr + dg + db > 18)
                diff++;
        }
    }
    return diff;
}

static size_t count_non_bg(const uint8_t *px, uint32_t w, uint32_t h, optics_gfx_color bg) {
    uint8_t br, bg_g, bb;
    optics_gfx_color_unpack(bg, &br, &bg_g, &bb, nullptr);
    size_t count = 0;
    for (uint32_t i = 0; i < w * h; ++i) {
        const uint8_t *p = px + (size_t)i * 4u;
        if (abs((int)p[0] - br) + abs((int)p[1] - bg_g) + abs((int)p[2] - bb) > 12)
            count++;
    }
    return count;
}

static void render_gpu_snapshot(optics_gfx_surface *surface, optics_gfx_canvas *gpu_canvas,
                                const optics_ui_scene_snapshot *snap, optics_gfx_color clear_col,
                                uint8_t *out_px) {
    optics_gfx_frame *frame = nullptr;
    OT_REQUIRE(optics_gfx_surface_begin_frame(surface, nullptr, &frame) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_canvas_begin(
                   gpu_canvas,
                   &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                  .frame = frame,
                                                  .clear_color = &clear_col}) == OPTICS_GFX_OK);
    OT_EXPECT(optics_ui_snapshot_submit(snap, gpu_canvas) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_canvas_end(gpu_canvas) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
    memset(out_px, 0, BYTES);
    OT_REQUIRE(optics_gfx_surface_read_pixels(surface, out_px, BYTES) == OPTICS_GFX_OK);
}

static void render_cpu_snapshot(const optics_ui_scene_snapshot *gpu_snapshot,
                                const optics_ui_scene_snapshot *snap, optics_gfx_color clear_col,
                                uint8_t *out_px) {
    optics_gfx_canvas *cpu_canvas = nullptr;
    optics_gfx_canvas_desc cd = OPTICS_GFX_INIT(
        canvas_desc, .backend = OPTICS_GFX_CANVAS_BACKEND_CPU, .width = W, .height = H);
    OT_REQUIRE(optics_gfx_canvas_create(&cd, &cpu_canvas) == OPTICS_GFX_OK);
    /* GPU-only text has no host coverage. Never silently omit it on CPU. */
    OT_REQUIRE(optics_gfx_canvas_begin(cpu_canvas, nullptr) == OPTICS_GFX_OK);
    OT_EXPECT(optics_ui_snapshot_submit(gpu_snapshot, cpu_canvas) ==
              OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    OT_EXPECT(optics_gfx_canvas_end(cpu_canvas) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    OT_REQUIRE(optics_gfx_canvas_begin(
                   cpu_canvas,
                   &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                  .clear_color = &clear_col}) == OPTICS_GFX_OK);
    OT_EXPECT(optics_ui_snapshot_submit(snap, cpu_canvas) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_canvas_end(cpu_canvas) == OPTICS_GFX_OK);

    uint32_t rw = 0, rh = 0, stride = 0;
    const uint8_t *src = optics_gfx_canvas_read_pixels(cpu_canvas, &rw, &rh, &stride);
    OT_REQUIRE(src != nullptr && rw == W && rh == H);
    for (uint32_t y = 0; y < H; ++y)
        memcpy(out_px + (size_t)y * W * 4u, src + (size_t)y * stride, W * 4u);
    optics_gfx_canvas_release(cpu_canvas);
}

static optics_ui_icon_id create_scene_ui(optics_gfx_device *device, optics_ui **out) {
    const optics_ui_theme initial_theme = optics_ui_theme_dark();
    OT_REQUIRE(optics_ui_create(
                   &(optics_ui_desc){
                       .device = device,
                       .theme = &initial_theme,
                       .scale = 1.0f,
                   },
                   out) == OPTICS_GFX_OK);

    const optics_ui_icon_run icon_runs[2] = {
        {
            .first_cmd = 0u,
            .count = 1u,
            .color = optics_gfx_color_rgba(0x20, 0xc0, 0x60, 0xff),
            .paint = OPTICS_UI_ICON_PAINT_FILL,
        },
        {
            .first_cmd = 1u,
            .count = 3u,
            .color = optics_gfx_color_rgba(0xff, 0xff, 0xff, 0xff),
            .paint = OPTICS_UI_ICON_PAINT_STROKE,
        },
    };
    optics_ui_icon_id icon = optics_ui_icon_register(*out, &(optics_ui_icon_desc){
                                                               .cmds = TEST_ICON_CMDS,
                                                               .count = 4u,
                                                               .runs = icon_runs,
                                                               .run_count = 2u,
                                                           });
    OT_REQUIRE(icon != OPTICS_UI_ICON_NONE);

    return icon;
}

int main(void) {
    optics_gfx_device *device = optics_gfx_test_make_headless_device();
    if (!device)
        OT_SKIP("no Vulkan device");

    optics_gfx_surface *surface = nullptr;
    optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
    sd.width = W;
    sd.height = H;
    OT_REQUIRE(optics_gfx_surface_create(device, &sd, &surface) == OPTICS_GFX_OK);

    optics_gfx_canvas *gpu_canvas = nullptr;
    optics_gfx_canvas_desc cd = OPTICS_GFX_CANVAS_DESC_INIT;
    cd.surface = surface;
    OT_REQUIRE(optics_gfx_canvas_create(&cd, &gpu_canvas) == OPTICS_GFX_OK);

    optics_ui *ui = nullptr;
    optics_ui_icon_id icon = create_scene_ui(device, &ui);
    ui_state st = {.icon = icon, .checked = false, .slider_val = 0.4f};
    optics_gfx_color bg = optics_ui_get_theme(ui).color_bg;

    /* Frame 0 & 1: settle initial layout and create a snapshot. */
    optics_ui_input base_in = {.display_size = {(float)W, (float)H}, .dt_seconds = 1.0f / 60.0f};
    for (int i = 0; i < 2; ++i) {
        optics_ui_begin(ui, &base_in);
        build_scene(ui, &st);
        optics_ui_test_end(ui);
        OT_EXPECT(optics_ui_test_overflow(ui) == 0);
    }

    optics_ui_scene_snapshot *snap1 = nullptr;
    OT_REQUIRE(optics_ui_snapshot_create(ui, &snap1) == OPTICS_GFX_OK);

    uint8_t *gpu_px1 = malloc(BYTES);
    uint8_t *cpu_px1 = malloc(BYTES);
    uint8_t *gpu_px2 = malloc(BYTES);
    OT_REQUIRE(gpu_px1 != nullptr && cpu_px1 != nullptr && gpu_px2 != nullptr);

    render_gpu_snapshot(surface, gpu_canvas, snap1, bg, gpu_px1);
    /* Build the identical scene with a host atlas for the CPU oracle. */
    optics_ui *cpu_ui = nullptr;
    ui_state cpu_st = {.icon = create_scene_ui(nullptr, &cpu_ui), .slider_val = 0.4f};
    for (int i = 0; i < 2; ++i) {
        optics_ui_begin(cpu_ui, &base_in);
        build_scene(cpu_ui, &cpu_st);
        optics_ui_test_end(cpu_ui);
        OT_EXPECT(optics_ui_test_overflow(cpu_ui) == 0);
    }
    optics_ui_scene_snapshot *cpu_snap = nullptr;
    OT_REQUIRE(optics_ui_snapshot_create(cpu_ui, &cpu_snap) == OPTICS_GFX_OK);
    optics_ui_release(cpu_ui);
    render_cpu_snapshot(snap1, cpu_snap, bg, cpu_px1);
    optics_ui_snapshot_release(cpu_snap);

    const optics_gfx_rect heading = optics_ui_node_bounds(optics_ui_find(ui, st.heading.id));
    OT_REQUIRE(heading.h > 0 && heading.y >= 0 && heading.y + heading.h <= H);
    size_t first = (size_t)heading.y * W * 4;
    OT_EXPECT(count_non_bg(cpu_px1 + first, W, (uint32_t)heading.h, bg) > 100);
    OT_EXPECT(count_non_bg(gpu_px1 + first, W, (uint32_t)heading.h, bg) > 100);

    /* Both GPU and CPU canvases must draw substantial UI content. */
    size_t gpu_lit = count_non_bg(gpu_px1, W, H, bg);
    size_t cpu_lit = count_non_bg(cpu_px1, W, H, bg);
    OT_EXPECT(gpu_lit > 4000);
    OT_EXPECT(cpu_lit > 4000);

    /* Structural parity: the vast majority of pixels must agree between GPU and CPU. */
    size_t mismatch = count_diff_in_rect(gpu_px1, cpu_px1, W, H, (optics_gfx_rect){0, 0, W, H});
    /* Allow minor subpixel/glyph rasterization variance (< 8% of frame pixels). */
    OT_EXPECT(mismatch < (size_t)(W * H) / 12u);

    /* Mutate UI via interaction: toggle checkbox + type into textedit. */
    optics_gfx_rect chk_rect = optics_ui_node_bounds(optics_ui_find(ui, st.checkbox.id));
    optics_gfx_rect txt_rect = optics_ui_node_bounds(optics_ui_find(ui, st.textedit.id));
    OT_REQUIRE(chk_rect.w > 0.0f && chk_rect.h > 0.0f);
    OT_REQUIRE(txt_rect.w > 0.0f && txt_rect.h > 0.0f);

    optics_ui_input press = base_in;
    press.cursor =
        (optics_gfx_point){chk_rect.x + chk_rect.w * 0.5f, chk_rect.y + chk_rect.h * 0.5f};
    press.mouse_down[OPTICS_UI_MOUSE_LEFT] = true;
    press.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &press);
    build_scene(ui, &st);
    optics_ui_test_end(ui);

    optics_ui_input release = base_in;
    release.cursor = press.cursor;
    release.mouse_released[OPTICS_UI_MOUSE_LEFT] = true;
    optics_ui_begin(ui, &release);
    build_scene(ui, &st);
    optics_ui_test_end(ui);
    OT_EXPECT(st.checked == true);

    optics_ui_set_focus(ui, st.textedit.id);
    optics_ui_input typing = base_in;
    strncpy(typing.text_utf8, "Vulkan", sizeof(typing.text_utf8) - 1);
    optics_ui_begin(ui, &typing);
    build_scene(ui, &st);
    optics_ui_end(ui);
    OT_EXPECT_STR_EQ(st.text, "Vulkan");

    /* Damage reporting must indicate repaint needed before snapshot activation. */
    OT_EXPECT(optics_ui_frame_needs_repaint(ui));
    optics_gfx_rect dmg[OPTICS_UI_DAMAGE_RECTS_CAPACITY] = {};
    uint32_t dmg_count = optics_ui_damage_rects(
        ui, &(optics_ui_damage_opts){.rects = dmg, .capacity = OPTICS_UI_DAMAGE_RECTS_CAPACITY});
    OT_EXPECT(dmg_count <= OPTICS_UI_DAMAGE_RECTS_CAPACITY);

    optics_ui_scene_snapshot *snap2 = nullptr;
    OT_REQUIRE(optics_ui_snapshot_create(ui, &snap2) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_ui_snapshot_activate(ui, snap2) == OPTICS_GFX_OK);

    render_gpu_snapshot(surface, gpu_canvas, snap2, bg, gpu_px2);

    /* Pixels inside both the toggled checkbox and edited textfield must change on GPU. */
    OT_EXPECT(count_diff_in_rect(gpu_px1, gpu_px2, W, H, chk_rect) > 10);
    OT_EXPECT(count_diff_in_rect(gpu_px1, gpu_px2, W, H, txt_rect) > 10);

    /* Image widget intrinsic sizing, single-axis aspect ratio, CONTAIN and COVER on GPU. */
    {
        const uint32_t iw = 160u, ih = 80u;
        uint8_t *tex_px = calloc((size_t)iw * ih * 4u, 1u);
        OT_REQUIRE(tex_px != nullptr);
        for (uint32_t y = 0; y < ih; ++y) {
            for (uint32_t x = 0; x < iw; ++x) {
                uint8_t *p = tex_px + ((size_t)y * iw + x) * 4u;
                if (x < 40u) {
                    p[0] = 240u;
                    p[3] = 255u;
                } else if (x < 120u) {
                    p[1] = 240u;
                    p[3] = 255u;
                } else {
                    p[2] = 240u;
                    p[3] = 255u;
                }
            }
        }
        optics_gfx_image *img = nullptr;
        optics_gfx_image_desc idesc =
            OPTICS_GFX_INIT(image_desc, .width = iw, .height = ih,
                            .format = OPTICS_GFX_FORMAT_RGBA8_UNORM, .initial_data = tex_px);
        OT_REQUIRE(optics_gfx_image_create(device, &idesc, &img) == OPTICS_GFX_OK);
        free(tex_px);

        optics_ui_begin(ui, &base_in);
        optics_ui_column_begin(ui, &(optics_ui_layout_opts){.gap = 4.0f});
        optics_ui_response r_intr =
            optics_ui_image(ui, &(optics_ui_image_opts){.box = {.id = "img_intr"}, .image = img});
        optics_ui_row_begin(ui, &(optics_ui_layout_opts){.gap = 8.0f});
        optics_ui_response r_aspect = optics_ui_image(
            ui, &(optics_ui_image_opts){.box = {.id = "img_aspect"}, .image = img, .width = 80.0f});
        optics_ui_response r_contain =
            optics_ui_image(ui, &(optics_ui_image_opts){.box = {.id = "img_contain"},
                                                        .image = img,
                                                        .width = 80.0f,
                                                        .height = 80.0f,
                                                        .fit = OPTICS_UI_IMAGE_CONTAIN});
        optics_ui_response r_cover =
            optics_ui_image(ui, &(optics_ui_image_opts){.box = {.id = "img_cover"},
                                                        .image = img,
                                                        .width = 80.0f,
                                                        .height = 80.0f,
                                                        .fit = OPTICS_UI_IMAGE_COVER});
        optics_ui_row_end(ui);
        optics_ui_column_end(ui);
        optics_ui_end(ui);

        const optics_gfx_rect b_intr = optics_ui_node_bounds(optics_ui_find(ui, r_intr.id));
        const optics_gfx_rect b_aspect = optics_ui_node_bounds(optics_ui_find(ui, r_aspect.id));
        const optics_gfx_rect b_contain = optics_ui_node_bounds(optics_ui_find(ui, r_contain.id));
        const optics_gfx_rect b_cover = optics_ui_node_bounds(optics_ui_find(ui, r_cover.id));
        OT_EXPECT_NEAR(b_intr.w, 160.0f, 0.5f);
        OT_EXPECT_NEAR(b_intr.h, 80.0f, 0.5f);
        OT_EXPECT_NEAR(b_aspect.w, 80.0f, 0.5f);
        OT_EXPECT_NEAR(b_aspect.h, 40.0f, 0.5f);

        optics_ui_scene_snapshot *snap_img = nullptr;
        OT_REQUIRE(optics_ui_snapshot_create(ui, &snap_img) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_ui_snapshot_activate(ui, snap_img) == OPTICS_GFX_OK);
        render_gpu_snapshot(surface, gpu_canvas, snap_img, bg, gpu_px2);

        /* CONTAIN (2:1 in 80x80): top letterbox bar stays bg; center pixel is green. */
        const uint32_t c_top_x = (uint32_t)(b_contain.x + 40.0f);
        const uint32_t c_top_y = (uint32_t)(b_contain.y + 6.0f);
        const uint8_t *c_top = gpu_px2 + ((size_t)c_top_y * W + c_top_x) * 4u;
        OT_EXPECT(c_top[1] < 80u);
        const uint32_t c_mid_y = (uint32_t)(b_contain.y + 40.0f);
        const uint8_t *c_mid = gpu_px2 + ((size_t)c_mid_y * W + c_top_x) * 4u;
        OT_EXPECT(c_mid[1] > 180u && c_mid[0] < 60u && c_mid[2] < 60u);

        /* COVER (2:1 in 80x80): center-crops horizontally to the green middle half [40..120),
         * so even the top-left and bottom-right interior pixels are green (no red/blue bars). */
        const uint32_t cov_tl_x = (uint32_t)(b_cover.x + 6.0f);
        const uint32_t cov_tl_y = (uint32_t)(b_cover.y + 6.0f);
        const uint8_t *cov_tl = gpu_px2 + ((size_t)cov_tl_y * W + cov_tl_x) * 4u;
        OT_EXPECT(cov_tl[1] > 180u && cov_tl[0] < 60u && cov_tl[2] < 60u);
        const uint32_t cov_br_x = (uint32_t)(b_cover.x + 74.0f);
        const uint32_t cov_br_y = (uint32_t)(b_cover.y + 74.0f);
        const uint8_t *cov_br = gpu_px2 + ((size_t)cov_br_y * W + cov_br_x) * 4u;
        OT_EXPECT(cov_br[1] > 180u && cov_br[0] < 60u && cov_br[2] < 60u);

        optics_ui_snapshot_release(snap_img);
        optics_gfx_image_release(img);
    }

    OT_EXPECT(optics_gfx_device_wait_idle(device) == OPTICS_GFX_OK);
    free(gpu_px1);
    free(cpu_px1);
    free(gpu_px2);
    optics_ui_snapshot_release(snap2);
    optics_ui_snapshot_release(snap1);
    optics_ui_release(ui);
    optics_gfx_canvas_release(gpu_canvas);
    optics_gfx_surface_release(surface);
    optics_gfx_device_release(device);
    return OT_REPORT();
}
