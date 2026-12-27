/* Shared real Linux DMA-BUF producer for RGB and planar import tests. */
#ifndef OPTICS_TEST_DMABUF_FIXTURE_H
#define OPTICS_TEST_DMABUF_FIXTURE_H

#include <fcntl.h>
#include <linux/udmabuf.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

static bool require_udmabuf(void) {
    const char *value = getenv("OPTICS_TEST_REQUIRE_UDMABUF");
    return value && strcmp(value, "1") == 0;
}

static bool fd_is_open(int fd) {
    return fd >= 0 && fcntl(fd, F_GETFD) != -1;
}

/* A dma-buf of `bytes` (page-rounded) filled by `fill`. -1 when udmabuf is
 * unavailable. */
static int make_udmabuf(size_t bytes, void (*fill)(uint8_t *, size_t)) {
    const long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0 || bytes == 0 || bytes > SIZE_MAX - ((size_t)page_size - 1u))
        return -1;
    const size_t page = (size_t)page_size;
    const size_t size = (bytes + page - 1u) / page * page;
    int dev = open("/dev/udmabuf", O_RDWR | O_CLOEXEC);
    if (dev < 0)
        return -1;
    int mem = memfd_create("optics-test", MFD_CLOEXEC | MFD_ALLOW_SEALING);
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

static void fill_zero(uint8_t *p, size_t n) {
    memset(p, 0, n);
}
#endif
