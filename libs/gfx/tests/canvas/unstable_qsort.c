/* unstable_qsort.c — a qsort that orders equal keys unlike glibc.
 *
 * The C standard leaves the relative order of equal elements unspecified, and
 * libcs differ: glibc's qsort is a stable merge sort, MSVCRT's and Apple's are
 * not. test_canvas_cpu_unstable_sort builds this file with
 * -Doptics_test_unstable_qsort=qsort, so it defines `qsort` and, on ELF,
 * interposes libc's for the whole process, liboptics_gfx included. Code that
 * only works with a stable qsort then fails on Linux too (ADR-0202).
 *
 * Heapsort: unstable by construction, and simple enough to be obviously a
 * correct sort.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

void optics_test_unstable_qsort(void *base, size_t n, size_t size,
                                int (*cmp)(const void *, const void *));

static void swap_bytes(unsigned char *a, unsigned char *b, size_t size) {
    for (size_t i = 0; i < size; ++i) {
        const unsigned char t = a[i];
        a[i] = b[i];
        b[i] = t;
    }
}

static void sift_down(unsigned char *base, size_t root, size_t end, size_t size,
                      int (*cmp)(const void *, const void *)) {
    while (2 * root + 1 <= end) {
        size_t child = 2 * root + 1;
        size_t top = root;
        if (cmp(base + top * size, base + child * size) < 0)
            top = child;
        if (child + 1 <= end && cmp(base + top * size, base + (child + 1) * size) < 0)
            top = child + 1;
        if (top == root)
            return;
        swap_bytes(base + root * size, base + top * size, size);
        root = top;
    }
}

void optics_test_unstable_qsort(void *base_, size_t n, size_t size,
                                int (*cmp)(const void *, const void *)) {
    unsigned char *base = base_;
    if (n < 2)
        return;
    for (size_t start = (n - 2) / 2 + 1; start-- > 0;)
        sift_down(base, start, n - 1, size, cmp);
    for (size_t end = n - 1; end > 0; --end) {
        swap_bytes(base, base + end * size, size);
        sift_down(base, 0, end - 1, size, cmp);
    }
}
