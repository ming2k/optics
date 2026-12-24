/* Public API integration fixture. Both canvases receive identical drawing calls. */
#include <optics/gfx/canvas_helpers.h>

/* Report the failing source line to Playwright without a WASI stdio dependency. */
#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr))                                                                               \
            return __LINE__;                                                                       \
    } while (false)

static optics_gfx_device *device;
static optics_gfx_surface *surface;
static optics_gfx_canvas *gpu, *cpu;
static uint32_t width, height;

static optics_gfx_result reference(uint32_t w, uint32_t h) {
    width = w;
    height = h;
    optics_gfx_canvas_release(cpu);
    cpu = nullptr;
    optics_gfx_canvas_desc desc = OPTICS_GFX_CANVAS_DESC_INIT;
    desc.backend = OPTICS_GFX_CANVAS_BACKEND_CPU;
    desc.width = w;
    desc.height = h;
    return optics_gfx_canvas_create(&desc, &cpu);
}

[[clang::export_name("open")]] int scene_open(uint32_t token, uint32_t w, uint32_t h) {
    optics_gfx_device_desc dd = OPTICS_GFX_DEVICE_DESC_INIT;
    dd.presentation = OPTICS_GFX_NATIVE_SURFACE_WEBGPU;
    CHECK(optics_gfx_device_create(&dd, &device) == OPTICS_GFX_OK);
    CHECK(optics_gfx_device_wait_idle(device) == OPTICS_GFX_ERROR_UNSUPPORTED);

    optics_gfx_buffer_desc bd = OPTICS_GFX_BUFFER_DESC_INIT;
    bd.size = 64;
    bd.usage = OPTICS_GFX_BUFFER_USAGE_STORAGE;
    optics_gfx_buffer *buffer = nullptr;
    CHECK(optics_gfx_buffer_create(device, &bd, &buffer) == OPTICS_GFX_ERROR_UNSUPPORTED);
    CHECK(!buffer);

    optics_gfx_surface_native_desc native = OPTICS_GFX_SURFACE_NATIVE_DESC_INIT;
    native.kind = OPTICS_GFX_NATIVE_SURFACE_WEBGPU;
    native.handle_a = (void *)(uintptr_t)token;
    optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
    sd.next = &native;
    sd.width = w;
    sd.height = h;
    sd.vsync = false;
    CHECK(optics_gfx_surface_create(device, &sd, &surface) == OPTICS_GFX_ERROR_UNSUPPORTED);
    sd.vsync = true;
    optics_gfx_surface_readback_desc capture = OPTICS_GFX_SURFACE_READBACK_DESC_INIT;
    capture.require_readback = true;
    native.next = &capture;
    CHECK(optics_gfx_surface_create(device, &sd, &surface) == OPTICS_GFX_ERROR_UNSUPPORTED);
    CHECK(!surface);
    native.next = nullptr;
    CHECK(optics_gfx_surface_create(device, &sd, &surface) == OPTICS_GFX_OK);
    optics_gfx_surface *duplicate = nullptr;
    CHECK(optics_gfx_surface_create(device, &sd, &duplicate) == OPTICS_GFX_ERROR_BUSY);
    CHECK(!duplicate);
    CHECK(optics_gfx_surface_prepare_readback(surface) == OPTICS_GFX_ERROR_UNSUPPORTED);

    optics_gfx_readback *snapshot = nullptr;
    uint8_t pixel[4] = {};
    bool ready = true;
    CHECK(optics_gfx_surface_read_pixels_ready(surface, &ready) == OPTICS_GFX_ERROR_UNSUPPORTED);
    CHECK(!ready);
    CHECK(optics_gfx_surface_read_pixels(surface, pixel, sizeof pixel) ==
          OPTICS_GFX_ERROR_UNSUPPORTED);
    CHECK(optics_gfx_surface_take_readback(surface, &snapshot) == OPTICS_GFX_ERROR_UNSUPPORTED);
    CHECK(!snapshot);

    optics_gfx_canvas_desc cd = OPTICS_GFX_CANVAS_DESC_INIT;
    cd.surface = surface;
    cd.backend = OPTICS_GFX_CANVAS_BACKEND_GPU;
    CHECK(optics_gfx_canvas_create(&cd, &gpu) == OPTICS_GFX_OK);
    CHECK(reference(w, h) == OPTICS_GFX_OK);
    return 0;
}

[[clang::export_name("resize")]] int scene_resize(uint32_t w, uint32_t h) {
    CHECK(optics_gfx_surface_resize(surface, w, h) == OPTICS_GFX_OK);
    CHECK(reference(w, h) == OPTICS_GFX_OK);
    return 0;
}

[[clang::export_name("is_rgba")]] bool scene_is_rgba(void) {
    optics_gfx_surface_info info = {};
    optics_gfx_surface_get_info(surface, &info);
    return info.format == OPTICS_GFX_FORMAT_RGBA8_UNORM;
}

/* Opposite corners span the entire surface but leave a hole. A second
 * load pass in the same frame must preserve both the clear and the hole. */
[[clang::export_name("passes")]] int scene_passes(bool partial) {
    optics_gfx_frame *frame = nullptr;
    CHECK(optics_gfx_surface_begin_frame(surface, nullptr, &frame) == OPTICS_GFX_OK);
    const optics_gfx_color clear = 0x80ff0000;
    const optics_gfx_rect damage[] = {{0, 0, 1, 1}, {width - 1, height - 1, 1, 1}};
    optics_gfx_canvas_pass_desc pass = OPTICS_GFX_CANVAS_PASS_DESC_INIT;
    pass.frame = frame;
    pass.clear_color = &clear;
    if (partial)
        pass.damage = (optics_gfx_damage){.rects = damage, .count = 2};
    CHECK(optics_gfx_canvas_begin(gpu, &pass) == OPTICS_GFX_OK);
    CHECK(optics_gfx_canvas_end(gpu) == OPTICS_GFX_OK);
    /* The host rejects this sparse submit once. Appending a clipped draw
     * to the same tile exercises recovery of the previous tail link. */
    if (partial)
        CHECK(optics_gfx_frame_submit(frame) == OPTICS_GFX_ERROR_OUT_OF_RANGE);
    pass.clear_color = nullptr;
    pass.damage = (optics_gfx_damage){};
    CHECK(optics_gfx_canvas_begin(gpu, &pass) == OPTICS_GFX_OK);
    const optics_gfx_rect patch = {1, 1, 2, 2};
    optics_gfx_canvas_fill_rect_color(gpu, patch, 0xff00ff00);
    /* The fractional-radius disc covers all four pixel centers, including
     * both samples on the former shared triangle edge, exactly once. */
    optics_gfx_canvas_clip_rect(gpu, patch);
    optics_gfx_canvas_fill_circle(gpu, 2, 2, 4.1f, 0x80ffffff);
    CHECK(optics_gfx_canvas_end(gpu) == OPTICS_GFX_OK);
    CHECK(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
    CHECK(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
    return 0;
}

static void draw(optics_gfx_canvas *c) {
    optics_gfx_canvas_fill_rect_color(c, (optics_gfx_rect){2, 2, 18, 13}, 0xfff11121);
    optics_gfx_canvas_save(c);
    optics_gfx_canvas_clip_rect(c, (optics_gfx_rect){9, 6, 12, 10});
    optics_gfx_canvas_fill_rect_color(c, (optics_gfx_rect){5, 3, 18, 15}, 0x80ffffff);
    optics_gfx_canvas_restore(c);

    optics_gfx_canvas_fill_rrect(c, (optics_gfx_rect){25, 2, 19, 15},
                                 optics_gfx_corner_radii_uniform(6), 0, 0xff3cdc82);

    const optics_gfx_gradient_stop stops[] = {{0, 0xff000000}, {1, 0xffffffff}};
    const optics_gfx_brush gradient = optics_gfx_brush_linear_gradient(
        (optics_gfx_point){2, 21}, (optics_gfx_point){44, 21}, stops, 2);
    optics_gfx_canvas_fill_rect(c, (optics_gfx_rect){2, 21, 42, 15}, &gradient);

    optics_gfx_canvas_save_layer(c, &(optics_gfx_canvas_save_layer_opts){.opacity = 0.5f});
    optics_gfx_canvas_fill_circle(c, 55, 26, 8.25f, 0xffff9933);
    optics_gfx_canvas_restore(c);

    /* PLUS accumulates alpha above one before conversion to RGBA8. */
    const optics_gfx_rect patch = {48, 2, 12, 10};
    optics_gfx_canvas_fill_rect_color(c, patch, 0xff000000);
    optics_gfx_brush plus = optics_gfx_brush_solid(0xff400000);
    plus.blend = OPTICS_GFX_BLEND_PLUS;
    optics_gfx_canvas_fill_rect(c, patch, &plus);

    /* Include the last partial tile and the last row of the padded buffer. */
    optics_gfx_canvas_fill_rect_color(c, (optics_gfx_rect){width - 2, height - 2, 2, 2},
                                      0xffffcf55);
}

static optics_gfx_result render(optics_gfx_canvas *c, optics_gfx_frame *frame, bool partial) {
    const optics_gfx_color clear = 0xff0307d3;
    const optics_gfx_rect damage[] = {{0, 0, 4, 4}, {58, 29, 5, 7}};
    optics_gfx_canvas_pass_desc pass = OPTICS_GFX_CANVAS_PASS_DESC_INIT;
    pass.frame = frame;
    if (partial)
        pass.damage = (optics_gfx_damage){.rects = damage, .count = 2};
    else
        pass.clear_color = &clear;

    const optics_gfx_result result = optics_gfx_canvas_begin(c, &pass);
    if (result != OPTICS_GFX_OK)
        return result;
    if (partial)
        optics_gfx_canvas_fill_rect_color(c, (optics_gfx_rect){0, 0, width, height}, 0xff40e8dd);
    else
        draw(c);
    return optics_gfx_canvas_end(c);
}

[[clang::export_name("paint")]] int scene_paint(bool partial, bool lost) {
    optics_gfx_frame *frame = nullptr;
    CHECK(optics_gfx_surface_begin_frame(surface, nullptr, &frame) == OPTICS_GFX_OK);
    CHECK(optics_gfx_frame_request_readback(frame) == OPTICS_GFX_ERROR_UNSUPPORTED);
    CHECK(render(gpu, frame, partial) == OPTICS_GFX_OK);
    const optics_gfx_result result = optics_gfx_frame_submit(frame);
    if (lost) {
        optics_gfx_frame_abandon(frame);
        CHECK(result == OPTICS_GFX_ERROR_DEVICE_LOST);
        return 0;
    }
    CHECK(result == OPTICS_GFX_OK);
    CHECK(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
    CHECK(optics_gfx_canvas_read_pixels(gpu, nullptr, nullptr, nullptr) == nullptr);
    CHECK(render(cpu, nullptr, partial) == OPTICS_GFX_OK);
    return 0;
}

[[clang::export_name("reference")]] const uint8_t *scene_pixels(void) {
    return optics_gfx_canvas_read_pixels(cpu, nullptr, nullptr, nullptr);
}

[[clang::export_name("close")]] void scene_close(void) {
    optics_gfx_canvas_release(cpu);
    optics_gfx_canvas_release(gpu);
    optics_gfx_surface_release(surface);
    optics_gfx_device_release(device);
    cpu = gpu = nullptr;
    surface = nullptr;
    device = nullptr;
}
