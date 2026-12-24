/* Equal-area scissor replay. The clear-only control retains the same linear
 * intermediate and output encoding as the cached image workload. */
#include "bench_helpers.h"
#include <optics/gfx/canvas.h>
#include <string.h>

#define WIDTH 1920u
#define HEIGHT 1080u
#define WARMUP 12u
#define SAMPLES 80u

typedef struct layout {
    const char *name;
    uint32_t side;
    uint32_t stride_x;
    uint32_t stride_y;
} layout;

static void check(optics_gfx_result status) {
    if (status != OPTICS_GFX_OK) {
        fprintf(stderr, "bench_damage: gfx error %d\n", (int)status);
        exit(EXIT_FAILURE);
    }
}

static void measure(optics_gfx_surface *surface, optics_gfx_canvas *canvas, optics_gfx_image *image,
                    layout shape) {
    /* Every case covers 512 x 512 pixels. Far and many share the same
     * 1856 x 992 bounding box, near and far have the same patch count. */
    optics_gfx_rect regions[16];
    const uint32_t patches = shape.side * shape.side;
    const float size = 512.0f / (float)shape.side;
    for (uint32_t i = 0; i < patches; i++)
        regions[i] = (optics_gfx_rect){(float)((i % shape.side) * shape.stride_x),
                                       (float)((i / shape.side) * shape.stride_y), size, size};

    const optics_gfx_color clear = optics_gfx_color_rgba(32, 64, 128, 255);
    double record_ns = 0, gpu_ms = 0;
    uint32_t samples = 0;
    /* One frame in flight. Collect the last sample on an extra acquisition. */
    for (uint32_t i = 0; i <= WARMUP + SAMPLES; i++) {
        optics_gfx_frame_begin_desc begin = OPTICS_GFX_FRAME_BEGIN_DESC_INIT;
        begin.damage_full = false;
        begin.damage = (optics_gfx_damage){.rects = regions, .count = patches};
        optics_gfx_frame *frame = nullptr;
        check(optics_gfx_surface_begin_frame(surface, &begin, &frame));
        if (i > WARMUP) {
            uint32_t count = 1;
            optics_gfx_timestamp_result result = {};
            check(optics_gfx_frame_collect_timestamps(
                frame, &(optics_gfx_frame_collect_timestamps_opts){.out = &result,
                                                                   .inout_count = &count}));
            if (count == 1) {
                gpu_ms += result.ms;
                samples++;
            }
        }
        optics_gfx_rect repair[OPTICS_GFX_DAMAGE_CAPACITY];
        uint32_t count = 0;
        bool full = false;
        check(optics_gfx_frame_repaint_scope(
            frame, &(optics_gfx_frame_repaint_scope_opts){.out_rects = repair,
                                                          .capacity = OPTICS_GFX_DAMAGE_CAPACITY,
                                                          .out_count = &count,
                                                          .out_full = &full}));
        if (i >= WARMUP && (full || count != patches)) {
            fprintf(stderr, "bench_damage: unexpected steady-state repair\n");
            exit(EXIT_FAILURE);
        }
        optics_gfx_frame_timestamp_begin(frame, "canvas");
        const double start = bench_clock_ns();
        check(optics_gfx_canvas_begin(
            canvas, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                   .frame = frame,
                                                   .clear_color = &clear,
                                                   .damage = {.rects = repair, .count = count}}));
        if (image)
            optics_gfx_canvas_draw_image(canvas, image, (optics_gfx_rect){0, 0, WIDTH, HEIGHT},
                                         nullptr);
        check(optics_gfx_canvas_end(canvas));
        if (i >= WARMUP && i < WARMUP + SAMPLES)
            record_ns += bench_clock_ns() - start;
        optics_gfx_frame_timestamp_end(frame);
        check(optics_gfx_frame_submit(frame));
        check(optics_gfx_frame_present(frame));
    }
    printf("layout=%s rects=%u image_draws=%u record_us=%.3f gpu_samples=%u ", shape.name, patches,
           image ? 1u : 0u, record_ns / (SAMPLES * 1000.0), samples);
    if (samples)
        printf("gpu_ms=%.4f\n", gpu_ms / samples);
    else
        puts("gpu_ms=unavailable");
}

int main(int argc, char **argv) {
    const bool reverse = argc == 2 && strcmp(argv[1], "--reverse") == 0;
    if (argc > 1 && !reverse)
        return EXIT_FAILURE;
    optics_gfx_device *device = bench_headless_device();
    if (!device)
        return 77;
    optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
    sd.width = WIDTH;
    sd.height = HEIGHT;
    optics_gfx_surface *surface = nullptr;
    check(optics_gfx_surface_create(device, &sd, &surface));
    optics_gfx_canvas *canvas = nullptr;
    check(optics_gfx_canvas_create(
        &(optics_gfx_canvas_desc){.type = OPTICS_GFX_TYPE_CANVAS_DESC, .surface = surface},
        &canvas));
    static uint8_t pixels[WIDTH * HEIGHT * 4];
    memset(pixels, 255, sizeof pixels);
    optics_gfx_image *image = nullptr;
    check(optics_gfx_image_create(device,
                                  &(optics_gfx_image_desc){.type = OPTICS_GFX_TYPE_IMAGE_DESC,
                                                           .width = WIDTH,
                                                           .height = HEIGHT,
                                                           .format = OPTICS_GFX_FORMAT_RGBA8_UNORM,
                                                           .initial_data = pixels},
                                  &image));
    const layout cases[] = {
        {"one", 1, 0, 0}, {"near", 2, 288, 288}, {"far", 2, 1600, 736}, {"many", 4, 576, 288}};
    const size_t count = sizeof cases / sizeof cases[0];
    for (size_t i = 0; i < count; i++) {
        const layout shape = cases[reverse ? count - i - 1 : i];
        measure(surface, canvas, reverse ? image : nullptr, shape);
        measure(surface, canvas, reverse ? nullptr : image, shape);
    }
    (void)optics_gfx_device_wait_idle(device);
    optics_gfx_image_release(image);
    optics_gfx_canvas_release(canvas);
    optics_gfx_surface_release(surface);
    optics_gfx_device_release(device);
    return 0;
}
