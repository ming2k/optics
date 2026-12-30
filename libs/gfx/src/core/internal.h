#ifndef OPTICS_GFX_CORE_INTERNAL_H
#define OPTICS_GFX_CORE_INTERNAL_H

#include <optics/gfx/core.h>

/* A valid presentation format can still be unavailable on a given driver. */
[[nodiscard]] static inline bool optics_gfx_is_offscreen_format(optics_gfx_format format) {
    return format == OPTICS_GFX_FORMAT_RGBA8_UNORM || format == OPTICS_GFX_FORMAT_BGRA8_UNORM ||
           format == OPTICS_GFX_FORMAT_RGB10A2_UNORM || format == OPTICS_GFX_FORMAT_RGBA16_SFLOAT;
}

/* Set the structured error info for this thread. Pass __func__ /
 * __FILE__ / __LINE__ at the call site. message and backend_code may
 * be NULL / 0.
 *
 * The message pointer is *borrowed* for the lifetime of the thread-local
 * slot: it must be a string literal or otherwise outlive the next failure.
 * Anything formatted must go through OPTICS_GFX_FAILF, which renders into the
 * slot's own buffer instead of a caller stack frame — a `char buf[192]`
 * handed to optics_gfx_set_last_error dangles the moment the function returns,
 * and the slot is exactly what optics_gfx_get_last_error is read from later.
 *
 * Defined in src/core/result.c. */
void optics_gfx_set_last_error(optics_gfx_result code, const char *function, const char *file,
                               int line, const char *message, int32_t backend_code);

/* Not exported: gnu_symbol_visibility is hidden, so this stays internal. */
void optics_gfx_set_last_errorf(optics_gfx_result code, const char *function, const char *file,
                                int line, int32_t backend_code, const char *fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 6, 7)))
#endif
    ;

#define OPTICS_GFX_FAIL(code, msg)                                                                 \
    do {                                                                                           \
        optics_gfx_set_last_error((code), __func__, __FILE__, __LINE__, (msg), 0);                 \
    } while (0)

#define OPTICS_GFX_FAIL_VK(code, msg, vk)                                                          \
    do {                                                                                           \
        optics_gfx_set_last_error((code), __func__, __FILE__, __LINE__, (msg), (int32_t)(vk));     \
    } while (0)

/* OPTICS_GFX_FAIL for a composed message. Use whenever the diagnostic needs
 * values spliced in; the text is copied into the error slot, not borrowed. */
#define OPTICS_GFX_FAILF(code, ...)                                                                \
    do {                                                                                           \
        optics_gfx_set_last_errorf((code), __func__, __FILE__, __LINE__, 0, __VA_ARGS__);          \
    } while (0)

/* Allocator helpers — routed through device->allocator if set, else
 * libc. optics_gfx_internal_alloc always returns zeroed memory regardless
 * of allocator origin. */
void *optics_gfx_internal_alloc(optics_gfx_device *d, size_t bytes);
void optics_gfx_internal_free(optics_gfx_device *d, void *ptr);

/* ADR-0070: the profile's baked 65³ working-space LUT (R-fastest),
 * or NULL when the profile is parametric-only. */
const float *optics_gfx_icc_profile_lut(const optics_gfx_icc_profile *p, uint32_t *out_size);

#endif /* OPTICS_GFX_CORE_INTERNAL_H */
