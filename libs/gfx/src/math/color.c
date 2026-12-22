/*
 * Colour — packed 0xAARRGGBB, straight (unpremultiplied) sRGB.
 *
 * Keeping RGB unpremultiplied in 8-bit storage preserves full chroma precision
 * at low alpha (eliminating the R_p^2.4 / A^1.4 quantization sawtooth that
 * 8-bit premultiplied sRGB produces when unpremultiplied in shaders).
 * to_linear decodes straight sRGB and premultiplies in linear light for the
 * RGBA16F working space; from_linear performs the inverse.
 */
#include <math.h>
#include <optics/gfx/math.h>

optics_gfx_color optics_gfx_color_rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

void optics_gfx_color_unpack(optics_gfx_color c, uint8_t *r, uint8_t *g, uint8_t *b, uint8_t *a) {
    if (a)
        *a = (uint8_t)((c >> 24) & 0xFF);
    if (r)
        *r = (uint8_t)((c >> 16) & 0xFF);
    if (g)
        *g = (uint8_t)((c >> 8) & 0xFF);
    if (b)
        *b = (uint8_t)(c & 0xFF);
}

static float srgb_to_linear(float c) {
    return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f);
}

static float linear_to_srgb(float c) {
    if (c <= 0.0f)
        return 0.0f;
    if (c >= 1.0f)
        return 1.0f;
    return c <= 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1.0f / 2.4f) - 0.055f;
}

optics_gfx_vec4 optics_gfx_color_to_linear(optics_gfx_color c) {
    uint8_t r, g, b, a;
    optics_gfx_color_unpack(c, &r, &g, &b, &a);
    float af = (float)a / 255.0f;
    return (optics_gfx_vec4){
        srgb_to_linear((float)r / 255.0f) * af,
        srgb_to_linear((float)g / 255.0f) * af,
        srgb_to_linear((float)b / 255.0f) * af,
        af,
    };
}

static uint8_t clamp_u8(float f) {
    if (f <= 0.0f)
        return 0;
    if (f >= 1.0f)
        return 255;
    return (uint8_t)lrintf(f * 255.0f);
}

optics_gfx_color optics_gfx_color_from_linear(optics_gfx_vec4 linear) {
    uint8_t a = clamp_u8(linear.w);
    if (a == 0)
        return 0;
    float inv_a = 1.0f / linear.w;
    uint8_t r = clamp_u8(linear_to_srgb(linear.x * inv_a));
    uint8_t g = clamp_u8(linear_to_srgb(linear.y * inv_a));
    uint8_t b = clamp_u8(linear_to_srgb(linear.z * inv_a));
    return optics_gfx_color_rgba(r, g, b, a);
}
