/*
 * ICC parser tests (ADR-0070), profiles synthesized via icc_testkit.h:
 *
 *   - matrix + sRGB-parametric-TRC profile extracts exactly onto
 *     OPTICS_GFX_COLOR_SPACE_SRGB;
 *   - matrix + gamma-TRC profile extracts BT.709 + OPTICS_GFX_TRANSFER_GAMMA;
 *   - a table-TRC matrix profile falls to the LUT bake;
 *   - an mft1 LUT profile bakes a LUT (parametric query declines);
 *   - malformed inputs fail with the right error codes.
 *
 * Image color-space snapshot/COW is device-bound and lives in
 * libs/gfx/tests/color/test_color_management.c; this file stays device-free
 * by construction so the unit suite has no Vulkan dependency.
 */
#include "icc_testkit.h"
#include "optics_test.h"
#include <optics/gfx.h>

#include <string.h>

static bool feq(float a, float b, float eps) {
    float d = a - b;
    if (d < 0)
        d = -d;
    return d <= eps;
}

int main(void) {
    uint8_t profile[16384];
    uint8_t data[8192];
    icc_tag_def defs[8];
    size_t dlen = 0;

    /* --- 1. matrix + sRGB parametric TRC -> OPTICS_GFX_COLOR_SPACE_SRGB --- */
    {
        uint32_t n = icc_build_matrix_tags(data, defs, 0, &dlen);
        size_t size = icc_build_profile(profile, "mntr", "XYZ ", data, dlen, defs, n);
        optics_gfx_icc_profile *p = nullptr;
        OT_EXPECT(optics_gfx_icc_profile_create(profile, size, &p) == OPTICS_GFX_OK);
        optics_gfx_color_space cs;
        OT_EXPECT(optics_gfx_icc_profile_color_space(p, &cs));
        OT_EXPECT(
            optics_gfx_color_space_equal(cs, (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_SRGB));
        optics_gfx_icc_profile_release(p);
    }

    /* --- 2. matrix + gamma 2.2 TRC -> BT709 + GAMMA --- */
    {
        uint32_t n = icc_build_matrix_tags(data, defs, 1, &dlen);
        size_t size = icc_build_profile(profile, "mntr", "XYZ ", data, dlen, defs, n);
        optics_gfx_icc_profile *p = nullptr;
        OT_EXPECT(optics_gfx_icc_profile_create(profile, size, &p) == OPTICS_GFX_OK);
        optics_gfx_color_space cs;
        OT_EXPECT(optics_gfx_icc_profile_color_space(p, &cs));
        OT_EXPECT(cs.primaries == OPTICS_GFX_PRIMARIES_BT709);
        OT_EXPECT(cs.transfer == OPTICS_GFX_TRANSFER_GAMMA);
        OT_EXPECT(feq(cs.gamma, 2.19921875f, 1e-4f));
        optics_gfx_icc_profile_release(p);
    }

    /* --- 3. table TRC -> not parametric (LUT bake path) --- */
    {
        uint32_t n = icc_build_matrix_tags(data, defs, 2, &dlen);
        size_t size = icc_build_profile(profile, "mntr", "XYZ ", data, dlen, defs, n);
        optics_gfx_icc_profile *p = nullptr;
        OT_EXPECT(optics_gfx_icc_profile_create(profile, size, &p) == OPTICS_GFX_OK);
        optics_gfx_color_space cs;
        OT_EXPECT(!optics_gfx_icc_profile_color_space(p, &cs));
        optics_gfx_icc_profile_release(p);
    }

    /* --- 4. mft1 constant-white CLUT -> LUT, not parametric --- */
    {
        size_t len = icc_build_mft1_constant_white(data, &defs[0]);
        size_t size = icc_build_profile(profile, "mntr", "XYZ ", data, len, defs, 1);
        optics_gfx_icc_profile *p = nullptr;
        OT_EXPECT(optics_gfx_icc_profile_create(profile, size, &p) == OPTICS_GFX_OK);
        optics_gfx_color_space cs;
        OT_EXPECT(!optics_gfx_icc_profile_color_space(p, &cs));
        optics_gfx_icc_profile_release(p);
    }

    /* --- 5. malformed inputs --- */
    {
        optics_gfx_icc_profile *p = nullptr;
        OT_EXPECT(optics_gfx_icc_profile_create(nullptr, 0, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(optics_gfx_icc_profile_create(profile, 64, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        uint8_t bad_sig[256];
        memset(bad_sig, 0, sizeof(bad_sig));
        OT_EXPECT(optics_gfx_icc_profile_create(bad_sig, sizeof(bad_sig), &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        /* Wrong device class (printer) -> UNSUPPORTED. */
        uint32_t n = icc_build_matrix_tags(data, defs, 0, &dlen);
        size_t size = icc_build_profile(profile, "prtr", "XYZ ", data, dlen, defs, n);
        OT_EXPECT(optics_gfx_icc_profile_create(profile, size, &p) == OPTICS_GFX_ERROR_UNSUPPORTED);
        /* Truncated: declared size exceeds the buffer. */
        size = icc_build_profile(profile, "mntr", "XYZ ", data, dlen, defs, n);
        OT_EXPECT(optics_gfx_icc_profile_create(profile, size / 2, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    }

    /* --- 6. 'chad' = Bradford D65->D50: extraction still lands on sRGB --- */
    {
        uint32_t n = icc_build_matrix_tags_ex(data, defs, 0, ICC_CHAD_BRADFORD_D65_D50, &dlen);
        size_t size = icc_build_profile(profile, "mntr", "XYZ ", data, dlen, defs, n);
        optics_gfx_icc_profile *p = nullptr;
        OT_EXPECT(optics_gfx_icc_profile_create(profile, size, &p) == OPTICS_GFX_OK);
        optics_gfx_color_space cs;
        OT_EXPECT(optics_gfx_icc_profile_color_space(p, &cs));
        OT_EXPECT(
            optics_gfx_color_space_equal(cs, (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_SRGB));
        optics_gfx_icc_profile_release(p);
    }

    /* --- 7. a non-Bradford 'chad' is actually applied --- */
    {
        /* A bogus adaptation (diag 0.8/1.0/0.9) shifts the recovered
         * primaries off BT.709 — proof the tag is read, not ignored.
         * The profile still parses; extraction just no longer matches a
         * named primary set. */
        static const double weird_chad[9] = {0.8, 0, 0, 0, 1.0, 0, 0, 0, 0.9};
        uint32_t n = icc_build_matrix_tags_ex(data, defs, 0, weird_chad, &dlen);
        size_t size = icc_build_profile(profile, "mntr", "XYZ ", data, dlen, defs, n);
        optics_gfx_icc_profile *p = nullptr;
        OT_EXPECT(optics_gfx_icc_profile_create(profile, size, &p) == OPTICS_GFX_OK);
        optics_gfx_color_space cs;
        if (optics_gfx_icc_profile_color_space(p, &cs))
            OT_EXPECT(cs.primaries == OPTICS_GFX_PRIMARIES_CUSTOM);
        optics_gfx_icc_profile_release(p);
    }

    /* --- 8. degenerate parametric TRC (a == 0) parses without inf/NaN --- */
    {
        uint32_t n = icc_build_matrix_tags(data, defs, 3, &dlen);
        size_t size = icc_build_profile(profile, "mntr", "XYZ ", data, dlen, defs, n);
        optics_gfx_icc_profile *p = nullptr;
        OT_EXPECT(optics_gfx_icc_profile_create(profile, size, &p) == OPTICS_GFX_OK);
        /* para type 1 is outside the extraction set -> LUT bake. */
        optics_gfx_color_space cs;
        OT_EXPECT(!optics_gfx_icc_profile_color_space(p, &cs));
        optics_gfx_icc_profile_release(p);
    }

    /* --- 9. mAB channel validation --- */
    {
        size_t len = icc_build_mab_identity(data, &defs[0], 3, 3);
        size_t size = icc_build_profile(profile, "mntr", "XYZ ", data, len, defs, 1);
        optics_gfx_icc_profile *p = nullptr;
        OT_EXPECT(optics_gfx_icc_profile_create(profile, size, &p) == OPTICS_GFX_OK);
        optics_gfx_icc_profile_release(p);

        /* 4-channel input/output is not an RGB profile gfx can consume. */
        len = icc_build_mab_identity(data, &defs[0], 4, 3);
        size = icc_build_profile(profile, "mntr", "XYZ ", data, len, defs, 1);
        p = nullptr;
        OT_EXPECT(optics_gfx_icc_profile_create(profile, size, &p) == OPTICS_GFX_ERROR_UNSUPPORTED);

        len = icc_build_mab_identity(data, &defs[0], 3, 4);
        size = icc_build_profile(profile, "mntr", "XYZ ", data, len, defs, 1);
        p = nullptr;
        OT_EXPECT(optics_gfx_icc_profile_create(profile, size, &p) == OPTICS_GFX_ERROR_UNSUPPORTED);
    }

    /* --- 10. v2 / v4 Lab PCS mft2 profiles both parse and bake --- */
    {
        size_t len = icc_build_mft2_constant_lab(data, &defs[0], 50.0, 0.0, 0.0, true);
        size_t size = icc_build_profile(profile, "mntr", "Lab ", data, len, defs, 1);
        profile[8] = 0x02; /* ICC v2 */
        optics_gfx_icc_profile *v2 = nullptr;
        OT_EXPECT(optics_gfx_icc_profile_create(profile, size, &v2) == OPTICS_GFX_OK);
        optics_gfx_color_space cs;
        OT_EXPECT(!optics_gfx_icc_profile_color_space(v2, &cs));

        len = icc_build_mft2_constant_lab(data, &defs[0], 50.0, 0.0, 0.0, false);
        size = icc_build_profile(profile, "mntr", "Lab ", data, len, defs, 1);
        optics_gfx_icc_profile *v4 = nullptr;
        OT_EXPECT(optics_gfx_icc_profile_create(profile, size, &v4) == OPTICS_GFX_OK);
        OT_EXPECT(!optics_gfx_icc_profile_color_space(v4, &cs));
        optics_gfx_icc_profile_release(v2);
        optics_gfx_icc_profile_release(v4);
    }

    /* --- 11. Malformed mAB offset wraparound & oversized CLUT grid DoS guard --- */
    {
        /* Wrapping clut_off near UINT32_MAX must be rejected without OOB read. */
        size_t len = icc_build_mab_identity(data, &defs[0], 3, 3);
        /* Patch clut_off (tag offset 24) to 0xFFFFFFF8u. */
        data[24] = 0xFF;
        data[25] = 0xFF;
        data[26] = 0xFF;
        data[27] = 0xF8;
        size_t size = icc_build_profile(profile, "mntr", "XYZ ", data, len, defs, 1);
        optics_gfx_icc_profile *p = nullptr;
        OT_EXPECT(optics_gfx_icc_profile_create(profile, size, &p) == OPTICS_GFX_ERROR_UNSUPPORTED);
        OT_EXPECT(p == nullptr);

        /* Wrapping matrix_off (tag offset 16) to 0xFFFFFFF0u must be rejected. */
        len = icc_build_mab_identity(data, &defs[0], 3, 3);
        data[16] = 0xFF;
        data[17] = 0xFF;
        data[18] = 0xFF;
        data[19] = 0xF0;
        size = icc_build_profile(profile, "mntr", "XYZ ", data, len, defs, 1);
        OT_EXPECT(optics_gfx_icc_profile_create(profile, size, &p) == OPTICS_GFX_ERROR_UNSUPPORTED);
        OT_EXPECT(p == nullptr);

        /* Oversized mft1 grid (255) in a tiny tag must be rejected before allocation. */
        len = icc_build_mft1_constant_white(data, &defs[0]);
        data[10] = 255; /* grid = 255 -> 255^3 * 3 bytes far exceeds tag size */
        size = icc_build_profile(profile, "mntr", "XYZ ", data, len, defs, 1);
        OT_EXPECT(optics_gfx_icc_profile_create(profile, size, &p) == OPTICS_GFX_ERROR_UNSUPPORTED);
        OT_EXPECT(p == nullptr);
    }

    return OT_REPORT();
}
