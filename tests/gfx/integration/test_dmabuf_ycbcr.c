/*
 * 2-plane YCbCr dma-buf import, asserted on pixels.
 *
 * The producer is a memfd wrapped by /dev/udmabuf: a real dma-buf whose bytes
 * the test writes on the CPU, so the expected colour is known exactly. An NV12
 * buffer is imported, drawn by the canvas, read back, and compared with an
 * RGBA8 image holding the BT.709 limited-range decode of the same Y'CbCr
 * triple, drawn through the same path (so the sRGB round trip of the canvas
 * cancels out). The triple is chosen so the BT.2020 decode lands >= 8/255
 * away: decoding with the wrong matrix, the wrong plane, or a missing chroma
 * handle fails the comparison.
 *
 * Also asserted: planes in two distinct buffers import as a disjoint image (or
 * are refused as UNSUPPORTED with the caller's fds intact), and the planar
 * formats are unusable anywhere except import.
 *
 * Skips when there is no dma-buf capable device or /dev/udmabuf is not
 * accessible to the user running the test.
 */
#include "gfx_test.h"
#include "optics_test.h"
#include <optics/gfx.h>
#include <optics/gfx/dmabuf.h>
#include <optics/gfx/vulkan.h>

#include <drm/drm_fourcc.h>
#include <fcntl.h>
#include <linux/udmabuf.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#define W 64u
#define H 64u
#define LUMA_BYTES (W * H)
#define CHROMA_BYTES (W * H / 2u)

/* Y'CbCr triple and its BT.709 limited-range decode (R'G'B', 8-bit). BT.2020
 * would give (219, 64, 0). */
#define Y_VAL 100u
#define CB_VAL 60u
#define CR_VAL 200u
#define WANT_R 227u
#define WANT_G 74u
#define WANT_B 0u

static bool fd_is_open(int fd) {
    return fd >= 0 && fcntl(fd, F_GETFD) != -1;
}

/* A dma-buf of `bytes` (page-rounded) filled by `fill`. -1 when udmabuf is
 * unavailable. */
static int make_udmabuf(size_t bytes, void (*fill)(uint8_t *, size_t)) {
    const size_t page = (size_t)sysconf(_SC_PAGESIZE);
    const size_t size = (bytes + page - 1u) / page * page;
    int dev = open("/dev/udmabuf", O_RDWR | O_CLOEXEC);
    if (dev < 0)
        return -1;
    int mem = memfd_create("optics-ycbcr", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    int buf = -1;
    if (mem >= 0 && ftruncate(mem, (off_t)size) == 0 &&
        fcntl(mem, F_ADD_SEALS, F_SEAL_SHRINK) == 0) {
        uint8_t *p = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, mem, 0);
        if (p != MAP_FAILED) {
            fill(p, size);
            munmap(p, size);
            struct udmabuf_create create = {
                .memfd = (uint32_t)mem, .flags = UDMABUF_FLAGS_CLOEXEC, .offset = 0, .size = size};
            buf = ioctl(dev, UDMABUF_CREATE, &create);
        }
    }
    if (mem >= 0)
        close(mem);
    close(dev);
    return buf;
}

static void fill_luma(uint8_t *p, size_t n) {
    memset(p, (int)Y_VAL, n);
}
static void fill_chroma(uint8_t *p, size_t n) {
    for (size_t i = 0; i + 1u < n; i += 2u) {
        p[i] = (uint8_t)CB_VAL;
        p[i + 1u] = (uint8_t)CR_VAL;
    }
}
/* One buffer: luma at 0, interleaved CbCr right after it. */
static void fill_nv12(uint8_t *p, size_t n) {
    fill_luma(p, LUMA_BYTES);
    fill_chroma(p + LUMA_BYTES, n - LUMA_BYTES);
}

/* Draw `img` over the whole surface with a NEAREST sampler and read it back. */
static bool draw_and_read(optics_gfx_surface *s, optics_gfx_canvas *canvas, optics_gfx_image *img,
                          optics_gfx_sampler *nearest, uint8_t *rb, size_t bytes) {
    optics_gfx_frame *frame = nullptr;
    if (optics_gfx_surface_begin_frame(s, nullptr, &frame) != OPTICS_GFX_OK)
        return false;
    optics_gfx_color clear = optics_gfx_color_rgba(0, 0, 0, 0);
    if (optics_gfx_canvas_begin(
            canvas, &(optics_gfx_canvas_pass_desc){.type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                   .frame = frame,
                                                   .clear_color = &clear}) != OPTICS_GFX_OK)
        return false;
    optics_gfx_image_style opaque = OPTICS_GFX_IMAGE_STYLE_INIT;
    opaque.blend = OPTICS_GFX_BLEND_SRC;
    optics_gfx_canvas_draw_image_sampled(
        canvas, img, nearest, (optics_gfx_rect){0.0f, 0.0f, (float)W, (float)H}, &opaque);
    return optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK &&
           optics_gfx_frame_request_readback(frame) == OPTICS_GFX_OK &&
           optics_gfx_frame_submit(frame) == OPTICS_GFX_OK &&
           optics_gfx_frame_present(frame) == OPTICS_GFX_OK &&
           optics_gfx_surface_read_pixels(s, rb, bytes) == OPTICS_GFX_OK;
}

/* Every pixel of `got` within 2 of `want` per channel (the canvas sRGB round
 * trip, as in test_image_update_strided). */
static bool same_image(const uint8_t *got, const uint8_t *want, size_t bytes) {
    for (size_t i = 0; i < bytes; ++i) {
        int diff = (int)got[i] - (int)want[i];
        if (diff < -2 || diff > 2) {
            fprintf(stderr, "test_dmabuf_ycbcr: byte %zu got %u want %u\n", i, got[i], want[i]);
            return false;
        }
    }
    return true;
}

int main(void) {
    /* Planar formats exist only as imports: no other path may translate or
     * create them. */
    OT_EXPECT(optics_gfx_format_to_vk(OPTICS_GFX_FORMAT_NV12) == VK_FORMAT_UNDEFINED);
    OT_EXPECT(optics_gfx_format_to_vk(OPTICS_GFX_FORMAT_P010) == VK_FORMAT_UNDEFINED);

    optics_gfx_device *d = optics_gfx_test_make_dmabuf_device();
    if (!d)
        OT_SKIP("no dma-buf capable Vulkan device");

    {
        optics_gfx_image_desc idesc = OPTICS_GFX_IMAGE_DESC_INIT;
        idesc.width = W;
        idesc.height = H;
        idesc.format = OPTICS_GFX_FORMAT_NV12;
        optics_gfx_image *rejected = nullptr;
        OT_EXPECT(optics_gfx_image_create(d, &idesc, &rejected) != OPTICS_GFX_OK);
        OT_EXPECT(rejected == nullptr);
    }

    /* A YCbCr import needs both planes. */
    {
        optics_gfx_dmabuf_image_desc one = OPTICS_GFX_DMABUF_IMAGE_DESC_INIT;
        one.width = W;
        one.height = H;
        one.format = OPTICS_GFX_FORMAT_NV12;
        one.modifier = DRM_FORMAT_MOD_LINEAR;
        one.plane_count = 1;
        one.planes[0] = (optics_gfx_dmabuf_plane){.fd = 0, .offset = 0, .stride = W};
        optics_gfx_image *rejected = nullptr;
        OT_EXPECT(optics_gfx_image_import_dmabuf(d, &one, &rejected) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(rejected == nullptr);
    }

    int nv12 = make_udmabuf(LUMA_BYTES + CHROMA_BYTES, fill_nv12);
    if (nv12 < 0) {
        optics_gfx_device_release(d);
        OT_SKIP("/dev/udmabuf unavailable");
    }

    optics_gfx_dmabuf_image_desc desc = OPTICS_GFX_DMABUF_IMAGE_DESC_INIT;
    desc.width = W;
    desc.height = H;
    desc.format = OPTICS_GFX_FORMAT_NV12;
    desc.modifier = DRM_FORMAT_MOD_LINEAR;
    desc.plane_count = 2;
    desc.planes[0] = (optics_gfx_dmabuf_plane){.fd = nv12, .offset = 0, .stride = W};
    desc.planes[1] = (optics_gfx_dmabuf_plane){.fd = nv12, .offset = LUMA_BYTES, .stride = W};
    optics_gfx_image *yuv = nullptr;
    optics_gfx_result ir = optics_gfx_image_import_dmabuf(d, &desc, &yuv);
    if (ir == OPTICS_GFX_ERROR_UNSUPPORTED) {
        /* The device cannot sample linear NV12: refused, fd still ours. */
        OT_EXPECT(yuv == nullptr && fd_is_open(nv12));
        close(nv12);
        optics_gfx_device_release(d);
        OT_SKIP("device cannot import linear NV12");
    }
    OT_EXPECT(ir == OPTICS_GFX_OK && yuv != nullptr);
    /* The same fd named twice is one buffer, closed once. */
    OT_EXPECT(!fd_is_open(nv12));
    OT_EXPECT(optics_gfx_image_format(yuv) == OPTICS_GFX_FORMAT_NV12);

    uint8_t want_px[W * H * 4u];
    for (uint32_t i = 0; i < W * H; ++i) {
        want_px[i * 4u + 0u] = (uint8_t)WANT_R;
        want_px[i * 4u + 1u] = (uint8_t)WANT_G;
        want_px[i * 4u + 2u] = (uint8_t)WANT_B;
        want_px[i * 4u + 3u] = 255u;
    }
    optics_gfx_image_desc rdesc = OPTICS_GFX_IMAGE_DESC_INIT;
    rdesc.width = W;
    rdesc.height = H;
    rdesc.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
    rdesc.initial_data = want_px;
    optics_gfx_image *ref = nullptr;
    OT_EXPECT(optics_gfx_image_create(d, &rdesc, &ref) == OPTICS_GFX_OK && ref != nullptr);

    optics_gfx_sampler_desc sdesc = OPTICS_GFX_SAMPLER_DESC_INIT;
    sdesc.min_filter = OPTICS_GFX_FILTER_NEAREST;
    sdesc.mag_filter = OPTICS_GFX_FILTER_NEAREST;
    sdesc.address_u = OPTICS_GFX_ADDRESS_CLAMP_TO_EDGE;
    sdesc.address_v = OPTICS_GFX_ADDRESS_CLAMP_TO_EDGE;
    optics_gfx_sampler *nearest = nullptr;
    OT_EXPECT(optics_gfx_sampler_create(d, &sdesc, &nearest) == OPTICS_GFX_OK);

    optics_gfx_surface_desc sfd = OPTICS_GFX_SURFACE_DESC_INIT;
    sfd.width = W;
    sfd.height = H;
    optics_gfx_surface *surf = nullptr;
    OT_EXPECT(optics_gfx_surface_create(d, &sfd, &surf) == OPTICS_GFX_OK && surf != nullptr);
    optics_gfx_canvas_desc cd = OPTICS_GFX_CANVAS_DESC_INIT;
    cd.surface = surf;
    optics_gfx_canvas *canvas = nullptr;
    OT_EXPECT(optics_gfx_canvas_create(&cd, &canvas) == OPTICS_GFX_OK && canvas != nullptr);

    static uint8_t got[W * H * 4u];
    static uint8_t expect[W * H * 4u];
    OT_EXPECT(draw_and_read(surf, canvas, ref, nearest, expect, sizeof expect));
    OT_EXPECT(draw_and_read(surf, canvas, yuv, nearest, got, sizeof got));
    OT_EXPECT(same_image(got, expect, sizeof got));
    optics_gfx_image_release(yuv);

    /* Planes in two buffers: a disjoint image, or UNSUPPORTED with both fds
     * left with the caller when the modifier cannot be bound per plane. */
    int luma = make_udmabuf(LUMA_BYTES, fill_luma);
    int chroma = make_udmabuf(CHROMA_BYTES, fill_chroma);
    OT_EXPECT(luma >= 0 && chroma >= 0);
    desc.planes[0] = (optics_gfx_dmabuf_plane){.fd = luma, .offset = 0, .stride = W};
    desc.planes[1] = (optics_gfx_dmabuf_plane){.fd = chroma, .offset = 0, .stride = W};
    optics_gfx_image *split = nullptr;
    optics_gfx_result sr = optics_gfx_image_import_dmabuf(d, &desc, &split);
    if (sr == OPTICS_GFX_OK) {
        OT_EXPECT(!fd_is_open(luma) && !fd_is_open(chroma));
        OT_EXPECT(draw_and_read(surf, canvas, split, nearest, got, sizeof got));
        OT_EXPECT(same_image(got, expect, sizeof got));
        optics_gfx_image_release(split);
    } else {
        fprintf(stderr, "test_dmabuf_ycbcr: disjoint NV12 refused (%d)\n", (int)sr);
        OT_EXPECT(sr == OPTICS_GFX_ERROR_UNSUPPORTED);
        OT_EXPECT(split == nullptr && fd_is_open(luma) && fd_is_open(chroma));
        close(luma);
        close(chroma);
    }

    optics_gfx_canvas_release(canvas);
    optics_gfx_surface_release(surf);
    optics_gfx_sampler_release(nearest);
    optics_gfx_image_release(ref);
    optics_gfx_device_release(d);
    return OT_REPORT();
}
