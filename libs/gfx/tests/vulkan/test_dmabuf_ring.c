/* A cache entry belongs to a physical allocation, never to a frame number.
 * Keep caller-owned handles live across resize so the kernel cannot reuse
 * their inode numbers for the replacement ring. */
#include "gfx_test.h"
#include "optics_test.h"
#include <optics/gfx.h>
#include <optics/gfx/dmabuf.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

static int export_frame(optics_gfx_surface *surface) {
    optics_gfx_frame *frame = nullptr;
    if (optics_gfx_surface_begin_frame(surface, nullptr, &frame) != OPTICS_GFX_OK ||
        optics_gfx_frame_submit(frame) != OPTICS_GFX_OK ||
        optics_gfx_frame_present(frame) != OPTICS_GFX_OK)
        return -1;
    int memory = -1, sync = -1;
    optics_gfx_surface_dmabuf_lease *lease = nullptr;
    if (optics_gfx_surface_export_dmabuf_explicit(surface, &memory, &sync, &lease) != OPTICS_GFX_OK)
        return -1;
    OT_EXPECT(lease != nullptr);
    OT_EXPECT(sync >= 0 && fcntl(sync, F_GETFD) >= 0);
    OT_EXPECT(optics_gfx_surface_resize(surface, 64, 64) == OPTICS_GFX_ERROR_BUSY);
    if (sync >= 0)
        close(sync);
    optics_gfx_surface_dmabuf_lease_release(lease);
    return memory;
}

int main(void) {
    optics_gfx_device *d = optics_gfx_test_make_dmabuf_device();
    if (!d || !optics_gfx_dmabuf_sync_supported(d)) {
        if (d)
            optics_gfx_device_release(d);
        OT_SKIP("explicit dma-buf synchronization unavailable");
    }
    optics_gfx_surface_desc desc = OPTICS_GFX_SURFACE_DESC_INIT;
    desc.width = desc.height = 32;
    optics_gfx_surface *s = nullptr;
    if (optics_gfx_surface_create(d, &desc, &s) != OPTICS_GFX_OK ||
        !optics_gfx_surface_exportable(s)) {
        if (s)
            optics_gfx_surface_release(s);
        optics_gfx_device_release(d);
        OT_SKIP("exportable image unavailable");
    }
    optics_gfx_surface_info info = {};
    optics_gfx_surface_get_info(s, &info);
    OT_REQUIRE(info.image_count > 0 && info.image_count <= OPTICS_GFX_MAX_FRAMES_IN_FLIGHT);
    int held[OPTICS_GFX_MAX_FRAMES_IN_FLIGHT];
    for (uint32_t i = 0; i < OPTICS_GFX_MAX_FRAMES_IN_FLIGHT; ++i)
        held[i] = -1;
    struct stat original[OPTICS_GFX_MAX_FRAMES_IN_FLIGHT] = {};
    for (uint32_t i = 0; i < info.image_count; ++i) {
        held[i] = export_frame(s);
        OT_REQUIRE(held[i] >= 0);
        OT_EXPECT(fstat(held[i], &original[i]) == 0);
    }
    for (uint32_t i = 0; i < info.image_count; ++i) {
        int fd = export_frame(s);
        OT_REQUIRE(fd >= 0);
        struct stat current = {};
        OT_EXPECT(fd != held[i] && fstat(fd, &current) == 0);
        OT_EXPECT(current.st_ino == original[i].st_ino);
        OT_EXPECT(fcntl(fd, F_GETFD) == FD_CLOEXEC);
        OT_EXPECT(close(fd) == 0);
    }
    OT_EXPECT(optics_gfx_surface_resize(s, 64, 64) == OPTICS_GFX_OK);
    int next = export_frame(s);
    OT_REQUIRE(next >= 0);
    struct stat resized = {};
    OT_EXPECT(fstat(next, &resized) == 0);
    optics_gfx_surface_release(s);
    for (uint32_t i = 0; i < info.image_count; ++i) {
        OT_EXPECT(resized.st_ino != original[i].st_ino);
        OT_EXPECT(close(held[i]) == 0);
    }
    OT_EXPECT(close(next) == 0);
    optics_gfx_device_release(d);
    return OT_REPORT();
}
