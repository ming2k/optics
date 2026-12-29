/* Public API integration fixture. Both canvases receive identical drawing calls. */
#include <optics/gfx/canvas_helpers.h>
#include <optics/gfx/indexed.h>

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

/* Submit a Y-translated triangle before the Canvas pass. The first instance
 * must win against later fragments at both greater and identical depths. */
[[clang::export_name("indexed")]] int scene_indexed(bool overlay, bool abandon, bool clear_only) {
    optics_gfx_frame *frame = nullptr;
    CHECK(optics_gfx_surface_begin_frame(surface, nullptr, &frame) == OPTICS_GFX_OK);
    optics_gfx_indexed_pipeline_desc pipeline = OPTICS_GFX_INDEXED_PIPELINE_DESC_INIT;
    optics_gfx_frame_get_target_info(frame, &pipeline.target);
    optics_gfx_indexed_pass pass = {.clear = {0.25f, 0, 0, 1}};
    CHECK(optics_gfx_indexed_pipeline_create(device, &pipeline, &pass.pipeline) == OPTICS_GFX_OK);
    optics_gfx_indexed_geometry *geometry = nullptr;
    optics_gfx_indexed_draw draws[3] = {};
    if (!clear_only) {
        const optics_gfx_color_vertex vertices[] = {
            {.position = {0, 0, 0, 1}, .color = {0, 0, 0, 1}},
            {.position = {-0.5f, -0.5f, 0, 1}, .color = {1, 1, 1, 1}},
            {.position = {0.5f, -0.5f, 0, 1}, .color = {1, 1, 1, 1}},
            {.position = {0, 0.5f, 0, 1}, .color = {1, 1, 1, 1}},
        };
        uint32_t indices[] = {3, 2, 1};
        optics_gfx_indexed_geometry_desc desc = OPTICS_GFX_INDEXED_GEOMETRY_DESC_INIT;
        desc.vertices = vertices;
        desc.vertex_count = 4;
        desc.indices = indices;
        desc.index_count = 3;
        CHECK(optics_gfx_indexed_geometry_create(device, &desc, &geometry) == OPTICS_GFX_OK);
        indices[0] = 2;
        for (int i = 0; i < 3; ++i) {
            draws[i] = (optics_gfx_indexed_draw){
                .geometry = geometry,
                .transform = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0.25f, 0.25f, 0.25f, 1},
                .tint = {0, 0, 0, 1},
            };
        }
        draws[0].tint[1] = 0.5f;
        draws[1].transform[14] = 0.75f;
        draws[1].tint[0] = 1;
        draws[2].tint[2] = 1;
        pass.draws = draws;
        pass.draw_count = 3;
    }
    CHECK(optics_gfx_frame_draw_indexed(frame, &pass) == OPTICS_GFX_OK);
    CHECK(optics_gfx_frame_draw_indexed(frame, &pass) == OPTICS_GFX_ERROR_INVALID_STATE);
    /* The recorded frame owns all command data and retains both resources. */
    draws[0] = (optics_gfx_indexed_draw){};
    optics_gfx_indexed_geometry_release(geometry);
    optics_gfx_indexed_pipeline_release(pass.pipeline);
    if (overlay) {
        optics_gfx_canvas_pass_desc hud = OPTICS_GFX_CANVAS_PASS_DESC_INIT;
        hud.frame = frame;
        CHECK(optics_gfx_canvas_begin(gpu, &hud) == OPTICS_GFX_OK);
        optics_gfx_canvas_fill_rect_color(gpu, (optics_gfx_rect){0, 0, 4, 4}, 0x800000ff);
        CHECK(optics_gfx_canvas_end(gpu) == OPTICS_GFX_OK);
    }
    if (abandon) {
        optics_gfx_frame_cancel(frame);
        return 0;
    }
    CHECK(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
    CHECK(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
    return 0;
}

/* Draw the same quad twice. Use either two texture bindings with a cutout,
 * or two adjacent instances of different regions of the same texture. */
[[clang::export_name("textured")]] int scene_textured(bool custom, bool atlas) {
    optics_gfx_frame *frame = nullptr;
    CHECK(optics_gfx_surface_begin_frame(surface, nullptr, &frame) == OPTICS_GFX_OK);
    char source[] = "@group(0) @binding(0) var image: texture_2d<f32>;"
                    "@group(0) @binding(1) var nearest: sampler;"
                    "@fragment fn shade(@location(0) color: vec4f, @location(1) uv: vec2f)"
                    " -> @location(0) vec4f {"
                    " return vec4f(textureSample(image, nearest, uv).bgr * color.rgb, 1.0);"
                    "}";
    const optics_gfx_indexed_fragment fragment = {.wgsl = source, .wgsl_bytes = sizeof source - 1};
    optics_gfx_indexed_pipeline_desc pipeline = OPTICS_GFX_INDEXED_PIPELINE_DESC_INIT;
    optics_gfx_frame_get_target_info(frame, &pipeline.target);
    if (custom) {
        pipeline.fragments = &fragment;
        pipeline.fragment_count = 1;
    }
    optics_gfx_indexed_pass pass = {.clear = {0, 0, 0, 1}};
    CHECK(optics_gfx_indexed_pipeline_create(device, &pipeline, &pass.pipeline) == OPTICS_GFX_OK);
    source[0] = '\0';

    const float lo = atlas ? 0 : -0.5f, hi = atlas ? 1 : 1.5f;
    const optics_gfx_color_vertex vertices[] = {
        {.position = {-1, 1, 0, 1}, .color = {1, 1, 1, 1}, .uv = {lo, lo}},
        {.position = {1, 1, 0, 1}, .color = {1, 1, 1, 1}, .uv = {hi, lo}},
        {.position = {1, -1, 0, 1}, .color = {1, 1, 1, 1}, .uv = {hi, hi}},
        {.position = {-1, -1, 0, 1}, .color = {1, 1, 1, 1}, .uv = {lo, hi}},
    };
    const uint32_t indices[] = {0, 1, 2, 2, 3, 0};
    optics_gfx_indexed_geometry_desc geometry = OPTICS_GFX_INDEXED_GEOMETRY_DESC_INIT;
    geometry.vertices = vertices;
    geometry.vertex_count = 4;
    geometry.indices = indices;
    geometry.index_count = 6;
    optics_gfx_indexed_draw draws[2] = {
        {.transform = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0.25f, 1},
         .tint = {0.5f, 1, 1, 1},
         .fragment_index = custom ? 1 : 0},
    };
    CHECK(optics_gfx_indexed_geometry_create(device, &geometry, &draws[0].geometry) ==
          OPTICS_GFX_OK);
    uint8_t front[] = {128, 32, 0, 255, 0, 255, 0, 127, 0, 0, 240, 128, 250, 90, 30, 255};
    const uint8_t back[] = {25, 60, 185, 255};
    optics_gfx_indexed_texture_desc texture = OPTICS_GFX_INDEXED_TEXTURE_DESC_INIT;
    texture.width = texture.height = 2;
    texture.rgba = front;
    texture.byte_count = sizeof front;
    CHECK(optics_gfx_indexed_texture_create(device, &texture, &draws[0].texture) == OPTICS_GFX_OK);
    front[0] = 0;
    if (atlas) {
        draws[0].transform[0] = 0.5f;
        draws[0].transform[12] = -0.5f;
        draws[0].uv_rect[2] = draws[0].uv_rect[3] = 0.5f;
        draws[1] = draws[0];
        draws[1].transform[12] = 0.5f;
        draws[1].uv_rect[0] = draws[1].uv_rect[1] = 0.5f;
    } else {
        draws[1] = draws[0];
        draws[1].transform[14] = 0.75f;
        draws[1].tint[0] = 1;
        texture.width = texture.height = 1;
        texture.rgba = back;
        texture.byte_count = sizeof back;
        CHECK(optics_gfx_indexed_texture_create(device, &texture, &draws[1].texture) ==
              OPTICS_GFX_OK);
    }
    pass.draws = draws;
    pass.draw_count = 2;
    CHECK(optics_gfx_frame_draw_indexed(frame, &pass) == OPTICS_GFX_OK);
    optics_gfx_indexed_texture_release(draws[0].texture);
    if (!atlas)
        optics_gfx_indexed_texture_release(draws[1].texture);
    optics_gfx_indexed_geometry_release(draws[0].geometry);
    optics_gfx_indexed_pipeline_release(pass.pipeline);
    draws[0].texture = draws[1].texture = nullptr;
    CHECK(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
    CHECK(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
    return 0;
}

/* The projection shears X by Z. A caster at 0.25 projects half a frame
 * unit left on the receiver at 0.75. Its cutout must also preserve depth. */
[[clang::export_name("projected")]] int scene_projected(void) {
    optics_gfx_frame *frame = nullptr;
    CHECK(optics_gfx_surface_begin_frame(surface, nullptr, &frame) == OPTICS_GFX_OK);
    static const char depth[] =
        "@group(1) @binding(0) var projection: texture_depth_2d;"
        "@fragment fn shade(@location(6) light: vec4f) -> @location(0) vec4f {"
        " let ndc = light.xyz / light.w;"
        " let uv = ndc.xy * vec2f(0.5, -0.5) + vec2f(0.5);"
        " let p = vec2i(uv * vec2f(textureDimensions(projection)));"
        " return vec4f(textureLoad(projection, p, 0), ndc.z, 0.0, 1.0);"
        "}";
    static const char basis[] =
        "@fragment fn shade(@location(2) n: vec3f, @location(3) t: vec4f,"
        " @location(4) p0: vec4f, @location(5) p1: vec4f) -> @location(0) vec4f {"
        " return vec4f(n.y * p0.x, -t.x * p1.z, -t.w, 1.0);"
        "}";
    const optics_gfx_indexed_fragment fragments[] = {
        {.wgsl = depth, .wgsl_bytes = sizeof depth - 1},
        {.wgsl = basis, .wgsl_bytes = sizeof basis - 1},
    };
    optics_gfx_indexed_pipeline_desc pipeline = OPTICS_GFX_INDEXED_PIPELINE_DESC_INIT;
    optics_gfx_frame_get_target_info(frame, &pipeline.target);
    pipeline.fragments = fragments;
    pipeline.fragment_count = 2;
    pipeline.depth_size = 64;
    optics_gfx_indexed_pass pass = {
        .clear = {0, 0, 0, 1},
        .depth_from_clip = {0.5f, 0, 0, 0, 0, 1, 0, 0, 0.5f, 0, 0.5f, 0, 0, 0, 0.125f, 1},
    };
    CHECK(optics_gfx_indexed_pipeline_create(device, &pipeline, &pass.pipeline) == OPTICS_GFX_OK);

    const optics_gfx_color_vertex vertices[] = {
        {{-1, 1, 0, 1}, {1, 1, 1, 1}, {0, 0}, {0, 1, 0}, {1, 0, 0, 1}},
        {{1, 1, 0, 1}, {1, 1, 1, 1}, {1, 0}, {0, 1, 0}, {1, 0, 0, 1}},
        {{1, -1, 0, 1}, {1, 1, 1, 1}, {1, 1}, {0, 1, 0}, {1, 0, 0, 1}},
        {{-1, -1, 0, 1}, {1, 1, 1, 1}, {0, 1}, {0, 1, 0}, {1, 0, 0, 1}},
    };
    const uint32_t indices[] = {0, 1, 2, 2, 3, 0};
    optics_gfx_indexed_geometry_desc mesh = OPTICS_GFX_INDEXED_GEOMETRY_DESC_INIT;
    mesh.vertices = vertices;
    mesh.vertex_count = 4;
    mesh.indices = indices;
    mesh.index_count = 6;
    optics_gfx_indexed_draw draws[4] = {
        {.transform = {0.5f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -0.5f, 0, 0.75f, 1},
         .tint = {1, 1, 1, 1},
         .fragment_index = 1},
    };
    CHECK(optics_gfx_indexed_geometry_create(device, &mesh, &draws[0].geometry) == OPTICS_GFX_OK);
    /* Identical bindings but different fragment programs for each half. */
    draws[1] = draws[0];
    draws[1].transform[12] = 0.5f;
    draws[1].fragment_index = 2;
    draws[1].normal_transform[0] = -1;
    draws[1].normal_transform[5] = 0.5f;
    draws[1].normal_transform[10] = 1;
    draws[1].parameters[0] = 0.5f;
    draws[1].parameters[6] = 1;
    /* Built-in color, visible caster on the lower right. */
    draws[2] = draws[1];
    draws[2].fragment_index = 0;
    draws[2].transform[5] = 0.5f;
    draws[2].transform[13] = -0.5f;
    draws[2].transform[14] = 0.25f;
    draws[2].tint[1] = draws[2].tint[2] = 0;
    draws[2].flags = OPTICS_GFX_INDEXED_CAST_DEPTH;
    /* This caster contributes depth even though its color shader never runs. */
    draws[3] = draws[0];
    draws[3].fragment_index = 2;
    draws[3].transform[14] = 0.25f;
    draws[3].flags = OPTICS_GFX_INDEXED_CAST_DEPTH | OPTICS_GFX_INDEXED_DEPTH_ONLY;
    const uint8_t rgba[] = {0, 0, 0, 128, 0, 0, 0, 127};
    optics_gfx_indexed_texture_desc texture = OPTICS_GFX_INDEXED_TEXTURE_DESC_INIT;
    texture.width = 1;
    texture.height = 2;
    texture.rgba = rgba;
    texture.byte_count = sizeof rgba;
    CHECK(optics_gfx_indexed_texture_create(device, &texture, &draws[3].texture) == OPTICS_GFX_OK);
    pass.draws = draws;
    pass.draw_count = 4;
    draws[0].fragment_index = 3;
    CHECK(optics_gfx_frame_draw_indexed(frame, &pass) == OPTICS_GFX_ERROR_OUT_OF_RANGE);
    draws[0].fragment_index = 1;
    draws[0].flags = OPTICS_GFX_INDEXED_DEPTH_ONLY;
    CHECK(optics_gfx_frame_draw_indexed(frame, &pass) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    draws[0].flags = 0;
    CHECK(optics_gfx_frame_draw_indexed(frame, &pass) == OPTICS_GFX_OK);
    pass.depth_from_clip[10] = 0;
    optics_gfx_indexed_texture_release(draws[3].texture);
    optics_gfx_indexed_geometry_release(draws[0].geometry);
    optics_gfx_indexed_pipeline_release(pass.pipeline);
    optics_gfx_canvas_pass_desc hud = OPTICS_GFX_CANVAS_PASS_DESC_INIT;
    hud.frame = frame;
    CHECK(optics_gfx_canvas_begin(gpu, &hud) == OPTICS_GFX_OK);
    optics_gfx_canvas_fill_rect_color(gpu, (optics_gfx_rect){0, 0, 3, 3}, 0xff0044ff);
    CHECK(optics_gfx_canvas_end(gpu) == OPTICS_GFX_OK);
    CHECK(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
    CHECK(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
    return 0;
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
        optics_gfx_frame_cancel(frame);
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
