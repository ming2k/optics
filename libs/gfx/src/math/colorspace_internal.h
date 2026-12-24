/* Shared CPU color transforms. Never installed. */
#ifndef OPTICS_GFX_COLORSPACE_INTERNAL_H
#define OPTICS_GFX_COLORSPACE_INTERNAL_H

#include <math.h>
#include <optics/gfx/math.h>

static inline float optics_gfx_srgb_encode(float l) {
    if (l <= 0.0f)
        return 0.0f;
    if (l >= 1.0f)
        return 1.0f;
    return l <= 0.0031308f ? l * 12.92f : 1.055f * powf(l, 1.0f / 2.4f) - 0.055f;
}

/* Bradford adaptation matrix mapping src_white to dst_white (XYZ). */
optics_gfx_mat3 optics_gfx_colorspace_adapt_xyz(optics_gfx_vec3 src_white,
                                                optics_gfx_vec3 dst_white);

/* RGB -> XYZ matrix for a valid color space (chromaticity-derived). */
optics_gfx_mat3 optics_gfx_colorspace_rgb_to_xyz(optics_gfx_color_space cs);

#endif /* OPTICS_GFX_COLORSPACE_INTERNAL_H */
