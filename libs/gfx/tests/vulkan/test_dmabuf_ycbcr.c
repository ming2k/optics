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
 * Also asserted: planes in two distinct buffers import without copying (or
 * are refused as UNSUPPORTED with the caller's fds intact), and the planar
 * formats are unusable anywhere except import.
 *
 * Skips when there is no dma-buf capable device or /dev/udmabuf is not
 * accessible to the user running the test.
 */
#include "dmabuf_fixture.h"
#include "gfx_test.h"
#include "optics_test.h"
#include <optics/gfx.h>
#include <optics/gfx/dmabuf.h>
#include <optics/gfx/vulkan.h>

#include <drm/drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#define W 64u
#define H 64u
#define LUMA_BYTES (W * H)
#define CHROMA_BYTES (W * H / 2u)

/* 4-quadrant NV12 test pattern with distinct luma and chroma regions.
 * Top-left (Y=100, Cb=60, Cr=200) sits >= 8/255 away from its BT.2020 decode,
 * while the four quadrants catch wrong stride, offset, plane swap, U/V swap,
 * and 4:2:0 subsampling coordinate errors. */
typedef struct ycbcr_triple {
    uint8_t y;
    uint8_t cb;
    uint8_t cr;
} ycbcr_triple;

static const ycbcr_triple k_quadrants[4] = {
    {100u, 60u, 200u},  /* top-left: warm orange-red (BT.709 vs BT.2020 sensitive) */
    {180u, 80u, 70u},   /* top-right: bright green */
    {70u, 210u, 100u},  /* bottom-left: deep blue */
    {210u, 128u, 128u}, /* bottom-right: bright neutral gray (high luma, neutral chroma) */
};

static uint8_t clamp_u8(double v) {
    if (v <= 0.0)
        return 0u;
    if (v >= 255.0)
        return 255u;
    return (uint8_t)(v + 0.5);
}

/* Independent BT.709 limited-range (studio swing) Y'CbCr -> R'G'B' decode. */
static void bt709_limited_to_rgba(ycbcr_triple t, uint8_t out[4]) {
    const double y = ((double)t.y - 16.0) / 219.0;
    const double cb = ((double)t.cb - 128.0) / 224.0;
    const double cr = ((double)t.cr - 128.0) / 224.0;
    const double r = y + 1.5748 * cr;
    const double g = y - 0.187324 * cb - 0.468124 * cr;
    const double b = y + 1.8556 * cb;
    out[0] = clamp_u8(r * 255.0);
    out[1] = clamp_u8(g * 255.0);
    out[2] = clamp_u8(b * 255.0);
    out[3] = 255u;
}

static size_t quadrant_index(uint32_t x, uint32_t y) {
    return ((y >= H / 2u) ? 2u : 0u) + ((x >= W / 2u) ? 1u : 0u);
}

static void fill_luma(uint8_t *p, size_t n) {
    memset(p, 0, n);
    for (uint32_t y = 0; y < H; ++y) {
        for (uint32_t x = 0; x < W; ++x)
            p[(size_t)y * W + x] = k_quadrants[quadrant_index(x, y)].y;
    }
}
static void fill_chroma(uint8_t *p, size_t n) {
    memset(p, 0, n);
    for (uint32_t cy = 0; cy < H / 2u; ++cy) {
        for (uint32_t cx = 0; cx < W / 2u; ++cx) {
            const ycbcr_triple t = k_quadrants[quadrant_index(cx * 2u, cy * 2u)];
            const size_t off = (size_t)cy * W + (size_t)cx * 2u;
            p[off] = t.cb;
            p[off + 1u] = t.cr;
        }
    }
}
/* One buffer: luma at 0, interleaved CbCr right after it. */
static void fill_nv12(uint8_t *p, size_t n) {
    fill_luma(p, LUMA_BYTES);
    fill_chroma(p + LUMA_BYTES, n - LUMA_BYTES);
}
static void fill_p010(uint8_t *p, size_t n) {
    uint8_t samples[LUMA_BYTES + CHROMA_BYTES];
    fill_nv12(samples, sizeof samples);
    memset(p, 0, n);
    for (size_t i = 0; i < sizeof samples; ++i)
        ((uint16_t *)p)[i] = (uint16_t)((uint16_t)samples[i] << 8);
}

/* Independent reference derived from luma weights, with the original
 * ten-bit code values retained for the P010 full-range denominator. */
static void representation_reference(uint8_t *rgba, const optics_gfx_image_ycbcr_desc *rep,
                                     bool ten) {
    const double kr = rep->matrix == OPTICS_GFX_YCBCR_BT601    ? 0.299
                      : rep->matrix == OPTICS_GFX_YCBCR_BT2020 ? 0.2627
                                                               : 0.2126;
    const double kb = rep->matrix == OPTICS_GFX_YCBCR_BT601    ? 0.114
                      : rep->matrix == OPTICS_GFX_YCBCR_BT2020 ? 0.0593
                                                               : 0.0722;
    const double peak = ten ? 1023.0 / 4.0 : 255.0;
    for (uint32_t y = 0; y < H; ++y) {
        for (uint32_t x = 0; x < W; ++x) {
            const ycbcr_triple t = k_quadrants[quadrant_index(x, y)];
            const double luma = rep->full_range ? t.y / peak : (t.y - 16.0) / 219.0;
            const double span = rep->full_range ? peak : 224.0;
            const double r = luma + 2.0 * (1.0 - kr) * (t.cr - 128.0) / span;
            const double b = luma + 2.0 * (1.0 - kb) * (t.cb - 128.0) / span;
            const double g = (luma - kr * r - kb * b) / (1.0 - kr - kb);
            uint8_t *pixel = rgba + ((size_t)y * W + x) * 4u;
            pixel[0] = clamp_u8(r * 255.0);
            pixel[1] = clamp_u8(g * 255.0);
            pixel[2] = clamp_u8(b * 255.0);
            pixel[3] = 255u;
        }
    }
}

static void fill_expected_rgba(uint8_t *rgba) {
    for (uint32_t y = 0; y < H; ++y) {
        for (uint32_t x = 0; x < W; ++x)
            bt709_limited_to_rgba(k_quadrants[quadrant_index(x, y)],
                                  rgba + ((size_t)y * W + x) * 4u);
    }
}

/* Draw `img` over the whole surface with a NEAREST sampler and read it back. */
static bool draw_and_read(optics_gfx_surface *s, optics_gfx_canvas *canvas, optics_gfx_image *img,
                          optics_gfx_sampler *nearest, uint8_t *rb, size_t bytes,
                          const optics_gfx_path *pattern) {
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
    optics_gfx_rect dst = {0.0f, 0.0f, (float)optics_gfx_image_width(img),
                           (float)optics_gfx_image_height(img)};
    if (pattern) {
        /* A path forces vector coverage even for a pixel-aligned rectangle. */
        optics_gfx_geometry geom = optics_gfx_geom_path(pattern);
        optics_gfx_brush brush = {
            .kind = OPTICS_GFX_BRUSH_IMAGE_PATTERN,
            .blend = OPTICS_GFX_BLEND_SRC_OVER,
            .opacity = 1.0f,
            .image = {.image = img, .sampler = nearest, .tint = 0xFFFFFFFFu},
        };
        optics_gfx_canvas_draw_geometry(
            canvas, &(optics_gfx_canvas_draw_geometry_opts){.geom = &geom, .brush = &brush});
    } else {
        optics_gfx_canvas_draw_image_sampled(canvas, img, nearest, dst, &opaque);
    }
    return optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK &&
           optics_gfx_frame_request_readback(frame) == OPTICS_GFX_OK &&
           optics_gfx_frame_submit(frame) == OPTICS_GFX_OK &&
           optics_gfx_frame_present(frame) == OPTICS_GFX_OK &&
           optics_gfx_surface_read_pixels(s, rb, bytes) == OPTICS_GFX_OK;
}

/* Every pixel of `got` within 2 of `want` per channel (the canvas sRGB round
 * trip, as in test_image_update_strided). */
static size_t first_mismatch(const uint8_t *got, const uint8_t *want, size_t bytes) {
    for (size_t i = 0; i < bytes; ++i) {
        int diff = (int)got[i] - (int)want[i];
        if (diff < -2 || diff > 2)
            return i;
    }
    return bytes;
}

static bool same_image(const uint8_t *got, const uint8_t *want, size_t bytes) {
    size_t i = first_mismatch(got, want, bytes);
    if (i < bytes)
        fprintf(stderr, "test_dmabuf_ycbcr: byte %zu got %u want %u\n", i, got[i], want[i]);
    return i == bytes;
}

static void report_gfx_failure(const char *operation, optics_gfx_result result) {
    optics_gfx_error_info error = {};
    optics_gfx_get_last_error(&error);
    fprintf(stderr, "test_dmabuf_ycbcr: %s (%d): %s (VkResult %d)\n", operation, (int)result,
            error.message ? error.message : "no diagnostic", (int)error.backend_code);
}

static uint64_t read_number(const char *text, uint64_t max) {
    char *end = nullptr;
    errno = 0;
    uintmax_t value = strtoumax(text, &end, 0);
    OT_REQUIRE(text[0] >= '0' && text[0] <= '9' && errno == 0 && *end == '\0' && value <= max);
    return (uint64_t)value;
}

static uint8_t *load_producer_reference(const char *path, size_t bytes) {
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    struct stat info = {};
    if (fd < 0 || fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) ||
        (uintmax_t)info.st_size != bytes) {
        fprintf(stderr, "test_dmabuf_ycbcr: expected a regular reference file of %zu bytes\n",
                bytes);
        if (fd >= 0)
            close(fd);
        return nullptr;
    }
    FILE *file = fdopen(fd, "rb");
    if (!file) {
        close(fd);
        return nullptr;
    }
    uint8_t *pixels = malloc(bytes);
    const bool complete =
        pixels && fread(pixels, 1, bytes, file) == bytes && fgetc(file) == EOF && !ferror(file);
    fclose(file);
    if (!complete) {
        fprintf(stderr, "test_dmabuf_ycbcr: could not read the complete reference\n");
        free(pixels);
        return nullptr;
    }

    bool varied = false;
    bool coloured = false;
    for (size_t i = 0; i < bytes; i += 4) {
        const uint8_t *px = pixels + i;
        if (px[3] != 255) {
            fprintf(stderr, "test_dmabuf_ycbcr: reference alpha must be opaque\n");
            free(pixels);
            return nullptr;
        }
        varied |= memcmp(px, pixels, 3) != 0;
        coloured |= px[0] != px[1] || px[1] != px[2];
    }
    if (!varied || !coloured) {
        fprintf(stderr, "test_dmabuf_ycbcr: reference must contain varied colour pixels\n");
        free(pixels);
        return nullptr;
    }
    return pixels;
}

/* The production exporter invokes this mode while holding the frame alive.
 * Matching a DRM node prevents a successful test on a different adapter. */
static int test_producer_frame(int argc, char **argv) {
    if (argc != 13 && argc != 14) {
        fprintf(stderr,
                "usage: %s --producer DRM_NODE WIDTH HEIGHT MODIFIER "
                "Y_FD Y_OFFSET Y_STRIDE UV_FD UV_OFFSET UV_STRIDE EXPECTED_RGBA [SYNC_FD]\n",
                argv[0]);
        return 1;
    }

    struct stat node = {};
    OT_REQUIRE(stat(argv[2], &node) == 0 && S_ISCHR(node.st_mode));
    optics_gfx_dmabuf_image_desc frame = OPTICS_GFX_DMABUF_IMAGE_DESC_INIT;
    frame.width = (uint32_t)read_number(argv[3], UINT32_MAX);
    frame.height = (uint32_t)read_number(argv[4], UINT32_MAX);
    if (frame.width == 0 || frame.height == 0 || frame.width > SIZE_MAX / 4u / frame.height) {
        fprintf(stderr, "test_dmabuf_ycbcr: dimensions overflow reference size\n");
        return 1;
    }
    const size_t bytes = (size_t)frame.width * frame.height * 4u;
    frame.format = OPTICS_GFX_FORMAT_NV12;
    frame.modifier = read_number(argv[5], UINT64_MAX);
    frame.plane_count = 2;
    struct stat planes[2] = {};
    for (uint32_t i = 0; i < frame.plane_count; ++i) {
        char **arg = argv + 6 + i * 3u;
        frame.planes[i] = (optics_gfx_dmabuf_plane){
            .fd = (int)read_number(arg[0], INT_MAX),
            .offset = (uint32_t)read_number(arg[1], UINT32_MAX),
            .stride = (uint32_t)read_number(arg[2], UINT32_MAX),
        };
        OT_REQUIRE(fstat(frame.planes[i].fd, &planes[i]) == 0);
    }
    if (planes[0].st_dev == planes[1].st_dev && planes[0].st_ino == planes[1].st_ino) {
        fprintf(stderr, "test_dmabuf_ycbcr: Y and UV descriptors refer to the same allocation\n");
        return 1;
    }
    if (argc == 14) {
        frame.has_acquire_sync_fd = true;
        frame.acquire_sync_fd = (int)read_number(argv[13], INT_MAX);
        OT_REQUIRE(fd_is_open(frame.acquire_sync_fd) &&
                   frame.acquire_sync_fd != frame.planes[0].fd &&
                   frame.acquire_sync_fd != frame.planes[1].fd);
    }

    optics_gfx_device_drm_node_desc drm = OPTICS_GFX_DEVICE_DRM_NODE_DESC_INIT;
    drm.drm_major = major(node.st_rdev);
    drm.drm_minor = minor(node.st_rdev);
    optics_gfx_device_features_desc features = OPTICS_GFX_DEVICE_FEATURES_DESC_INIT;
    features.next = &drm;
    features.required = OPTICS_GFX_DEVICE_FEATURE_DMABUF;
    if (frame.has_acquire_sync_fd)
        features.required |= OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE;
    optics_gfx_device_desc device_desc = OPTICS_GFX_DEVICE_DESC_INIT;
    device_desc.next = &features;
    device_desc.headless = true;
    device_desc.frames_in_flight = 1;
    optics_gfx_test_configure_validation(&device_desc, nullptr);
    uint8_t *expected = load_producer_reference(argv[12], bytes);
    OT_REQUIRE(expected != nullptr);
    optics_gfx_device *device = nullptr;
    optics_gfx_result result = optics_gfx_device_create(&device_desc, &device);
    OT_EXPECT(result == OPTICS_GFX_OK);
    if (result != OPTICS_GFX_OK) {
        report_gfx_failure("target DRM device creation failed", result);
        free(expected);
        return OT_REPORT();
    }

    VkPhysicalDeviceDriverProperties driver = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES,
    };
    VkPhysicalDeviceProperties2 properties = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
        .pNext = &driver,
    };
    vkGetPhysicalDeviceProperties2(optics_gfx_device_vk_physical_device(device), &properties);
    const bool hardware =
        properties.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ||
        properties.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    fprintf(stderr, "test_dmabuf_ycbcr: %s (%u:%u), %s, %s %s, NV12 modifier 0x%" PRIx64 "\n",
            argv[2], drm.drm_major, drm.drm_minor, properties.properties.deviceName,
            driver.driverName, driver.driverInfo, frame.modifier);

    optics_gfx_image *imported = nullptr;
    optics_gfx_image *reference = nullptr;
    optics_gfx_sampler *nearest = nullptr;
    optics_gfx_surface *surface = nullptr;
    optics_gfx_canvas *canvas = nullptr;
    uint8_t *pixels = nullptr;
    OT_EXPECT(hardware);
    if (!hardware)
        goto cleanup;

    result = optics_gfx_image_import_dmabuf(device, &frame, &imported);
    if (result != OPTICS_GFX_OK)
        report_gfx_failure("producer's separate-buffer NV12 import failed", result);
    const bool imported_ok = result == OPTICS_GFX_OK;
    OT_EXPECT(imported_ok);
    OT_EXPECT(fd_is_open(frame.planes[0].fd) != imported_ok);
    OT_EXPECT(fd_is_open(frame.planes[1].fd) != imported_ok);
    if (frame.has_acquire_sync_fd)
        OT_EXPECT(fd_is_open(frame.acquire_sync_fd) != imported_ok);
    if (!imported_ok)
        goto cleanup;

    pixels = malloc(bytes);
    OT_EXPECT(pixels != nullptr);
    if (!pixels)
        goto cleanup;

    optics_gfx_image_desc image_desc = OPTICS_GFX_IMAGE_DESC_INIT;
    image_desc.width = frame.width;
    image_desc.height = frame.height;
    image_desc.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
    image_desc.initial_data = expected;
    optics_gfx_sampler_desc sampler_desc = OPTICS_GFX_SAMPLER_DESC_INIT;
    sampler_desc.min_filter = OPTICS_GFX_FILTER_NEAREST;
    sampler_desc.mag_filter = OPTICS_GFX_FILTER_NEAREST;
    optics_gfx_surface_desc surface_desc = OPTICS_GFX_SURFACE_DESC_INIT;
    surface_desc.width = frame.width;
    surface_desc.height = frame.height;
    optics_gfx_canvas_desc canvas_desc = OPTICS_GFX_CANVAS_DESC_INIT;
    const bool targets_ready =
        optics_gfx_image_create(device, &image_desc, &reference) == OPTICS_GFX_OK &&
        optics_gfx_sampler_create(device, &sampler_desc, &nearest) == OPTICS_GFX_OK &&
        optics_gfx_surface_create(device, &surface_desc, &surface) == OPTICS_GFX_OK;
    OT_EXPECT(targets_ready);
    if (!targets_ready)
        goto cleanup;
    canvas_desc.surface = surface;
    const bool canvas_ready = optics_gfx_canvas_create(&canvas_desc, &canvas) == OPTICS_GFX_OK;
    OT_EXPECT(canvas_ready);
    if (!canvas_ready)
        goto cleanup;

    const bool rendered =
        draw_and_read(surface, canvas, reference, nearest, expected, bytes, nullptr) &&
        draw_and_read(surface, canvas, imported, nearest, pixels, bytes, nullptr);
    OT_EXPECT(rendered);
    if (rendered)
        OT_EXPECT(same_image(pixels, expected, bytes));

cleanup:
    free(expected);
    free(pixels);
    optics_gfx_canvas_release(canvas);
    optics_gfx_surface_release(surface);
    optics_gfx_sampler_release(nearest);
    optics_gfx_image_release(reference);
    optics_gfx_image_release(imported);
    optics_gfx_device_release(device);
    return OT_REPORT();
}

typedef struct producer_batch {
    VkCommandPool pool;
    VkBuffer staging_buf;
    VkDeviceMemory staging_mem;
    VkBuffer dst_dmabuf_buf;
    VkDeviceMemory dst_dmabuf_mem;
    VkSemaphore export_sem;
    VkFence fence;
} producer_batch;

/* Export the semaphore signalled by the NV12 copy submission. */
static int export_producer_nv12_sync_fd(optics_gfx_device *producer, int nv12_fd,
                                        producer_batch *b) {
    *b = (producer_batch){};
    VkDevice pdev = optics_gfx_device_vk_device(producer);
    VkQueue pqueue = optics_gfx_device_vk_graphics_queue(producer);
    uint32_t pfam = optics_gfx_device_vk_graphics_family(producer);
    PFN_vkGetSemaphoreFdKHR pGetSemaphoreFd =
        (PFN_vkGetSemaphoreFdKHR)vkGetDeviceProcAddr(pdev, "vkGetSemaphoreFdKHR");
    PFN_vkGetMemoryFdPropertiesKHR pGetMemoryFdProperties =
        (PFN_vkGetMemoryFdPropertiesKHR)vkGetDeviceProcAddr(pdev, "vkGetMemoryFdPropertiesKHR");
    OT_REQUIRE(pGetSemaphoreFd != nullptr && pGetMemoryFdProperties != nullptr);

    const VkDeviceSize nv12_bytes = LUMA_BYTES + CHROMA_BYTES;
    const size_t page = (size_t)sysconf(_SC_PAGESIZE);
    const VkDeviceSize nv12_alloc_bytes = (nv12_bytes + page - 1u) / page * page;
    VkMemoryRequirements mreq = {};
    VkMemoryAllocateInfo mai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    uint32_t mem_type;

    /* Host-visible staging buffer holding the four-quadrant NV12 bytes. */
    VkBufferCreateInfo staging_ci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = nv12_alloc_bytes,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    OT_REQUIRE(vkCreateBuffer(pdev, &staging_ci, nullptr, &b->staging_buf) == VK_SUCCESS);
    vkGetBufferMemoryRequirements(pdev, b->staging_buf, &mreq);
    mem_type = optics_gfx_test_find_memory_type(producer, mreq.memoryTypeBits,
                                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    OT_REQUIRE(mem_type != UINT32_MAX);
    mai.allocationSize = mreq.size;
    mai.memoryTypeIndex = mem_type;
    OT_REQUIRE(vkAllocateMemory(pdev, &mai, nullptr, &b->staging_mem) == VK_SUCCESS);
    OT_REQUIRE(vkBindBufferMemory(pdev, b->staging_buf, b->staging_mem, 0u) == VK_SUCCESS);
    void *mapped = nullptr;
    OT_REQUIRE(vkMapMemory(pdev, b->staging_mem, 0u, nv12_alloc_bytes, 0u, &mapped) == VK_SUCCESS);
    fill_nv12(mapped, (size_t)nv12_alloc_bytes);
    vkUnmapMemory(pdev, b->staging_mem);

    /* Import the zeroed dma-buf into the producer as an external VkBuffer. */
    int prod_fd = dup(nv12_fd);
    OT_REQUIRE(prod_fd >= 0);
    VkExternalMemoryBufferCreateInfo ext_bci = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
    };
    VkBufferCreateInfo dst_ci = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .pNext = &ext_bci,
        .size = nv12_alloc_bytes,
        .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    OT_REQUIRE(vkCreateBuffer(pdev, &dst_ci, nullptr, &b->dst_dmabuf_buf) == VK_SUCCESS);
    vkGetBufferMemoryRequirements(pdev, b->dst_dmabuf_buf, &mreq);
    VkMemoryFdPropertiesKHR fd_props = {.sType = VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR};
    OT_REQUIRE(pGetMemoryFdProperties(pdev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, prod_fd,
                                      &fd_props) == VK_SUCCESS);
    mem_type = optics_gfx_test_find_memory_type(producer,
                                                mreq.memoryTypeBits & fd_props.memoryTypeBits, 0u);
    OT_REQUIRE(mem_type != UINT32_MAX);
    VkImportMemoryFdInfoKHR imp_info = {
        .sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,
        .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
        .fd = prod_fd,
    };
    VkMemoryAllocateInfo dst_mai = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .pNext = &imp_info,
        .allocationSize = mreq.size,
        .memoryTypeIndex = mem_type,
    };
    OT_REQUIRE(vkAllocateMemory(pdev, &dst_mai, nullptr, &b->dst_dmabuf_mem) == VK_SUCCESS);
    OT_REQUIRE(vkBindBufferMemory(pdev, b->dst_dmabuf_buf, b->dst_dmabuf_mem, 0u) == VK_SUCCESS);

    /* A sync-file export requires all semaphore signals to be submitted.
     * Gate the copy itself, leaving the binary signal exportable. */
    VkCommandPoolCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex = pfam,
    };
    OT_REQUIRE(vkCreateCommandPool(pdev, &cpci, nullptr, &b->pool) == VK_SUCCESS);
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo cbai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = b->pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1u,
    };
    OT_REQUIRE(vkAllocateCommandBuffers(pdev, &cbai, &cmd) == VK_SUCCESS);
    VkCommandBufferBeginInfo cbbi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    OT_REQUIRE(vkBeginCommandBuffer(cmd, &cbbi) == VK_SUCCESS);
    VkBufferCopy copy = {.srcOffset = 0u, .dstOffset = 0u, .size = nv12_alloc_bytes};
    vkCmdCopyBuffer(cmd, b->staging_buf, b->dst_dmabuf_buf, 1u, &copy);
    VkBufferMemoryBarrier2 rel_barrier = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
        .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
        .dstAccessMask = 0u,
        .srcQueueFamilyIndex = pfam,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT,
        .buffer = b->dst_dmabuf_buf,
        .offset = 0u,
        .size = nv12_alloc_bytes,
    };
    VkDependencyInfo dep2 = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .bufferMemoryBarrierCount = 1u,
        .pBufferMemoryBarriers = &rel_barrier,
    };
    vkCmdPipelineBarrier2(cmd, &dep2);
    OT_REQUIRE(vkEndCommandBuffer(cmd) == VK_SUCCESS);

    VkExportSemaphoreCreateInfo eci = {
        .sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    VkSemaphoreCreateInfo esci = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = &eci,
    };
    OT_REQUIRE(vkCreateSemaphore(pdev, &esci, nullptr, &b->export_sem) == VK_SUCCESS);
    VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    OT_REQUIRE(vkCreateFence(pdev, &fci, nullptr, &b->fence) == VK_SUCCESS);

    VkCommandBufferSubmitInfo cbsi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
        .commandBuffer = cmd,
    };
    VkSemaphoreSubmitInfo sig_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = b->export_sem,
        .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
    };
    VkSubmitInfo2 submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .commandBufferInfoCount = 1u,
        .pCommandBufferInfos = &cbsi,
        .signalSemaphoreInfoCount = 1u,
        .pSignalSemaphoreInfos = &sig_info,
    };
    OT_REQUIRE(vkQueueSubmit2(pqueue, 1u, &submit, b->fence) == VK_SUCCESS);

    int sync_fd = -1;
    VkSemaphoreGetFdInfoKHR get_fd = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
        .semaphore = b->export_sem,
        .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    OT_REQUIRE(pGetSemaphoreFd(pdev, &get_fd, &sync_fd) == VK_SUCCESS && sync_fd >= 0);
    return sync_fd;
}

static void destroy_producer_batch(VkDevice pdev, producer_batch *b) {
    vkDestroyFence(pdev, b->fence, nullptr);
    vkDestroySemaphore(pdev, b->export_sem, nullptr);
    vkDestroyCommandPool(pdev, b->pool, nullptr);
    vkDestroyBuffer(pdev, b->dst_dmabuf_buf, nullptr);
    vkFreeMemory(pdev, b->dst_dmabuf_mem, nullptr);
    vkDestroyBuffer(pdev, b->staging_buf, nullptr);
    vkFreeMemory(pdev, b->staging_mem, nullptr);
}

/* Verify fd ownership across a rejected import and retry, then sample
 * the real producer output. The submit mock checks the wait even if
 * the producer already finished by the time the consumer runs. */
static void test_acquire_fence(optics_gfx_device *d, optics_gfx_surface *surf,
                               optics_gfx_canvas *canvas, optics_gfx_sampler *nearest,
                               const uint8_t *expect, size_t expect_bytes) {
    if (!optics_gfx_dmabuf_sync_supported(d))
        return;

    optics_gfx_device *producer = optics_gfx_test_make_dmabuf_device();
    if (!producer || !optics_gfx_dmabuf_sync_supported(producer)) {
        optics_gfx_device_release(producer);
        return;
    }

    /* Start the dma-buf all-zero: only the producer GPU batch writes valid NV12. */
    int nv12 = make_udmabuf(LUMA_BYTES + CHROMA_BYTES, fill_zero);
    OT_REQUIRE(nv12 >= 0);

    VkDevice pdev = optics_gfx_device_vk_device(producer);
    producer_batch batch = {};
    int sync_fd = export_producer_nv12_sync_fd(producer, nv12, &batch);

    optics_gfx_dmabuf_image_desc desc = OPTICS_GFX_DMABUF_IMAGE_DESC_INIT;
    desc.width = W;
    desc.height = H;
    desc.format = OPTICS_GFX_FORMAT_NV12;
    desc.modifier = DRM_FORMAT_MOD_LINEAR;
    desc.plane_count = 2;
    desc.planes[0] = (optics_gfx_dmabuf_plane){.fd = nv12, .offset = 0, .stride = W};
    desc.planes[1] = (optics_gfx_dmabuf_plane){.fd = nv12, .offset = LUMA_BYTES, .stride = W};
    desc.has_acquire_sync_fd = true;
    desc.acquire_sync_fd = sync_fd;

    /* 1. Rejected colour tag must leave both nv12 and acquire_sync_fd open. */
    const optics_gfx_color_space bad_space = {.primaries = (optics_gfx_color_primaries)UINT32_MAX};
    optics_gfx_image_color_space_desc bad_color = OPTICS_GFX_IMAGE_COLOR_SPACE_DESC_INIT;
    bad_color.space = &bad_space;
    desc.next = &bad_color;
    optics_gfx_image *rejected = (optics_gfx_image *)0x1;
    OT_EXPECT(optics_gfx_image_import_dmabuf(d, &desc, &rejected) ==
              OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    OT_EXPECT(rejected == nullptr && fd_is_open(nv12) && fd_is_open(sync_fd));
    desc.next = nullptr;

    /* 2. Retrying with the same intact fds succeeds and waits on the fence. */
    optics_gfx_image *imported = nullptr;
    optics_gfx_result ir = optics_gfx_image_import_dmabuf(d, &desc, &imported);
    OT_EXPECT(ir == OPTICS_GFX_OK && imported != nullptr);
    OT_EXPECT(!fd_is_open(nv12) && !fd_is_open(sync_fd));

    static uint8_t got[W * H * 4u];
    const bool rendered =
        imported && draw_and_read(surf, canvas, imported, nearest, got, sizeof got, nullptr);
    OT_EXPECT(rendered);
    OT_REQUIRE(vkWaitForFences(pdev, 1, &batch.fence, VK_TRUE, 10000000000ull) == VK_SUCCESS);
    if (rendered) {
        OT_EXPECT(same_image(got, expect, expect_bytes));
        /* Confirm same_image rejects a valid-length buffer with wrong pixels. */
        uint8_t wrong[W * H * 4u];
        memcpy(wrong, expect, expect_bytes);
        wrong[0] = (uint8_t)(wrong[0] ^ 0x40u);
        OT_EXPECT(first_mismatch(got, wrong, expect_bytes) == 0);
    }

    optics_gfx_image_release(imported);
    destroy_producer_batch(pdev, &batch);
    optics_gfx_device_release(producer);
}

static bool on_lavapipe(optics_gfx_device *d) {
    VkPhysicalDeviceDriverProperties driver_props = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES,
    };
    VkPhysicalDeviceProperties2 dev_props = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
        .pNext = &driver_props,
    };
    vkGetPhysicalDeviceProperties2(optics_gfx_device_vk_physical_device(d), &dev_props);
    return driver_props.driverID == VK_DRIVER_ID_MESA_LLVMPIPE;
}

/* Descriptor validation and rejection must work on a plain headless device,
 * including on CI kernels without external-memory or sync-file support. */
static int test_import_contracts(void) {
    const char *lvp_env = getenv("OPTICS_TEST_REQUIRE_LAVAPIPE");
    const bool require_lavapipe = lvp_env && strcmp(lvp_env, "1") == 0;

    /* Planar formats exist only as imports: no other path may translate or
     * create them. */
    OT_EXPECT(optics_gfx_format_to_vk(OPTICS_GFX_FORMAT_NV12) == VK_FORMAT_UNDEFINED);
    OT_EXPECT(optics_gfx_format_to_vk(OPTICS_GFX_FORMAT_P010) == VK_FORMAT_UNDEFINED);

    optics_gfx_device *d = optics_gfx_test_make_headless_device();
    if (!d) {
        OT_REQUIRE(!require_lavapipe);
        OT_SKIP("no headless Vulkan device");
    }
    const bool is_lavapipe = on_lavapipe(d);
    if (require_lavapipe)
        OT_REQUIRE(is_lavapipe);

    /* On Lavapipe, prove the disjoint rejection guard fires before any
     * Vulkan allocation or /dev/udmabuf dependency, preserving every caller fd
     * (planes and optional acquire sync fd). Runs even on GPU-less CI runners
     * that lack /dev/udmabuf. */
    if (is_lavapipe) {
        int m0 = memfd_create("optics-lvp-y", MFD_CLOEXEC);
        int m1 = memfd_create("optics-lvp-uv", MFD_CLOEXEC);
        int msync = memfd_create("optics-lvp-sync", MFD_CLOEXEC);
        OT_REQUIRE(m0 >= 0 && m1 >= 0 && msync >= 0);
        optics_gfx_dmabuf_image_desc disjoint_guard = OPTICS_GFX_DMABUF_IMAGE_DESC_INIT;
        disjoint_guard.width = W;
        disjoint_guard.height = H;
        disjoint_guard.format = OPTICS_GFX_FORMAT_NV12;
        disjoint_guard.modifier = DRM_FORMAT_MOD_LINEAR;
        disjoint_guard.plane_count = 2;
        disjoint_guard.planes[0] = (optics_gfx_dmabuf_plane){.fd = m0, .offset = 0, .stride = W};
        disjoint_guard.planes[1] = (optics_gfx_dmabuf_plane){.fd = m1, .offset = 0, .stride = W};
        disjoint_guard.has_acquire_sync_fd = true;
        disjoint_guard.acquire_sync_fd = msync;
        optics_gfx_image *rejected = (optics_gfx_image *)0x1;
        OT_EXPECT(optics_gfx_image_import_dmabuf(d, &disjoint_guard, &rejected) ==
                  OPTICS_GFX_ERROR_UNSUPPORTED);
        OT_EXPECT(rejected == nullptr);
        OT_EXPECT(fd_is_open(m0) && fd_is_open(m1) && fd_is_open(msync));
        close(m0);
        close(m1);
        close(msync);
    }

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

    optics_gfx_device_release(d);
    return OT_REPORT();
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--contracts") == 0)
        return test_import_contracts();
    if (argc > 1) {
        OT_REQUIRE(strcmp(argv[1], "--producer") == 0);
        return test_producer_frame(argc, argv);
    }
    optics_gfx_device *d = optics_gfx_test_make_dmabuf_device();
    if (!d) {
        OT_REQUIRE(!require_udmabuf());
        OT_SKIP("no dma-buf capable Vulkan device");
    }

    const bool is_lavapipe = on_lavapipe(d);
    int nv12 = make_udmabuf(LUMA_BYTES + CHROMA_BYTES, fill_nv12);
    if (nv12 < 0) {
        optics_gfx_device_release(d);
        OT_REQUIRE(!require_udmabuf());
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

    /* The input fds survive a rejected colour tag so the same frame can be retried. */
    const optics_gfx_color_space invalid_space = {.primaries =
                                                      (optics_gfx_color_primaries)UINT32_MAX};
    optics_gfx_image_color_space_desc color = OPTICS_GFX_IMAGE_COLOR_SPACE_DESC_INIT;
    color.space = &invalid_space;
    desc.next = &color;
    optics_gfx_result invalid = optics_gfx_image_import_dmabuf(d, &desc, &yuv);
    desc.next = nullptr;
    if (invalid != OPTICS_GFX_ERROR_UNSUPPORTED) {
        OT_EXPECT(invalid == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(yuv == nullptr && fd_is_open(nv12));

        optics_gfx_image_ycbcr_desc rep = OPTICS_GFX_IMAGE_YCBCR_DESC_INIT;
        desc.next = &rep;
        rep.matrix = OPTICS_GFX_YCBCR_NONE;
        OT_EXPECT(optics_gfx_image_import_dmabuf(d, &desc, &yuv) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(yuv == nullptr && fd_is_open(nv12));
        rep.matrix = OPTICS_GFX_YCBCR_BT601;
        optics_gfx_image_ycbcr_desc duplicate = OPTICS_GFX_IMAGE_YCBCR_DESC_INIT;
        rep.next = &duplicate;
        OT_EXPECT(optics_gfx_image_import_dmabuf(d, &desc, &yuv) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(yuv == nullptr && fd_is_open(nv12));
        desc.next = nullptr;
    }

    optics_gfx_result ir = optics_gfx_image_import_dmabuf(d, &desc, &yuv);
    if (ir == OPTICS_GFX_ERROR_UNSUPPORTED) {
        /* The device cannot sample linear NV12: refused, fd still ours. */
        OT_EXPECT(yuv == nullptr && fd_is_open(nv12));
        close(nv12);
        optics_gfx_device_release(d);
        OT_REQUIRE(!require_udmabuf());
        OT_SKIP("device cannot import linear NV12");
    }
    OT_EXPECT(ir == OPTICS_GFX_OK && yuv != nullptr);
    /* The same fd named twice is one buffer, closed once. */
    OT_EXPECT(!fd_is_open(nv12));
    OT_EXPECT(optics_gfx_image_format(yuv) == OPTICS_GFX_FORMAT_NV12);

    uint8_t want_px[W * H * 4u];
    fill_expected_rgba(want_px);
    /* Exercise load_producer_reference on a valid 4-quadrant reference file. */
    {
        char ref_path[] = "/tmp/optics_nv12_ref_XXXXXX";
        int rfd = mkstemp(ref_path);
        OT_REQUIRE(rfd >= 0);
        OT_REQUIRE(write(rfd, want_px, sizeof want_px) == (ssize_t)sizeof want_px);
        close(rfd);
        uint8_t *loaded = load_producer_reference(ref_path, sizeof want_px);
        unlink(ref_path);
        OT_EXPECT(loaded != nullptr);
        if (loaded) {
            OT_EXPECT(memcmp(loaded, want_px, sizeof want_px) == 0);
            free(loaded);
        }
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
    OT_EXPECT(draw_and_read(surf, canvas, ref, nearest, expect, sizeof expect, nullptr));
    OT_EXPECT(draw_and_read(surf, canvas, yuv, nearest, got, sizeof got, nullptr));
    OT_EXPECT(same_image(got, expect, sizeof got));
    optics_gfx_image_release(yuv);

    optics_gfx_arena arena = {};
    OT_REQUIRE(optics_gfx_arena_init(&arena, 4096, nullptr) == OPTICS_GFX_OK);
    optics_gfx_path *pattern = nullptr;
    OT_REQUIRE(optics_gfx_path_create(&pattern, &arena) == OPTICS_GFX_OK);
    optics_gfx_path_add_rect(pattern, (optics_gfx_rect){0, 0, W, H});

    /* An explicit matrix must override the default even without RGB tags. */
    for (unsigned int variant = 0; variant < 12; ++variant) {
        const bool ten = variant >= 6u;
        const uint32_t bytes = ten ? 2u : 1u;
        optics_gfx_image_ycbcr_desc rep = OPTICS_GFX_IMAGE_YCBCR_DESC_INIT;
        rep.matrix = (optics_gfx_ycbcr_matrix)(1u + (variant / 2u) % 3u);
        rep.full_range = (variant & 1u) != 0;
        const int fd =
            make_udmabuf(bytes * (LUMA_BYTES + CHROMA_BYTES), ten ? fill_p010 : fill_nv12);
        OT_REQUIRE(fd >= 0);
        optics_gfx_dmabuf_image_desc input = desc;
        input.next = &rep;
        input.format = ten ? OPTICS_GFX_FORMAT_P010 : OPTICS_GFX_FORMAT_NV12;
        input.planes[0] = (optics_gfx_dmabuf_plane){.fd = fd, .stride = bytes * W};
        input.planes[1] =
            (optics_gfx_dmabuf_plane){.fd = fd, .offset = bytes * LUMA_BYTES, .stride = bytes * W};
        optics_gfx_image *sample = nullptr;
        const optics_gfx_result result = optics_gfx_image_import_dmabuf(d, &input, &sample);
        if (variant == 6u && result == OPTICS_GFX_ERROR_UNSUPPORTED) {
            OT_EXPECT(!sample && fd_is_open(fd));
            close(fd);
            fprintf(stderr, "P010 linear import unsupported on this device\n");
            break;
        }
        OT_REQUIRE(result == OPTICS_GFX_OK && sample);
        representation_reference(want_px, &rep, ten);
        optics_gfx_image *reference = nullptr;
        OT_REQUIRE(optics_gfx_image_create(d, &rdesc, &reference) == OPTICS_GFX_OK && reference);
        static uint8_t expected[W * H * 4u];
        OT_EXPECT(
            draw_and_read(surf, canvas, reference, nearest, expected, sizeof expected, nullptr));
        OT_EXPECT(draw_and_read(surf, canvas, sample, nearest, got, sizeof got, nullptr));
        OT_EXPECT(same_image(got, expected, sizeof got));
        OT_EXPECT(draw_and_read(surf, canvas, sample, nearest, got, sizeof got, pattern));
        OT_EXPECT(same_image(got, expected, sizeof got));
        optics_gfx_image_release(reference);
        optics_gfx_image_release(sample);
    }

    optics_gfx_arena_deinit(&arena);

    /* Two distinct fd numbers (via dup) naming the same allocation must be
     * recognized as one allocation, not misclassified as disjoint. */
    {
        int nv12_a = make_udmabuf(LUMA_BYTES + CHROMA_BYTES, fill_nv12);
        OT_REQUIRE(nv12_a >= 0);
        int nv12_b = dup(nv12_a);
        OT_REQUIRE(nv12_b >= 0 && nv12_b != nv12_a);
        optics_gfx_dmabuf_image_desc dup_desc = desc;
        dup_desc.planes[0] = (optics_gfx_dmabuf_plane){.fd = nv12_a, .offset = 0, .stride = W};
        dup_desc.planes[1] =
            (optics_gfx_dmabuf_plane){.fd = nv12_b, .offset = LUMA_BYTES, .stride = W};
        optics_gfx_image *yuv_dup = nullptr;
        OT_EXPECT(optics_gfx_image_import_dmabuf(d, &dup_desc, &yuv_dup) == OPTICS_GFX_OK &&
                  yuv_dup != nullptr);
        OT_EXPECT(!fd_is_open(nv12_a) && !fd_is_open(nv12_b));
        if (yuv_dup) {
            OT_EXPECT(draw_and_read(surf, canvas, yuv_dup, nearest, got, sizeof got, nullptr));
            OT_EXPECT(same_image(got, expect, sizeof got));
            optics_gfx_image_release(yuv_dup);
        }
    }

    test_acquire_fence(d, surf, canvas, nearest, expect, sizeof expect);

    /* Separate allocations may use a native disjoint image or independent
     * images. Either way an exclusive snapshot keeps the same ownership. */
    /* Back each plane with room for the whole image. Small allocations can
     * force an early rejection and hide bugs in per-plane binding or sampling. */
    int luma = make_udmabuf(LUMA_BYTES + CHROMA_BYTES, fill_luma);
    int chroma = make_udmabuf(LUMA_BYTES + CHROMA_BYTES, fill_chroma);
    OT_EXPECT(luma >= 0 && chroma >= 0);
    desc.planes[0] = (optics_gfx_dmabuf_plane){.fd = luma, .offset = 0, .stride = W};
    desc.planes[1] = (optics_gfx_dmabuf_plane){.fd = chroma, .offset = 0, .stride = W};
    desc.ownership = OPTICS_GFX_DMABUF_OWNERSHIP_EXCLUSIVE;
    optics_gfx_image *split = nullptr;
    optics_gfx_result sr = optics_gfx_image_import_dmabuf(d, &desc, &split);
    if (sr == OPTICS_GFX_OK) {
        OT_EXPECT(!is_lavapipe);
        OT_EXPECT(!fd_is_open(luma) && !fd_is_open(chroma));
        OT_EXPECT(draw_and_read(surf, canvas, split, nearest, got, sizeof got, nullptr));
        OT_EXPECT(same_image(got, expect, sizeof got));
        optics_gfx_image *snapshot = nullptr;
        OT_EXPECT(optics_gfx_image_snapshot(split, &snapshot) == OPTICS_GFX_OK);
        optics_gfx_image_release(split);
        if (snapshot) {
            OT_EXPECT(draw_and_read(surf, canvas, snapshot, nearest, got, sizeof got, nullptr));
            OT_EXPECT(same_image(got, expect, sizeof got));
            optics_gfx_image_release(snapshot);
        }
    } else {
        report_gfx_failure("disjoint NV12 refused", sr);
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
