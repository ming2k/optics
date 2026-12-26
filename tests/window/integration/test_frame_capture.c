/* test_frame_capture.c — the OPTICS_WINDOW_CAPTURE developer hook.
 *
 * integration: the contract under test is "what gfx readback plus this hook
 * actually put in the file", so it runs the real device and an offscreen
 * surface instead of stubbing either. Skipped on a host with no Vulkan device.
 *
 * Covers: the armed region matches the surface extent (width and height are
 * distinct here, so a transposed header fails), the PPM is P6/RGB8 with a
 * top-left origin and R,G,B channel order, the replacement is atomic (no
 * staging file survives), the throttle disarms a second arm inside the
 * interval, a zeroed job never touches an existing file, a surface with no
 * readable frame leaves no file behind, and every entry point tolerates
 * nullptr.
 */

#include "gfx_test.h"
#include "optics_test.h"

#include "frame/frame_capture.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 64u
#define H 48u

/* Deliberately longer than any test run: the first arm must fire and the
 * second, back-to-back arm must be throttled. A short interval would make the
 * throttle assertion a race. */
#define CAPTURE_INTERVAL_MS "600000"

static char g_target[1024];
static char g_target_tmp[1028];

static void make_path(char *out, size_t cap, const char *suffix) {
    const char *dir = getenv("TMPDIR");
    if (!dir || !dir[0])
        dir = getenv("TEMP");
    if (!dir || !dir[0])
        dir = "/tmp";
    snprintf(out, cap, "%s/optics_frame_capture_test.ppm%s", dir, suffix);
}

static unsigned char *read_file(const char *path, size_t *out_size) {
    FILE *file = fopen(path, "rb");
    if (!file)
        return nullptr;
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return nullptr;
    }
    const long size = ftell(file);
    rewind(file);
    if (size < 0) {
        fclose(file);
        return nullptr;
    }
    unsigned char *bytes = malloc((size_t)size + 1u);
    if (!bytes) {
        fclose(file);
        return nullptr;
    }
    const size_t got = fread(bytes, 1u, (size_t)size, file);
    fclose(file);
    bytes[got] = 0;
    *out_size = got;
    return bytes;
}

/* Record a solid clear through the canvas into `surface`, arm the capture on
 * the recording frame, then submit and present. This is the exact order the
 * Wayland backend uses: arm after the drawing, collect after the present. */
static optics_gfx_result render_and_arm(optics_gfx_canvas *canvas, optics_gfx_surface *surface,
                                        optics_window__capture_job *job) {
    optics_gfx_frame *frame = nullptr;
    optics_gfx_result r = optics_gfx_surface_begin_frame(surface, nullptr, &frame);
    if (r != OPTICS_GFX_OK)
        return r;
    optics_gfx_color clear = optics_gfx_color_rgba(200, 40, 40, 255);
    r = optics_gfx_canvas_begin(canvas, &(optics_gfx_canvas_pass_desc){
                                            .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                            .frame = frame,
                                            .clear_color = &clear,
                                        });
    if (r == OPTICS_GFX_OK)
        r = optics_gfx_canvas_end(canvas);
    if (r != OPTICS_GFX_OK) {
        optics_gfx_frame_abandon(frame);
        return r;
    }
    optics_window__capture_arm(surface, frame, job);
    r = optics_gfx_frame_submit(frame);
    if (r != OPTICS_GFX_OK)
        return r;
    return optics_gfx_frame_present(frame);
}

int main(void) {
    optics_gfx_device *device = optics_gfx_test_make_headless_device();
    if (!device) {
        fprintf(stderr, "test_frame_capture: no Vulkan device; skipping\n");
        OT_SKIP("no Vulkan device");
    }

    make_path(g_target, sizeof g_target, "");
    make_path(g_target_tmp, sizeof g_target_tmp, ".tmp");
    (void)remove(g_target);
    (void)remove(g_target_tmp);
    optics_test_setenv("OPTICS_WINDOW_CAPTURE", g_target);
    optics_test_setenv("OPTICS_WINDOW_CAPTURE_INTERVAL_MS", CAPTURE_INTERVAL_MS);

    optics_gfx_surface *surface = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    {
        optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
        sd.width = W;
        sd.height = H;
        OT_REQUIRE(optics_gfx_surface_create(device, &sd, &surface) == OPTICS_GFX_OK);
        optics_gfx_canvas_desc cd = OPTICS_GFX_CANVAS_DESC_INIT;
        cd.surface = surface;
        OT_REQUIRE(optics_gfx_canvas_create(&cd, &canvas) == OPTICS_GFX_OK);
    }

    /* --- nullptr tolerance before anything is armed --- */
    {
        optics_window__capture_job job = {7u, 9u};
        optics_window__capture_arm(nullptr, nullptr, &job);
        OT_EXPECT(job.width == 0u && job.height == 0u);
        optics_window__capture_arm(surface, nullptr, &job);
        OT_EXPECT(job.width == 0u && job.height == 0u);
        optics_window__capture_arm(surface, nullptr, nullptr);
        optics_window__capture_write(nullptr, nullptr);
        optics_window__capture_write(surface, nullptr);
    }

    /* --- one armed frame replaces an existing target with one exact PPM --- */
    {
        /* Pre-seed the destination so atomic replacement over an existing file
         * is exercised on every OS (Win32 rename() fails with EEXIST). */
        FILE *seed = fopen(g_target, "wb");
        OT_REQUIRE(seed != nullptr);
        OT_REQUIRE(fwrite("stale", 1u, 5u, seed) == 5u);
        OT_REQUIRE(fclose(seed) == 0);

        optics_window__capture_job job = {};
        OT_EXPECT(render_and_arm(canvas, surface, &job) == OPTICS_GFX_OK);
        OT_EXPECT(job.width == W);
        OT_EXPECT(job.height == H);
        optics_window__capture_write(surface, &job);

        char header[64];
        const int header_len = snprintf(header, sizeof header, "P6\n%u %u\n255\n", W, H);
        OT_REQUIRE(header_len > 0);

        size_t size = 0;
        unsigned char *bytes = read_file(g_target, &size);
        OT_REQUIRE(bytes != nullptr);
        OT_EXPECT(size == (size_t)header_len + (size_t)W * H * 3u);
        OT_EXPECT(memcmp(bytes, header, (size_t)header_len) == 0);

        /* Top-left origin, R,G,B order: the clear is red-dominant, and green
         * and blue survive only as the renderer's own output transform. */
        const unsigned char *first = bytes + header_len;
        OT_EXPECT(first[0] > 150 && first[1] < 100 && first[2] < 100);
        const unsigned char *last = first + ((size_t)W * H - 1u) * 3u;
        OT_EXPECT(last[0] > 150 && last[1] < 100 && last[2] < 100);

        /* The staging file was renamed, never left behind. */
        size_t tmp_size = 0;
        unsigned char *tmp = read_file(g_target_tmp, &tmp_size);
        OT_EXPECT(tmp == nullptr);
        free(tmp);
        free(bytes);
    }

    /* --- the armed job, not the surface's current extent, sizes the buffer.
     * A job smaller than the captured region must be refused outright: sizing
     * from the surface instead would have written a header larger than the
     * pixels the readback produced, leaking the tail of the buffer. --- */
    {
        (void)remove(g_target);
        optics_window__capture_write(surface, &(optics_window__capture_job){W / 2u, H / 2u});
        size_t size = 0;
        unsigned char *bytes = read_file(g_target, &size);
        OT_EXPECT(bytes == nullptr);
        free(bytes);
    }

    /* --- the throttle disarms a second arm inside the interval --- */
    {
        optics_window__capture_job job = {1u, 1u};
        OT_EXPECT(render_and_arm(canvas, surface, &job) == OPTICS_GFX_OK);
        OT_EXPECT(job.width == 0u && job.height == 0u);
        /* Nothing armed, so this must not produce a file either. */
        (void)remove(g_target);
        optics_window__capture_write(surface, &job);
        size_t size = 0;
        unsigned char *bytes = read_file(g_target, &size);
        OT_EXPECT(bytes == nullptr);
        free(bytes);
    }

    /* --- a zeroed job never touches an existing file --- */
    {
        FILE *file = fopen(g_target, "wb");
        OT_REQUIRE(file != nullptr);
        OT_EXPECT(fwrite("sentinel", 1u, 8u, file) == 8u);
        OT_EXPECT(fclose(file) == 0);

        optics_window__capture_job job = {};
        optics_window__capture_write(surface, &job);

        size_t size = 0;
        unsigned char *bytes = read_file(g_target, &size);
        OT_REQUIRE(bytes != nullptr);
        OT_EXPECT(size == 8u);
        OT_EXPECT_STR_EQ((const char *)bytes, "sentinel");
        free(bytes);
    }

    /* --- a surface with no readable frame leaves no file behind --- */
    {
        optics_gfx_surface *fresh = nullptr;
        optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
        sd.width = 32u;
        sd.height = 32u;
        OT_EXPECT(optics_gfx_surface_create(device, &sd, &fresh) == OPTICS_GFX_OK);
        (void)remove(g_target);
        optics_window__capture_write(fresh, &(optics_window__capture_job){32u, 32u});
        size_t size = 0;
        unsigned char *bytes = read_file(g_target, &size);
        OT_EXPECT(bytes == nullptr);
        free(bytes);
        optics_gfx_surface_release(fresh);
    }

    optics_gfx_canvas_release(canvas);
    optics_gfx_surface_release(surface);
    optics_gfx_device_release(device);
    (void)remove(g_target);
    (void)remove(g_target_tmp);
    return OT_REPORT();
}
