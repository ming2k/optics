/*
 * Cross-platform rendering consistency: one fixed canvas scene rendered
 * by the GPU backend (offscreen surface, ADR-0013) and by the software
 * CPU backend (ADR-0019), then compared pixel-by-pixel.
 *
 * Compare the GPU path against the CPU reference at native resolution.
 * Allow small differences in edge coverage and output quantization.
 *   - probe points (flat interiors, gradient stops) must match closely;
 *   - the mean absolute channel difference over the frame stays small;
 *   - only a small fraction of pixels may show large (edge) deviation.
 */
#include "../../src/canvas/internal.h"
#include "gfx_test.h"
#include "optics_test.h"
#include <optics/gfx.h>
#include <optics/gfx/canvas_cpu.h>

#include <stdlib.h>
#include <string.h>

#define W 128u
#define H 128u
#define BYTES (W * H * 4u)

/* Tolerances (8-bit channel units). */
#define PROBE_TOL 4        /* interior probes: |gpu - cpu| per channel  */
#define MEAN_TOL 2.5       /* mean |diff| over the whole frame          */
#define EDGE_TOL 12        /* per-pixel "edge deviation" threshold      */
#define EDGE_FRAC_MAX 0.03 /* allowed fraction of edge-deviating pixels */

/* One quadtree-free coverage atlas: four 1x1 cells so each glyph quad samples a
 * single texel with NEAREST filtering. That makes the coverage a constant over
 * the whole quad, which is what lets the probes below use the tight tolerance —
 * an edge inside a quad would compare two different antialiasing models. */
#define GLYPH_ATLAS_W 4u
#define GLYPH_ATLAS_H 4u
static const uint8_t glyph_atlas_r8[GLYPH_ATLAS_W * GLYPH_ATLAS_H] = {
    255, 128, 64, 32, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
};

static void draw_glyph_parity(optics_gfx_canvas *canvas, optics_gfx_image *atlas,
                              optics_gfx_sampler *sampler) {
    optics_gfx_glyph_quad quads[3] = {
        {.sx = 16,
         .sy = 104,
         .sw = 14,
         .sh = 14,
         .ax = 0,
         .ay = 0,
         .aw = 1,
         .ah = 1,
         .color = optics_gfx_color_rgba(255, 60, 60, 255)},
        {.sx = 34,
         .sy = 104,
         .sw = 14,
         .sh = 14,
         .ax = 1,
         .ay = 0,
         .aw = 1,
         .ah = 1,
         .color = optics_gfx_color_rgba(255, 255, 255, 255)},
        {.sx = 52,
         .sy = 104,
         .sw = 14,
         .sh = 14,
         .ax = 2,
         .ay = 0,
         .aw = 1,
         .ah = 1,
         .color = optics_gfx_color_rgba(80, 200, 255, 255)},
    };
    optics_gfx_glyph_run_desc run = OPTICS_GFX_GLYPH_RUN_DESC_INIT;
    run.atlas = atlas; /* ignored by the CPU backend, which samples below */
    run.host_coverage = glyph_atlas_r8;
    run.host_atlas_w = GLYPH_ATLAS_W;
    run.host_atlas_h = GLYPH_ATLAS_H;
    run.sampler = sampler;
    run.quads = quads;
    run.quad_count = 3;
    optics_gfx_canvas_draw_glyph_run(canvas, &run);
}

static void draw_scene(optics_gfx_canvas *canvas, optics_gfx_arena *arena, optics_gfx_image *atlas,
                       optics_gfx_sampler *sampler) {
    /* Linear gradient over the top half. */
    optics_gfx_gradient_stop stops[3] = {
        {0.0f, optics_gfx_color_rgba(230, 30, 60, 255)},
        {0.5f, optics_gfx_color_rgba(30, 200, 90, 255)},
        {1.0f, optics_gfx_color_rgba(40, 60, 220, 255)},
    };
    optics_gfx_brush grad = optics_gfx_brush_linear_gradient(
        (optics_gfx_point){0, 0}, (optics_gfx_point){(float)W, 0}, stops, 3);
    optics_gfx_canvas_fill_rect(canvas, (optics_gfx_rect){0, 0, (float)W, (float)H / 2}, &grad);

    /* Radial gradient disc bottom-left. */
    optics_gfx_brush radial =
        optics_gfx_brush_radial_gradient((optics_gfx_point){32, 96}, 24.0f, stops, 2);
    optics_gfx_canvas_fill_rect(canvas, (optics_gfx_rect){8, 72, 48, 48}, &radial);

    /* Solid rounded rect (SDF path) bottom-right. */
    optics_gfx_canvas_fill_rrect(canvas, (optics_gfx_rect){72, 72, 48, 40},
                                 optics_gfx_corner_radii_uniform(10.0f), 0.0f,
                                 optics_gfx_color_rgba(240, 220, 40, 255));

    /* Stroked rounded rect overlapping both. */
    optics_gfx_canvas_stroke_rrect(canvas, (optics_gfx_rect){40, 64, 48, 48},
                                   optics_gfx_corner_radii_uniform(8.0f), 0.0f,
                                   optics_gfx_color_rgba(255, 255, 255, 255), 3.0f);

    /* Checkerboard strip of solid rects (vertex-colour batching path). */
    for (uint32_t i = 0; i < 16; ++i) {
        optics_gfx_color c = (i & 1u) ? optics_gfx_color_rgba(20, 20, 30, 255)
                                      : optics_gfx_color_rgba(200, 200, 210, 255);
        optics_gfx_canvas_fill_rect_color(canvas, (optics_gfx_rect){(float)(i * 8), 52, 8, 8}, c);
    }

    /* Even-odd donut (tessellator + hole bridging). */
    optics_gfx_path *p = nullptr;
    if (optics_gfx_path_create(&p, arena) == OPTICS_GFX_OK) {
        optics_gfx_path_add_circle(p, 104, 24, 14.0f);
        optics_gfx_path_add_circle(p, 104, 24, 6.0f);
        optics_gfx_brush paint = optics_gfx_brush_solid(optics_gfx_color_rgba(120, 220, 255, 255));
        optics_gfx_fill_rule paint_rule = OPTICS_GFX_FILL_EVEN_ODD;
        optics_gfx_canvas_fill_path(canvas, p, paint_rule, &paint);
    }

    /* Rotated analytic shapes (ADR-0118): the SDF pipeline evaluates its field
     * in shape space, so a rotated rounded rect / squircle must match the CPU
     * oracle's evaluation of the same field rather than being drawn
     * axis-aligned. Placed low-left, away from the probe points, and compared
     * through the scene-wide statistics. */
    optics_gfx_canvas_save(canvas);
    optics_gfx_canvas_translate(canvas,
                                &(optics_gfx_canvas_translate_opts){.x = 28.0f, .y = 104.0f});
    optics_gfx_canvas_rotate(canvas, 0.5235988f); /* 30 degrees */
    optics_gfx_canvas_translate(canvas,
                                &(optics_gfx_canvas_translate_opts){.x = -28.0f, .y = -104.0f});
    optics_gfx_canvas_fill_rrect(canvas, (optics_gfx_rect){12, 88, 32, 32},
                                 optics_gfx_corner_radii_uniform(9.0f), 0.0f,
                                 optics_gfx_color_rgba(250, 160, 60, 255));
    optics_gfx_geometry sq = optics_gfx_geom_rrect((optics_gfx_rect){48, 92, 30, 26},
                                                   optics_gfx_corner_radii_uniform(11.0f), 0.85f);
    optics_gfx_brush sq_brush = optics_gfx_brush_solid(optics_gfx_color_rgba(90, 240, 160, 255));
    optics_gfx_canvas_draw_geometry(
        canvas, &(optics_gfx_canvas_draw_geometry_opts){.geom = &sq, .brush = &sq_brush});
    optics_gfx_canvas_restore(canvas);

    /* Per-corner analytic SDF shapes (ADR-0175): bezel-flush quarter-squircle
     * [0, 0, 22, 0] at the top-left corner and bottom-edge tab [6, 6, 0, 0]. */
    optics_gfx_geometry corner_q =
        optics_gfx_geom_rrect((optics_gfx_rect){0.0f, 0.0f, 22.0f, 22.0f},
                              optics_gfx_corner_radii_all(0.0f, 0.0f, 22.0f, 0.0f), 0.6f);
    optics_gfx_brush corner_brush =
        optics_gfx_brush_solid(optics_gfx_color_rgba(255, 255, 255, 255));
    optics_gfx_canvas_draw_geometry(
        canvas, &(optics_gfx_canvas_draw_geometry_opts){.geom = &corner_q, .brush = &corner_brush});

    optics_gfx_geometry edge_tab =
        optics_gfx_geom_rrect((optics_gfx_rect){44.0f, 122.0f, 40.0f, 6.0f},
                              optics_gfx_corner_radii_all(6.0f, 6.0f, 0.0f, 0.0f), 0.6f);
    optics_gfx_brush tab_brush = optics_gfx_brush_solid(optics_gfx_color_rgba(80, 180, 255, 255));
    optics_gfx_canvas_draw_geometry(
        canvas, &(optics_gfx_canvas_draw_geometry_opts){.geom = &edge_tab, .brush = &tab_brush});

    /* Glyph pipeline: three uniform-coverage cells, so the probe tolerance can
     * be tight over the whole quad (see the atlas comment above). */
    draw_glyph_parity(canvas, atlas, sampler);

    optics_gfx_canvas_draw_rrect_shadow(
        canvas, &(optics_gfx_rrect_shadow_opts){.rect = {79.75f, 78.0f, 18.5f, 20.0f},
                                                .radii = {2.0f, 4.0f, 3.0f, 5.0f},
                                                .curvature = 0.6f,
                                                .offset_x = 5.0f,
                                                .offset_y = 4.0f,
                                                .blur = 12.0f,
                                                .spread = 3.0f,
                                                .color = 0xffffffff});
}

typedef struct parity_probe {
    uint32_t x, y;
    const char *name;
} parity_probe;

/* Premultiplied sRGB with exact straight channels (255, 170, 85). */
static const uint8_t image_texel[4] = {30, 20, 10, 30};

/* Each pipeline draws into its own region and names one interior pixel.
 * Keep this switch exhaustive so a new canvas_pipe_id needs a probe (ADR-0197).
 * Low alpha exposes straight vs premultiplied input errors (ADR-0211). */
static parity_probe draw_probe(canvas_pipe_id id, optics_gfx_canvas *canvas,
                               optics_gfx_arena *arena, optics_gfx_image *atlas,
                               optics_gfx_sampler *sampler, optics_gfx_image *image) {
    switch (id) {
    case CANVAS_PIPE_SOLID:
        optics_gfx_canvas_fill_rect_color(canvas, (optics_gfx_rect){4, 4, 36, 52},
                                          optics_gfx_color_rgba(255, 90, 40, 24));
        return (parity_probe){22, 30, "solid"};
    case CANVAS_PIPE_GRADIENT: {
        optics_gfx_gradient_stop stops[2] = {
            {0.0f, optics_gfx_color_rgba(120, 132, 162, 12)},
            {1.0f, optics_gfx_color_rgba(240, 180, 60, 48)},
        };
        optics_gfx_brush brush = optics_gfx_brush_linear_gradient(
            (optics_gfx_point){44, 4}, (optics_gfx_point){84, 4}, stops, 2);
        optics_gfx_canvas_fill_rect(canvas, (optics_gfx_rect){44, 4, 40, 52}, &brush);
        return (parity_probe){64, 30, "gradient"};
    }
    case CANVAS_PIPE_IMAGE: {
        /* The CPU cannot sample GPU textures. A 1x1 image has the same
         * reference color everywhere, including this interior pixel. */
        const optics_gfx_rect dst = {4, 58, 56, 8};
        if (image)
            optics_gfx_canvas_draw_image_sampled(canvas, image, sampler, dst, nullptr);
        else
            optics_gfx_canvas_fill_rect_color(canvas, dst, optics_gfx_color_rgba(255, 170, 85, 30));
        return (parity_probe){32, 62, "image"};
    }
    case CANVAS_PIPE_GLYPH: {
        optics_gfx_glyph_quad quad = {.sx = 68,
                                      .sy = 68,
                                      .sw = 52,
                                      .sh = 52,
                                      .aw = 1,
                                      .ah = 1,
                                      .color = optics_gfx_color_rgba(120, 200, 255, 32)};
        optics_gfx_glyph_run_desc run = OPTICS_GFX_GLYPH_RUN_DESC_INIT;
        run.atlas = atlas;
        run.host_coverage = glyph_atlas_r8;
        run.host_atlas_w = GLYPH_ATLAS_W;
        run.host_atlas_h = GLYPH_ATLAS_H;
        run.sampler = sampler;
        run.quads = &quad;
        run.quad_count = 1;
        optics_gfx_canvas_draw_glyph_run(canvas, &run);
        return (parity_probe){94, 94, "glyph"};
    }
    case CANVAS_PIPE_SDF:
        optics_gfx_canvas_fill_rrect(canvas, (optics_gfx_rect){88, 4, 36, 52},
                                     optics_gfx_corner_radii_uniform(8.0f), 0.0f,
                                     optics_gfx_color_rgba(120, 132, 162, 16));
        return (parity_probe){106, 30, "sdf"};
    case CANVAS_PIPE_VECTOR: {
        optics_gfx_path *path = nullptr;
        OT_REQUIRE(optics_gfx_path_create(&path, arena) == OPTICS_GFX_OK);
        optics_gfx_path_add_rect(path, (optics_gfx_rect){4, 68, 56, 52});
        optics_gfx_brush brush = optics_gfx_brush_solid(optics_gfx_color_rgba(90, 220, 180, 32));
        optics_gfx_canvas_fill_path(canvas, path, OPTICS_GFX_FILL_NON_ZERO, &brush);
        return (parity_probe){32, 94, "vector"};
    }
    case CANVAS_PIPE_OUTPUT:
        /* The output transform runs at pass end. Half-white in linear
         * light should read back near 188 in sRGB, including on the CPU. */
        optics_gfx_canvas_fill_rect_color(canvas, (optics_gfx_rect){68, 58, 52, 8},
                                          optics_gfx_color_rgba(255, 255, 255, 128));
        return (parity_probe){94, 62, "output"};
    case CANVAS_PIPE_COUNT:
        break;
    }
    return (parity_probe){};
}

static const uint8_t *px_at(const uint8_t *px, uint32_t x, uint32_t y) {
    return px + (y * W + x) * 4u;
}

int main(void) {
    /* ---- CPU oracle ---- */
    optics_gfx_canvas *cpu = nullptr;
    const optics_gfx_canvas_desc cpu_desc = {.type = OPTICS_GFX_TYPE_CANVAS_DESC,
                                             .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                                             .scale = 1.0f,
                                             .width = W,
                                             .height = H};
    OT_REQUIRE(optics_gfx_canvas_create(&cpu_desc, &cpu) == OPTICS_GFX_OK);

    optics_gfx_arena arena;
    OT_REQUIRE(optics_gfx_arena_init(&arena, 64 * 1024, nullptr) == OPTICS_GFX_OK);

    /* Check that every draw reaches its probe even on a host without a GPU. */
    optics_gfx_color dark_bg = optics_gfx_color_rgba(9, 10, 13, 255);
    OT_REQUIRE(optics_gfx_canvas_begin(
                   cpu, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                       .clear_color = &dark_bg}) == OPTICS_GFX_OK);
    parity_probe points[CANVAS_PIPE_COUNT];
    uint8_t expected[CANVAS_PIPE_COUNT][4];
    for (canvas_pipe_id id = 0; id < CANVAS_PIPE_COUNT; ++id)
        points[id] = draw_probe(id, cpu, &arena, nullptr, nullptr, nullptr);
    OT_REQUIRE(optics_gfx_canvas_end(cpu) == OPTICS_GFX_OK);
    uint32_t cpu_w, cpu_h, cpu_stride;
    const uint8_t *cpu_px = optics_gfx_canvas_cpu_pixels(cpu, &cpu_w, &cpu_h, &cpu_stride);
    OT_REQUIRE(cpu_px && cpu_w == W && cpu_h == H);
    for (canvas_pipe_id id = 0; id < CANVAS_PIPE_COUNT; ++id) {
        parity_probe p = points[id];
        OT_REQUIRE(p.name && p.name[0] && p.x < W && p.y < H);
        for (canvas_pipe_id prior = 0; prior < id; ++prior)
            OT_REQUIRE(p.x != points[prior].x || p.y != points[prior].y);
        const uint8_t *ref = cpu_px + p.y * cpu_stride + p.x * 4;
        OT_REQUIRE(ref[0] > 9 || ref[1] > 10 || ref[2] > 13);
        memcpy(expected[id], ref, 4);
    }
    for (int ch = 0; ch < 3; ++ch)
        OT_REQUIRE(abs(expected[CANVAS_PIPE_OUTPUT][ch] - 188) <= 2);

    optics_gfx_arena_reset(&arena);
    optics_gfx_color clear = optics_gfx_color_rgba(12, 12, 16, 255);
    OT_REQUIRE(optics_gfx_canvas_begin(
                   cpu, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                       .clear_color = &clear}) == OPTICS_GFX_OK);
    draw_scene(cpu, &arena, nullptr, nullptr);
    OT_REQUIRE(optics_gfx_canvas_end(cpu) == OPTICS_GFX_OK);

    cpu_px = optics_gfx_canvas_cpu_pixels(cpu, &cpu_w, &cpu_h, &cpu_stride);
    OT_REQUIRE(cpu_px && cpu_w == W && cpu_h == H);

    /* ---- GPU ---- */
    optics_gfx_device *d = optics_gfx_test_make_headless_device();
    if (!d) {
        optics_gfx_canvas_release(cpu);
        optics_gfx_arena_deinit(&arena);
        OT_SKIP("no native GPU");
    }

    optics_gfx_surface *s = nullptr;
    {
        optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
        sd.width = W;
        sd.height = H;
        OT_REQUIRE(optics_gfx_surface_create(d, &sd, &s) == OPTICS_GFX_OK);
    }
    optics_gfx_canvas *gpu = nullptr;
    {
        optics_gfx_canvas_desc cd = OPTICS_GFX_CANVAS_DESC_INIT;
        cd.surface = s;
        OT_REQUIRE(optics_gfx_canvas_create(&cd, &gpu) == OPTICS_GFX_OK);
    }

    /* The glyph pipeline's GPU half needs a real atlas image and an explicit
     * NEAREST sampler (the CPU oracle samples nearest by contract, so a linear
     * sampler would compare two different filters rather than two backends). */
    optics_gfx_image *atlas = nullptr;
    optics_gfx_sampler *atlas_sampler = nullptr;
    {
        optics_gfx_image_desc idesc = OPTICS_GFX_IMAGE_DESC_INIT;
        idesc.width = GLYPH_ATLAS_W;
        idesc.height = GLYPH_ATLAS_H;
        idesc.format = OPTICS_GFX_FORMAT_R8_UNORM;
        idesc.initial_data = glyph_atlas_r8;
        OT_REQUIRE(optics_gfx_image_create(d, &idesc, &atlas) == OPTICS_GFX_OK);

        optics_gfx_sampler_desc sdesc = OPTICS_GFX_SAMPLER_DESC_INIT;
        sdesc.min_filter = OPTICS_GFX_FILTER_NEAREST;
        sdesc.mag_filter = OPTICS_GFX_FILTER_NEAREST;
        sdesc.address_u = OPTICS_GFX_ADDRESS_CLAMP_TO_EDGE;
        sdesc.address_v = OPTICS_GFX_ADDRESS_CLAMP_TO_EDGE;
        OT_REQUIRE(optics_gfx_sampler_create(d, &sdesc, &atlas_sampler) == OPTICS_GFX_OK);
    }

    optics_gfx_arena_reset(&arena);
    static uint8_t gpu_px[BYTES];
    {
        optics_gfx_frame *frame = nullptr;
        OT_REQUIRE(optics_gfx_surface_begin_frame(s, nullptr, &frame) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_canvas_begin(gpu, &(optics_gfx_canvas_pass_desc){
                                                    .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                    .frame = frame,
                                                    .clear_color = &clear}) == OPTICS_GFX_OK);
        draw_scene(gpu, &arena, atlas, atlas_sampler);
        OT_REQUIRE(optics_gfx_canvas_end(gpu) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_surface_read_pixels(s, gpu_px, BYTES) == OPTICS_GFX_OK);
    }

    /* ---- Interior probes (CPU value is the reference) ---- */
    static const struct {
        uint32_t x, y;
    } probes[] = {
        {4, 32},    /* gradient near left stop   */
        {64, 32},   /* gradient mid-stop         */
        {124, 32},  /* gradient near right stop  */
        {96, 92},   /* solid rrect interior      */
        {10, 54},   /* checker dark cell         */
        {18, 54},   /* checker light cell        */
        {104, 24},  /* donut hole (clear colour) */
        {104, 12},  /* donut ring top            */
        {120, 120}, /* clear corner              */
        {22, 110},  /* glyph cell 0 (255 cov)    */
        {40, 110},  /* glyph cell 1 (128 cov)    */
        {58, 110},  /* glyph cell 2 (64 cov)     */
    };
    for (size_t i = 0; i < sizeof(probes) / sizeof(probes[0]); ++i) {
        const uint8_t *ref = cpu_px + probes[i].y * cpu_stride + probes[i].x * 4;
        const uint8_t *got = px_at(gpu_px, probes[i].x, probes[i].y);
        for (int ch = 0; ch < 4; ++ch) {
            int diff = abs((int)got[ch] - (int)ref[ch]);
            OT_EXPECT(diff <= PROBE_TOL);
            if (diff > PROBE_TOL)
                fprintf(stderr, "  probe (%u,%u) ch%d: gpu=%u cpu=%u\n", probes[i].x, probes[i].y,
                        ch, got[ch], ref[ch]);
        }
    }

    /* ---- Global statistics: bound the AA-edge deviation ---- */
    double sum = 0.0;
    uint32_t edge_pixels = 0;
    for (uint32_t y = 0; y < H; ++y) {
        for (uint32_t x = 0; x < W; ++x) {
            const uint8_t *ref = cpu_px + y * cpu_stride + x * 4;
            const uint8_t *got = px_at(gpu_px, x, y);
            uint32_t max_ch = 0;
            for (int ch = 0; ch < 4; ++ch) {
                uint32_t dch = (uint32_t)abs((int)got[ch] - (int)ref[ch]);
                sum += (double)dch;
                if (dch > max_ch)
                    max_ch = dch;
            }
            if (max_ch > EDGE_TOL)
                edge_pixels++;
        }
    }
    double mean = sum / (double)(W * H * 4u);
    double edge_frac = (double)edge_pixels / (double)(W * H);
    OT_EXPECT(mean <= MEAN_TOL);
    OT_EXPECT(edge_frac <= EDGE_FRAC_MAX);
    if (mean > MEAN_TOL || edge_frac > EDGE_FRAC_MAX)
        fprintf(stderr, "  mean|diff|=%.4f edge_frac=%.4f (edges=%u)\n", mean, edge_frac,
                edge_pixels);

    /* Compare the same probes on the native backend. */
    {
        optics_gfx_image_desc desc = OPTICS_GFX_IMAGE_DESC_INIT;
        desc.width = desc.height = 1;
        desc.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
        desc.initial_data = image_texel;
        optics_gfx_image *image = nullptr;
        OT_REQUIRE(optics_gfx_image_create(d, &desc, &image) == OPTICS_GFX_OK);
        OT_REQUIRE(image != nullptr);
        optics_gfx_arena_reset(&arena);
        optics_gfx_frame *frame = nullptr;
        OT_REQUIRE(optics_gfx_surface_begin_frame(s, nullptr, &frame) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_canvas_begin(gpu, &(optics_gfx_canvas_pass_desc){
                                                    .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                    .frame = frame,
                                                    .clear_color = &dark_bg}) == OPTICS_GFX_OK);
        for (canvas_pipe_id id = 0; id < CANVAS_PIPE_COUNT; ++id)
            draw_probe(id, gpu, &arena, atlas, atlas_sampler, image);
        OT_REQUIRE(optics_gfx_canvas_end(gpu) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_surface_read_pixels(s, gpu_px, BYTES) == OPTICS_GFX_OK);

        for (canvas_pipe_id id = 0; id < CANVAS_PIPE_COUNT; ++id) {
            parity_probe p = points[id];
            const uint8_t *got = px_at(gpu_px, p.x, p.y);
            OT_EXPECT(got[0] > 9 || got[1] > 10 || got[2] > 13);
            for (int ch = 0; ch < 4; ++ch) {
                int diff = abs(got[ch] - expected[id][ch]);
                OT_EXPECT(diff <= 2);
                if (diff > 2)
                    fprintf(stderr, "  probe %s (%u,%u) ch%d: gpu=%u cpu=%u\n", p.name, p.x, p.y,
                            ch, got[ch], expected[id][ch]);
            }
        }
        optics_gfx_image_release(image);
    }

    optics_gfx_sampler_release(atlas_sampler);
    optics_gfx_image_release(atlas);
    optics_gfx_canvas_release(gpu);
    optics_gfx_surface_release(s);
    optics_gfx_device_release(d);
    optics_gfx_canvas_release(cpu);
    optics_gfx_arena_deinit(&arena);
    return OT_REPORT();
}
