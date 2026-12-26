/* test_present_damage.c — a window presenter's damage reaches the present
 * (ADR-0205).
 *
 * Drives the presenter entry points (`optics_window_frame_begin`,
 * `optics_window_frame_pass_scope`) on a real gfx surface and asserts the
 * property the compositor depends on: after submit, the surface's scanout
 * damage — what the swapchain present hands the compositor through
 * `VkPresentRegionsKHR` — is exactly the damage the presenter declared, never
 * the whole surface. Before ADR-0205 every presenter began its frames with a
 * null descriptor, the ledger recorded each frame as full, and the compositor
 * re-composited the whole window on every frame.
 */
#include "frame/frame_mailbox.h"
#include "gfx_test.h"
#include "optics_test.h"

#include <optics/gfx.h>
#include <optics/gfx/canvas_helpers.h>

#include <string.h>

#define W 64u
#define H 64u

typedef struct golden_patch {
    optics_gfx_rect rect;
    uint8_t rgba[4];
} golden_patch;

static bool expect_pixels(optics_gfx_surface *s, const golden_patch patches[3]) {
    const uint8_t background[4] = {0, 0, 0, 255};
    uint8_t pixels[W * H * 4u];
    if (optics_gfx_surface_read_pixels(s, pixels, sizeof pixels) != OPTICS_GFX_OK)
        return false;

    for (uint32_t y = 0; y < H; ++y) {
        for (uint32_t x = 0; x < W; ++x) {
            const uint8_t *want = background;
            for (uint32_t i = 0; i < 3; ++i) {
                const optics_gfx_rect r = patches[i].rect;
                if ((float)x >= r.x && (float)x < r.x + r.w && (float)y >= r.y &&
                    (float)y < r.y + r.h)
                    want = patches[i].rgba;
            }
            const uint8_t *got = &pixels[(y * W + x) * 4u];
            if (memcmp(got, want, 4) != 0) {
                fprintf(stderr,
                        "present golden pixel (%u,%u): got %u,%u,%u,%u, expected %u,%u,%u,%u\n", x,
                        y, got[0], got[1], got[2], got[3], want[0], want[1], want[2], want[3]);
                return false;
            }
        }
    }
    return true;
}

static bool scope_names(const optics_window_pass_scope *scope, optics_gfx_rect r) {
    if (scope->full)
        return true;
    for (uint32_t i = 0; i < scope->count; i++) {
        const optics_gfx_rect s = scope->rects[i];
        if (s.x == r.x && s.y == r.y && s.w == r.w && s.h == r.h)
            return true;
    }
    return false;
}

static void expect_scanout(const optics_gfx_surface *s, const optics_window_frame_damage *want) {
    optics_gfx_rect got[OPTICS_GFX_DAMAGE_CAPACITY];
    uint32_t count = 0;
    bool full = !want->full;
    OT_EXPECT(optics_gfx_surface_scanout_damage(s, &(optics_gfx_surface_scanout_damage_opts){
                                                       .out_rects = got,
                                                       .capacity = OPTICS_GFX_DAMAGE_CAPACITY,
                                                       .out_count = &count,
                                                       .out_full = &full,
                                                   }) == OPTICS_GFX_OK);
    OT_EXPECT(full == want->full);
    if (want->full || full)
        return;
    OT_EXPECT(count == want->count);
    for (uint32_t i = 0; i < count && i < want->count; i++) {
        OT_EXPECT(got[i].x == want->rects[i].x && got[i].y == want->rects[i].y);
        OT_EXPECT(got[i].w == want->rects[i].w && got[i].h == want->rects[i].h);
    }
}

/* One presenter frame: begin with `dmg`, paint the resolved pass scope, submit,
 * check what the present will report, present. */
static void present_frame(optics_gfx_surface *s, optics_gfx_canvas *canvas,
                          const optics_window_frame_damage *dmg, const golden_patch patches[3]) {
    optics_gfx_frame *frame = nullptr;
    OT_EXPECT(optics_window_frame_begin(s, dmg, &frame) == OPTICS_GFX_OK);
    if (!frame)
        return;

    const optics_window_pass_scope scope = optics_window_frame_pass_scope(frame);
    OT_EXPECT(scope.full || scope.count > 0);
    OT_EXPECT(!scope.full || scope.count == 0);
    /* The pass covers at least what the presenter declared. */
    for (uint32_t i = 0; !dmg->full && i < dmg->count; i++)
        OT_EXPECT(scope_names(&scope, dmg->rects[i]));

    const optics_gfx_color clear = optics_gfx_color_rgba(0, 0, 0, 255);
    OT_EXPECT(
        optics_gfx_canvas_begin(canvas, &(optics_gfx_canvas_pass_desc){
                                            .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                            .frame = frame,
                                            .clear_color = &clear,
                                            .damage = {.rects = scope.rects, .count = scope.count},
                                            .clear_extent = scope.full,
                                        }) == OPTICS_GFX_OK);
    /* Replay the complete scene. The presenter is responsible for restricting
     * its writes to the exact regions this acquired image needs. */
    for (uint32_t i = 0; i < 3; ++i) {
        const uint8_t *rgba = patches[i].rgba;
        optics_gfx_canvas_fill_rect_color(
            canvas, patches[i].rect, optics_gfx_color_rgba(rgba[0], rgba[1], rgba[2], rgba[3]));
    }
    OT_EXPECT(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
    OT_EXPECT(optics_gfx_frame_submit(frame) == OPTICS_GFX_OK);
    expect_scanout(s, dmg);
    OT_EXPECT(optics_gfx_frame_present(frame) == OPTICS_GFX_OK);
    OT_EXPECT(expect_pixels(s, patches));
}

int main(void) {
    optics_gfx_device *d = optics_gfx_test_make_headless_device_in_flight(3);
    if (!d) {
        fprintf(stderr, "test_present_damage: no Vulkan device; skipping\n");
        OT_SKIP("no Vulkan device");
    }

    optics_gfx_surface *s = nullptr;
    {
        optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
        sd.width = W;
        sd.height = H;
        OT_EXPECT(optics_gfx_surface_create(d, &sd, &s) == OPTICS_GFX_OK);
    }
    optics_gfx_canvas *canvas = nullptr;
    {
        optics_gfx_canvas_desc cd = OPTICS_GFX_CANVAS_DESC_INIT;
        cd.surface = s;
        OT_EXPECT(optics_gfx_canvas_create(&cd, &canvas) == OPTICS_GFX_OK);
    }

    /* First frame: the display has seen nothing, so the whole extent. */
    const optics_window_frame_damage first = {.full = true};

    /* Steady state: two disjoint bands stay two bands all the way to the
     * present, frame after frame, across every image of the rotation. */
    const optics_window_frame_damage bands = {
        .rects = {{4.0f, 4.0f, 8.0f, 8.0f}, {40.0f, 48.0f, 12.0f, 6.0f}},
        .count = 2,
    };
    const optics_window_frame_damage caret = {
        .rects = {{20.0f, 30.0f, 2.0f, 14.0f}},
        .count = 1,
    };
    golden_patch patches[3] = {
        {bands.rects[0], {255, 0, 0, 255}},
        {bands.rects[1], {0, 255, 0, 255}},
        {caret.rects[0], {0, 0, 255, 255}},
    };
    present_frame(s, canvas, &first, patches);
    optics_gfx_surface_info info = {};
    optics_gfx_surface_get_info(s, &info);
    for (uint32_t i = 0; i < 2u * (info.image_count + 1u); ++i) {
        if (i & 1u) {
            patches[2].rgba[0] ^= 255u;
            present_frame(s, canvas, &caret, patches);
        } else {
            patches[0].rgba[2] ^= 255u;
            patches[1].rgba[2] ^= 255u;
            present_frame(s, canvas, &bands, patches);
        }
    }

    /* A presenter that cannot localise its frame records it as full, and the
     * present reports full: the fallback is explicit, never inferred. */
    patches[0].rgba[1] ^= 255u;
    patches[1].rgba[0] ^= 255u;
    present_frame(s, canvas, &first, patches);
    patches[2].rgba[1] ^= 255u;
    present_frame(s, canvas, &caret, patches);

    optics_gfx_canvas_release(canvas);
    optics_gfx_surface_release(s);
    optics_gfx_device_release(d);
    return OT_REPORT();
}
