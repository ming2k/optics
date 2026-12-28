/*
 * text_lifecycle — the public contract that does not need a font.
 *
 * Version accessors, retain/release, scale and default-family policy,
 * compaction, and null tolerance. These are exactly the edges a binding or a
 * host touches before it can shape a single run, so they must not depend on
 * Fontconfig, FreeType or a Vulkan device.
 */

#include "optics_test.h"

#include <optics/gfx/canvas.h>
#include <optics/text.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void put_u16_be(uint8_t *dst, uint16_t v) {
    dst[0] = (uint8_t)(v >> 8);
    dst[1] = (uint8_t)(v & 0xFFu);
}

static void put_i16_be(uint8_t *dst, int16_t v) {
    put_u16_be(dst, (uint16_t)v);
}

static void put_u32_be(uint8_t *dst, uint32_t v) {
    dst[0] = (uint8_t)(v >> 24);
    dst[1] = (uint8_t)((v >> 16) & 0xFFu);
    dst[2] = (uint8_t)((v >> 8) & 0xFFu);
    dst[3] = (uint8_t)(v & 0xFFu);
}

/* Build a minimal self-contained TrueType font (1000 upem) covering exactly one
 * BMP codepoint with a filled rectangular glyph and `advance` advance width.
 * Keeps custom-font fallback and unregistration proofs 100% deterministic with
 * zero dependence on host-installed fonts. */
static uint8_t *build_synth_ttf(uint16_t cp, uint16_t advance, size_t *out_size) {
    uint8_t os2[78] = {};
    put_i16_be(os2 + 2, (int16_t)advance);
    put_u16_be(os2 + 4, 400u);
    put_u16_be(os2 + 6, 5u);
    memcpy(os2 + 58, "OPT ", 4);
    put_u16_be(os2 + 62, 0x0040u);
    put_u16_be(os2 + 64, cp);
    put_u16_be(os2 + 66, cp);
    put_i16_be(os2 + 68, 800);
    put_i16_be(os2 + 70, -200);
    put_u16_be(os2 + 74, 800u);
    put_u16_be(os2 + 76, 200u);

    uint8_t cmap[44] = {};
    put_u16_be(cmap + 2, 1u);
    put_u16_be(cmap + 4, 3u);
    put_u16_be(cmap + 6, 1u);
    put_u32_be(cmap + 8, 12u);
    put_u16_be(cmap + 12, 4u);
    put_u16_be(cmap + 14, 32u);
    put_u16_be(cmap + 18, 4u);
    put_u16_be(cmap + 20, 4u);
    put_u16_be(cmap + 22, 1u);
    put_u16_be(cmap + 26, cp);
    put_u16_be(cmap + 28, 0xFFFFu);
    put_u16_be(cmap + 32, cp);
    put_u16_be(cmap + 34, 0xFFFFu);
    put_i16_be(cmap + 36, (int16_t)(1 - (int32_t)cp));
    put_i16_be(cmap + 38, 1);

    uint8_t glyf[34] = {};
    put_i16_be(glyf + 0, 1);
    put_i16_be(glyf + 6, (int16_t)advance);
    put_i16_be(glyf + 8, 700);
    put_u16_be(glyf + 10, 3u);
    glyf[14] = 0x01u;
    glyf[15] = 0x01u;
    glyf[16] = 0x01u;
    glyf[17] = 0x01u;
    put_i16_be(glyf + 20, (int16_t)advance);
    put_i16_be(glyf + 24, (int16_t)(-(int32_t)advance));
    put_i16_be(glyf + 30, 700);

    uint8_t head[54] = {};
    put_u32_be(head + 0, 0x00010000u);
    put_u32_be(head + 4, 0x00010000u);
    put_u32_be(head + 12, 0x5F0F3CF5u);
    put_u16_be(head + 16, 0x000Bu);
    put_u16_be(head + 18, 1000u);
    put_i16_be(head + 38, -200);
    put_i16_be(head + 40, (int16_t)advance);
    put_i16_be(head + 42, 800);
    put_u16_be(head + 46, 8u);
    put_i16_be(head + 48, 2);

    uint8_t hhea[36] = {};
    put_u32_be(hhea + 0, 0x00010000u);
    put_i16_be(hhea + 4, 800);
    put_i16_be(hhea + 6, -200);
    put_u16_be(hhea + 10, advance);
    put_i16_be(hhea + 16, (int16_t)advance);
    put_i16_be(hhea + 18, 1);
    put_u16_be(hhea + 34, 2u);

    uint8_t hmtx[8] = {};
    put_u16_be(hmtx + 0, 600u);
    put_u16_be(hmtx + 4, advance);

    uint8_t loca[6] = {};
    put_u16_be(loca + 4, (uint16_t)(sizeof glyf / 2u));

    uint8_t maxp[32] = {};
    put_u32_be(maxp + 0, 0x00010000u);
    put_u16_be(maxp + 4, 2u);
    put_u16_be(maxp + 6, 4u);
    put_u16_be(maxp + 8, 1u);

    uint8_t name[6] = {};
    put_u16_be(name + 4, 6u);

    uint8_t post[32] = {};
    put_u32_be(post + 0, 0x00030000u);

    struct {
        const char *tag;
        const uint8_t *data;
        size_t len;
    } tables[10] = {
        {"OS/2", os2, sizeof os2},   {"cmap", cmap, sizeof cmap}, {"glyf", glyf, sizeof glyf},
        {"head", head, sizeof head}, {"hhea", hhea, sizeof hhea}, {"hmtx", hmtx, sizeof hmtx},
        {"loca", loca, sizeof loca}, {"maxp", maxp, sizeof maxp}, {"name", name, sizeof name},
        {"post", post, sizeof post},
    };

    size_t total = 12u + 10u * 16u;
    for (size_t i = 0; i < 10u; i++)
        total += (tables[i].len + 3u) & ~3u;
    uint8_t *buf = calloc(1, total);
    if (!buf)
        return nullptr;

    put_u32_be(buf + 0, 0x00010000u);
    put_u16_be(buf + 4, 10u);
    put_u16_be(buf + 6, 128u);
    put_u16_be(buf + 8, 3u);
    put_u16_be(buf + 10, 32u);

    size_t off = 12u + 10u * 16u;
    for (size_t i = 0; i < 10u; i++) {
        uint8_t *rec = buf + 12u + i * 16u;
        memcpy(rec, tables[i].tag, 4);
        put_u32_be(rec + 8, (uint32_t)off);
        put_u32_be(rec + 12, (uint32_t)tables[i].len);
        memcpy(buf + off, tables[i].data, tables[i].len);
        off += (tables[i].len + 3u) & ~3u;
    }
    *out_size = total;
    return buf;
}

static optics_text_metrics measure(optics_text_ctx *t, const char *s, size_t len,
                                   const optics_text_style *style) {
    return optics_text_measure(t,
                               &(optics_text_measure_opts){.utf8 = s, .len = len, .style = style});
}

int main(void) {
    /* ---- Version surface: macros, accessors, packed number, string ---- */
    int major = -1, minor = -1, patch = -1;
    optics_text_version(&major, &minor, &patch);
    OT_EXPECT(major == OPTICS_TEXT_VERSION_MAJOR);
    OT_EXPECT(minor == OPTICS_TEXT_VERSION_MINOR);
    OT_EXPECT(patch == OPTICS_TEXT_VERSION_PATCH);
    OT_EXPECT(optics_text_version_number() == OPTICS_TEXT_VERSION_NUMBER);
    OT_EXPECT(optics_text_version_number() ==
              ((uint32_t)OPTICS_TEXT_VERSION_MAJOR << 16 |
               (uint32_t)OPTICS_TEXT_VERSION_MINOR << 8 | (uint32_t)OPTICS_TEXT_VERSION_PATCH));
    OT_EXPECT(optics_text_version_check(OPTICS_TEXT_VERSION_MAJOR, OPTICS_TEXT_VERSION_MINOR,
                                        OPTICS_TEXT_VERSION_PATCH));
    OT_EXPECT(!optics_text_version_check(OPTICS_TEXT_VERSION_MAJOR + 1, 0, 0));
    OT_EXPECT(
        !optics_text_version_check(OPTICS_TEXT_VERSION_MAJOR, OPTICS_TEXT_VERSION_MINOR + 1, 0));
    OT_EXPECT(!optics_text_version_check(OPTICS_TEXT_VERSION_MAJOR, OPTICS_TEXT_VERSION_MINOR,
                                         OPTICS_TEXT_VERSION_PATCH + 1));

    char expected[32];
    snprintf(expected, sizeof expected, "%d.%d.%d", OPTICS_TEXT_VERSION_MAJOR,
             OPTICS_TEXT_VERSION_MINOR, OPTICS_TEXT_VERSION_PATCH);
    OT_EXPECT_STR_EQ(optics_text_version_string(), expected);

    /* Missing out-parameters are tolerated independently. */
    optics_text_version(nullptr, nullptr, nullptr);
    optics_text_version(&major, nullptr, nullptr);
    OT_EXPECT(major == OPTICS_TEXT_VERSION_MAJOR);

    /* ---- Null context policy ---- */
    OT_EXPECT(optics_text_scale(nullptr) == 1.0f);
    OT_EXPECT(optics_text_default_family(nullptr) == OPTICS_TEXT_FAMILY_SANS);
    optics_text_set_scale(nullptr, 4.0f);
    optics_text_set_default_family(nullptr, OPTICS_TEXT_FAMILY_MONO);
    optics_text_compact(nullptr);
    optics_text_release(nullptr);

    optics_text_metrics empty = measure(nullptr, "A", 1, nullptr);
    OT_EXPECT(empty.width == 0.0f && empty.height == 0.0f && empty.baseline == 0.0f);

    /* ---- Context lifecycle ---- */
    optics_text_ctx *text = nullptr;
    OT_REQUIRE(optics_text_create(&(optics_text_desc){.device = nullptr, .scale = 1.0f}, &text) ==
               OPTICS_GFX_OK);
    OT_REQUIRE(text != nullptr);

    /* Flushing an empty atlas still advances its epoch (ADR-0092). */
    OT_EXPECT(!optics_text_has_pending_uploads(text));
    uint64_t epoch = optics_text_get_atlas_epoch(text, nullptr);
    OT_EXPECT(optics_text_flush_atlas(text, &(optics_text_flush_atlas_opts){}) == OPTICS_GFX_OK);
    OT_EXPECT(optics_text_get_atlas_epoch(text, nullptr) > epoch);

    OT_EXPECT(optics_text_scale(text) == 1.0f);
    optics_text_set_scale(text, 2.0f);
    OT_EXPECT(optics_text_scale(text) == 2.0f);
    optics_text_set_scale(text, 0.0f);
    OT_EXPECT(optics_text_scale(text) == 1.0f);
    optics_text_set_scale(text, -3.0f);
    OT_EXPECT(optics_text_scale(text) == 1.0f);

    OT_EXPECT(optics_text_default_family(text) == OPTICS_TEXT_FAMILY_SANS);
    optics_text_set_default_family(text, OPTICS_TEXT_FAMILY_SERIF);
    OT_EXPECT(optics_text_default_family(text) == OPTICS_TEXT_FAMILY_SERIF);
    optics_text_set_default_family(text, OPTICS_TEXT_FAMILY_MONO);
    OT_EXPECT(optics_text_default_family(text) == OPTICS_TEXT_FAMILY_MONO);
    /* DEFAULT and any out-of-range value resolve to the sans default. */
    optics_text_set_default_family(text, OPTICS_TEXT_FAMILY_DEFAULT);
    OT_EXPECT(optics_text_default_family(text) == OPTICS_TEXT_FAMILY_SANS);
    optics_text_set_default_family(text, (optics_text_family)99);
    OT_EXPECT(optics_text_default_family(text) == OPTICS_TEXT_FAMILY_SANS);

    /* A mono fallback is always available, so measure must return a positive
     * height even on a host with no shaping backend. */
    optics_text_style style = {
        .size_px = 24.0f,
        .weight = 400.0f,
        .color = optics_gfx_color_rgba(255, 255, 255, 255),
        .family = OPTICS_TEXT_FAMILY_SANS,
    };
    optics_text_metrics measured = measure(text, "A", 1, &style);
    OT_EXPECT(measured.width > 0.0f);
    OT_EXPECT(measured.height > 0.0f);
    OT_EXPECT(measured.baseline >= 0.0f && measured.baseline <= measured.height);

    /* Empty input is a value, not an error. */
    optics_text_metrics none = measure(text, "", 0, &style);
    OT_EXPECT(none.width == 0.0f && none.height == 0.0f && none.baseline == 0.0f);
    none = measure(text, nullptr, 3, &style);
    OT_EXPECT(none.width == 0.0f);

    /* Compaction must not change the answer; it only releases scratch. */
    optics_text_compact(text);
    optics_text_metrics after_compact = measure(text, "A", 1, &style);
    OT_EXPECT_NEAR(after_compact.width, measured.width, 0.001f);
    OT_EXPECT_NEAR(after_compact.height, measured.height, 0.001f);

    /* Custom font family registration contract (ADR-0208): invalid arguments
     * and malformed font bytes must fail cleanly without mutating out_family. */
    optics_text_family custom_fam = OPTICS_TEXT_FAMILY_DEFAULT;
    OT_EXPECT(optics_text_register_font_family(nullptr, nullptr, &custom_fam) ==
              OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    OT_EXPECT(optics_text_register_font_family(text, nullptr, &custom_fam) ==
              OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    OT_EXPECT(optics_text_register_font_family(
                  text, &(optics_text_font_family_desc){.faces = nullptr, .face_count = 0},
                  &custom_fam) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    const uint8_t bad_bytes[16] = {'N', 'O', 'T', 'A', 'F', 'O', 'N', 'T'};
    const optics_text_font_face_desc bad_face = {.bytes = bad_bytes, .size = sizeof bad_bytes};
    OT_EXPECT(optics_text_register_font_family(text,
                                               &(optics_text_font_family_desc){
                                                   .faces = &bad_face,
                                                   .face_count = 1,
                                                   .fallback = OPTICS_TEXT_FAMILY_SANS,
                                               },
                                               &custom_fam) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    OT_EXPECT(
        optics_text_register_font_family(text,
                                         &(optics_text_font_family_desc){
                                             .faces = &bad_face,
                                             .face_count = OPTICS_TEXT_MAX_FACES_PER_FAMILY + 1,
                                         },
                                         &custom_fam) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    OT_EXPECT(custom_fam == OPTICS_TEXT_FAMILY_DEFAULT);

    /* Unregister null, built-in, and unknown custom handles are safe no-ops. */
    optics_text_unregister_font_family(nullptr, OPTICS_TEXT_FAMILY_SANS);
    optics_text_unregister_font_family(text, OPTICS_TEXT_FAMILY_DEFAULT);
    optics_text_unregister_font_family(text, OPTICS_TEXT_FAMILY_SANS);
    optics_text_unregister_font_family(text, OPTICS_TEXT_FAMILY_SERIF);
    optics_text_unregister_font_family(text, OPTICS_TEXT_FAMILY_MONO);
    optics_text_unregister_font_family(text, (optics_text_family)0x104u);

    /* Reject an invalid/stale custom handle as fallback. */
    OT_EXPECT(optics_text_register_font_family(text,
                                               &(optics_text_font_family_desc){
                                                   .faces = &bad_face,
                                                   .face_count = 1,
                                                   .fallback = (optics_text_family)0x104u,
                                               },
                                               &custom_fam) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);

    /* Deterministic synthetic-TTF proofs: generational slot recycling, exact
     * ordered multi-font fallback chains, mid-chain splicing on unregister,
     * and recycled-slot glyph/layout cache invalidation (ADR-0228). */
    size_t a_size = 0, wide_size = 0, narrow_size = 0;
    uint8_t *font_a = build_synth_ttf('A', 500u, &a_size);
    uint8_t *font_wide = build_synth_ttf(0xE001u, 2000u, &wide_size);
    uint8_t *font_narrow = build_synth_ttf(0xE001u, 400u, &narrow_size);
    OT_REQUIRE(font_a != nullptr && font_wide != nullptr && font_narrow != nullptr);

    const optics_text_font_face_desc face_a = {.bytes = font_a, .size = a_size};
    const optics_text_font_face_desc face_wide = {.bytes = font_wide, .size = wide_size};
    const optics_text_font_face_desc face_narrow = {.bytes = font_narrow, .size = narrow_size};

    const char pua_run[] = "\xee\x80\x81"; /* U+E001 */
    const char mixed_run[] = "A\xee\x80\x81";
    optics_text_family prev_handle = OPTICS_TEXT_FAMILY_DEFAULT;
    for (int iter = 0; iter < 24; iter++) {
        const bool use_wide = (iter % 2) == 0;
        optics_text_family h = OPTICS_TEXT_FAMILY_DEFAULT;
        OT_REQUIRE(
            optics_text_register_font_family(text,
                                             &(optics_text_font_family_desc){
                                                 .faces = use_wide ? &face_wide : &face_narrow,
                                                 .face_count = 1,
                                                 .fallback = OPTICS_TEXT_FAMILY_SANS,
                                             },
                                             &h) == OPTICS_GFX_OK);
        OT_EXPECT((uint32_t)h >= (uint32_t)OPTICS_TEXT_FAMILY_CUSTOM_BASE);
        OT_EXPECT(h != prev_handle);
        optics_text_set_default_family(text, h);
        OT_EXPECT(optics_text_default_family(text) == h);

        optics_text_style cs = style;
        cs.size_px = 100.0f;
        cs.family = h;
        optics_text_metrics cm = measure(text, pua_run, sizeof pua_run - 1u, &cs);
        OT_EXPECT_NEAR(cm.width, use_wide ? 200.0f : 40.0f, 2.0f);

        /* Exercise glyph rasterization into glyph_cache before unregistering so
         * recycled slots prove glyph_cache invalidation too. */
        optics_gfx_encoder *enc = nullptr;
        OT_REQUIRE(optics_gfx_encoder_create(nullptr, &enc) == OPTICS_GFX_OK);
        OT_EXPECT(optics_text_record(text, &(optics_text_record_opts){
                                               .encoder = enc,
                                               .utf8 = pua_run,
                                               .len = sizeof pua_run - 1u,
                                               .style = cs,
                                           }) == OPTICS_GFX_OK);
        optics_gfx_encoder_destroy(enc);

        optics_text_unregister_font_family(text, h);
        OT_EXPECT(optics_text_default_family(text) == OPTICS_TEXT_FAMILY_SANS);
        optics_text_unregister_font_family(text, h);
        prev_handle = h;
    }

    /* Stale handle is rejected as fallback. */
    optics_text_family rejected = OPTICS_TEXT_FAMILY_DEFAULT;
    OT_EXPECT(optics_text_register_font_family(text,
                                               &(optics_text_font_family_desc){
                                                   .faces = &face_a,
                                                   .face_count = 1,
                                                   .fallback = prev_handle,
                                               },
                                               &rejected) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    OT_EXPECT(rejected == OPTICS_TEXT_FAMILY_DEFAULT);

    /* Exact fallback ordering:
     *   A1 -> B(wide=2000) -> C(narrow=400) -> SERIF  => "A\uE001" = 50 + 200 = 250px
     *   A2 -> C(narrow=400) -> B(wide=2000) -> SERIF  => "A\uE001" = 50 + 40  = 90px */
    optics_text_family fam_c = OPTICS_TEXT_FAMILY_DEFAULT;
    optics_text_family fam_b = OPTICS_TEXT_FAMILY_DEFAULT;
    optics_text_family fam_a1 = OPTICS_TEXT_FAMILY_DEFAULT;
    optics_text_family fam_b_tail = OPTICS_TEXT_FAMILY_DEFAULT;
    optics_text_family fam_c_mid = OPTICS_TEXT_FAMILY_DEFAULT;
    optics_text_family fam_a2 = OPTICS_TEXT_FAMILY_DEFAULT;
    OT_REQUIRE(optics_text_register_font_family(text,
                                                &(optics_text_font_family_desc){
                                                    .faces = &face_narrow,
                                                    .face_count = 1,
                                                    .fallback = OPTICS_TEXT_FAMILY_SERIF,
                                                },
                                                &fam_c) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_text_register_font_family(text,
                                                &(optics_text_font_family_desc){
                                                    .faces = &face_wide,
                                                    .face_count = 1,
                                                    .fallback = fam_c,
                                                },
                                                &fam_b) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_text_register_font_family(text,
                                                &(optics_text_font_family_desc){
                                                    .faces = &face_a,
                                                    .face_count = 1,
                                                    .fallback = fam_b,
                                                },
                                                &fam_a1) == OPTICS_GFX_OK);

    OT_REQUIRE(optics_text_register_font_family(text,
                                                &(optics_text_font_family_desc){
                                                    .faces = &face_wide,
                                                    .face_count = 1,
                                                    .fallback = OPTICS_TEXT_FAMILY_SERIF,
                                                },
                                                &fam_b_tail) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_text_register_font_family(text,
                                                &(optics_text_font_family_desc){
                                                    .faces = &face_narrow,
                                                    .face_count = 1,
                                                    .fallback = fam_b_tail,
                                                },
                                                &fam_c_mid) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_text_register_font_family(text,
                                                &(optics_text_font_family_desc){
                                                    .faces = &face_a,
                                                    .face_count = 1,
                                                    .fallback = fam_c_mid,
                                                },
                                                &fam_a2) == OPTICS_GFX_OK);

    optics_text_style s1 = style;
    s1.size_px = 100.0f;
    s1.family = fam_a1;
    optics_text_style s2 = s1;
    s2.family = fam_a2;

    optics_text_metrics m1 = measure(text, mixed_run, sizeof mixed_run - 1u, &s1);
    optics_text_metrics m2 = measure(text, mixed_run, sizeof mixed_run - 1u, &s2);
    OT_EXPECT_NEAR(m1.width, 250.0f, 2.0f);
    OT_EXPECT_NEAR(m2.width, 90.0f, 2.0f);

    /* Unregistering mid-chain B splices A1 -> C -> SERIF immediately (250px -> 90px). */
    optics_text_unregister_font_family(text, fam_b);
    optics_text_metrics m1_spliced = measure(text, mixed_run, sizeof mixed_run - 1u, &s1);
    OT_EXPECT_NEAR(m1_spliced.width, 90.0f, 2.0f);

    optics_text_unregister_font_family(text, fam_c);
    optics_text_unregister_font_family(text, fam_a1);
    optics_text_unregister_font_family(text, fam_c_mid);
    optics_text_unregister_font_family(text, fam_b_tail);
    optics_text_unregister_font_family(text, fam_a2);
    free(font_narrow);
    free(font_wide);
    free(font_a);

    /* Retain returns the same handle and keeps the context alive. */
    optics_text_ctx *retained = optics_text_retain(text);
    OT_EXPECT(retained == text);
    optics_text_release(retained);
    after_compact = measure(text, "A", 1, &style);
    OT_EXPECT(after_compact.width > 0.0f);

    optics_text_release(text);
    return OT_REPORT();
}
