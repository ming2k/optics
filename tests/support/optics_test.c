/*
 * optics_test.c — process accounting for the shared test harness.
 *
 * One static definition per test executable (each binary links this static
 * library once). No global heap use: counters and the skip reason are plain
 * process state.
 */
#include "optics_test.h"

#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static atomic_int g_checks;
static atomic_int g_failures;
static bool g_skipped;
static char g_skip_reason[512];

void optics_test_check(void) {
    atomic_fetch_add_explicit(&g_checks, 1, memory_order_relaxed);
}

void optics_test_fail(const char *file, int line, const char *expression, const char *format, ...) {
    atomic_fetch_add_explicit(&g_checks, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&g_failures, 1, memory_order_relaxed);
    fprintf(stderr, "FAIL %s:%d", file, line);
    if (expression)
        fprintf(stderr, ": %s", expression);
    if (format) {
        fputc(':', stderr);
        va_list args;
        va_start(args, format);
        vfprintf(stderr, format, args);
        va_end(args);
    }
    fputc('\n', stderr);
}

void optics_test_fail_near(const char *file, int line, const char *a_text, double a,
                           const char *b_text, double b, double epsilon) {
    atomic_fetch_add_explicit(&g_checks, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&g_failures, 1, memory_order_relaxed);
    fprintf(stderr, "FAIL %s:%d: %s (%.9g) ~= %s (%.9g) epsilon=%.9g\n", file, line, a_text, a,
            b_text, b, epsilon);
}

void optics_test_fail_str(const char *file, int line, const char *actual_text, const char *actual,
                          const char *expected_text, const char *expected) {
    atomic_fetch_add_explicit(&g_checks, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&g_failures, 1, memory_order_relaxed);
    fprintf(stderr, "FAIL %s:%d: %s == %s (\"%s\" vs \"%s\")\n", file, line, actual_text,
            expected_text, actual ? actual : "(null)", expected ? expected : "(null)");
}

void optics_test_fail_mem(const char *file, int line, const char *actual_text, const void *actual,
                          const char *expected_text, const void *expected, size_t size,
                          size_t differ_at) {
    atomic_fetch_add_explicit(&g_checks, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&g_failures, 1, memory_order_relaxed);
    if (!actual || !expected) {
        fprintf(stderr, "FAIL %s:%d: %s == %s (null buffer, size=%zu)\n", file, line, actual_text,
                expected_text, size);
        return;
    }
    size_t at = differ_at < size ? differ_at : size - (size > 0 ? 1u : 0u);
    const uint8_t *a = (const uint8_t *)actual;
    const uint8_t *b = (const uint8_t *)expected;
    if (size == 0)
        fprintf(stderr, "FAIL %s:%d: %s == %s (zero-length buffers)\n", file, line, actual_text,
                expected_text);
    else
        fprintf(stderr, "FAIL %s:%d: %s == %s (first difference at byte %zu: 0x%02x vs 0x%02x)\n",
                file, line, actual_text, expected_text, at, a[at], b[at]);
}

void optics_test_setenv(const char *name, const char *value) {
#if defined(_WIN32)
    (void)_putenv_s(name, value ? value : ""); /* "" removes it on Windows */
#else
    if (value)
        (void)setenv(name, value, 1);
    else
        (void)unsetenv(name);
#endif
}

void optics_test_require_conforms(const char *file) {
    const char *req = getenv("OPTICS_TEST_REQUIRE_CONFORMS");
    if (!req || !req[0] || strcmp(req, "0") == 0) {
        optics_test_skip("real-window conformance is opt-in; set OPTICS_TEST_REQUIRE_CONFORMS=1");
        exit(optics_test_report(file));
    }
#if defined(__linux__)
    const char *wl = getenv("WAYLAND_DISPLAY");
    if (!wl || !wl[0]) {
        fprintf(stderr, "FAIL %s: WAYLAND_DISPLAY is unset under OPTICS_TEST_REQUIRE_CONFORMS=1\n",
                file);
        exit(1);
    }
#endif
}

void optics_test_skip(const char *reason) {
    g_skipped = true;
    snprintf(g_skip_reason, sizeof g_skip_reason, "%s", reason ? reason : "unspecified");
}

int optics_test_report(const char *file) {
    const int checks = atomic_load_explicit(&g_checks, memory_order_relaxed);
    const int failures = atomic_load_explicit(&g_failures, memory_order_relaxed);
    if (failures == 0 && g_skipped) {
        const char *required = getenv("OPTICS_TEST_REQUIRE_ALL");
        if (required && strcmp(required, "1") == 0) {
            fprintf(stderr, "FAIL %s: required test skipped: %s\n", file, g_skip_reason);
            return EXIT_FAILURE;
        }
        fprintf(stderr, "SKIP %s: %s\n", file, g_skip_reason);
        return 77;
    }
    fprintf(stderr, "%s: %d/%d checks passed%s\n", file, checks - failures, checks,
            g_skipped ? " (with skipped checks)" : "");
    return failures ? 1 : 0;
}

int optics_test_checks(void) {
    return atomic_load_explicit(&g_checks, memory_order_relaxed);
}

int optics_test_failures(void) {
    return atomic_load_explicit(&g_failures, memory_order_relaxed);
}

bool optics_test_skipped(void) {
    return g_skipped;
}
