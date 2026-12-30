#include "../src/text_internal.h"
#include "optics_test.h"
#include <optics/gfx/canvas_cpu.h>

enum { width = 72, height = 72, bytes = width * height * 4 };

/* Exercise embedded strikes without relying on an installed bitmap font.
 * The second byte includes unused trailing bits that must stay invisible. */
static void test_strike_coverage(void) {
    static const struct {
        unsigned char mode;
        unsigned bits, columns;
        uint8_t packed[2], expected[9];
    } cases[] = {
        {FT_PIXEL_MODE_MONO, 1, 9, {0x42, 0x7f}, {0, 255, 0, 0, 0, 0, 255, 0, 0}},
        {FT_PIXEL_MODE_GRAY2, 2, 5, {0x1b, 0x7f}, {0, 85, 170, 255, 85}},
        {FT_PIXEL_MODE_GRAY4, 4, 3, {0x06, 0xff}, {0, 102, 255}},
        {FT_PIXEL_MODE_GRAY, 8, 2, {0x06, 0xff}, {6, 255}},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        uint8_t data[] = {cases[i].packed[0], cases[i].packed[1], 0, 0};
        FT_Bitmap b = {.width = cases[i].columns,
                       .rows = 2,
                       .buffer = data,
                       .pixel_mode = cases[i].mode,
                       .pitch = 2};
        const unsigned bits = txt_bitmap_bits(&b);
        OT_REQUIRE(bits == cases[i].bits);
        for (unsigned x = 0; x < b.width; x++)
            OT_EXPECT(txt_bitmap_coverage(txt_bitmap_row(&b, 0), x, bits) == cases[i].expected[x]);
        b.pitch = -2;
        OT_EXPECT(txt_bitmap_bits(&b) == bits);
        OT_EXPECT(txt_bitmap_row(&b, 0) == data + 2);
        OT_EXPECT(txt_bitmap_row(&b, 1) == data);
        b.pitch = 1;
        OT_EXPECT(txt_bitmap_bits(&b) == 0);
    }
}

static void render_run(optics_text_ctx *text, optics_gfx_canvas *canvas, const char *utf8,
                       float size, float x, uint8_t pixels[bytes]) {
    optics_gfx_color black = optics_gfx_color_rgba(0, 0, 0, 255);
    OT_REQUIRE(optics_gfx_canvas_begin(canvas, &(optics_gfx_canvas_pass_desc){
                                                   .type = OPTICS_GFX_TYPE_CANVAS_PASS_DESC,
                                                   .clear_color = &black,
                                               }) == OPTICS_GFX_OK);
    optics_text_style style = {.size_px = size, .color = optics_gfx_color_rgba(255, 255, 255, 255)};
    optics_text_draw(text, &(optics_text_draw_opts){
                               .canvas = canvas,
                               .style = &style,
                               .utf8 = utf8,
                               .len = strlen(utf8),
                               .x = x,
                               .y = 8,
                           });
    OT_REQUIRE(optics_gfx_canvas_end(canvas) == OPTICS_GFX_OK);
    const uint8_t *rendered = optics_gfx_canvas_cpu_pixels(canvas, nullptr, nullptr, nullptr);
    OT_REQUIRE(rendered != nullptr);
    memcpy(pixels, rendered, bytes);
}

static void render(optics_text_ctx *text, optics_gfx_canvas *canvas, float size, float x,
                   uint8_t pixels[bytes]) {
    render_run(text, canvas, "R", size, x, pixels);
}

int main(void) {
    test_strike_coverage();
    optics_text_ctx *text = nullptr, *reference = nullptr;
    OT_REQUIRE(optics_text_create(&(optics_text_desc){}, &text) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_text_create(&(optics_text_desc){}, &reference) == OPTICS_GFX_OK);
    if (!text->has_backend) {
        optics_text_release(reference);
        optics_text_release(text);
        OT_SKIP("no shaping backend");
    }
    optics_gfx_canvas *canvas = nullptr;
    OT_REQUIRE(optics_gfx_canvas_create(
                   &(optics_gfx_canvas_desc){
                       .type = OPTICS_GFX_TYPE_CANVAS_DESC,
                       .backend = OPTICS_GFX_CANVAS_BACKEND_CPU,
                       .scale = 1,
                       .width = width,
                       .height = height,
                   },
                   &canvas) == OPTICS_GFX_OK);

    uint8_t actual[bytes], expected[bytes], first[bytes];
    /* Keep the first glyph cached at (0,0), then force the second one to
     * recycle its storage. Both must render as if there had been no clear. */
    render_run(text, canvas, "H", 24, 8, first);
    text->atlas_cursor_y = ATLAS_H;
    render_run(text, canvas, "HW", 24, 8, actual);
    render_run(reference, canvas, "HW", 24, 8, expected);
    OT_EXPECT(text->atlas_clears == 1);
    OT_EXPECT(memcmp(actual, expected, bytes) == 0);

    for (int size = 18; size <= 27; size += 9) {
        render(text, canvas, size, 8, first);
        const txt_hinted_outline *entry = nullptr;
        for (size_t i = 0; i < TXT_OUTLINE_SLOTS; ++i)
            if (text->outlines[i].glyph && text->outlines[i].rpx == (uint32_t)size)
                entry = &text->outlines[i];
        OT_REQUIRE(entry != nullptr);
        FT_Glyph original = entry->glyph;
        for (int phase = 1; phase < TXT_SUBPIXEL_PHASES; ++phase) {
            float x = 8.0f + (float)phase / TXT_SUBPIXEL_PHASES;
            /* The reference re-hints for each previously unseen phase. */
            optics_text_compact(reference);
            render(reference, canvas, size, x, expected);
            render(text, canvas, size, x, actual);
            OT_EXPECT(memcmp(actual, expected, bytes) == 0);
            OT_EXPECT(memcmp(actual, first, bytes) != 0);
            OT_EXPECT(entry->glyph == original);
        }
    }
    /* Evict a live outline, then request an unseen phase of the old size. */
    render(text, canvas, 21, 8, first);
    const txt_hinted_outline *entry = nullptr;
    for (size_t i = 0; i < TXT_OUTLINE_SLOTS; ++i)
        if (text->outlines[i].glyph && text->outlines[i].rpx == 21)
            entry = &text->outlines[i];
    OT_REQUIRE(entry != nullptr);
    uint32_t other = 22;
    while (other < 1024 &&
           &text->outlines[glyph_hash(entry->face_id, entry->gid, other, 0) % TXT_OUTLINE_SLOTS] !=
               entry)
        ++other;
    OT_REQUIRE(other < 1024);
    render(text, canvas, (float)other, 8, actual);
    OT_REQUIRE(entry->rpx == other);
    render(text, canvas, 21, 8.25f, actual);
    render(reference, canvas, 21, 8.25f, expected);
    OT_EXPECT(entry->rpx == 21);
    OT_EXPECT(memcmp(expected, actual, bytes) == 0);
    optics_text_compact(text);
    for (size_t i = 0; i < TXT_OUTLINE_SLOTS; ++i)
        OT_EXPECT(text->outlines[i].glyph == nullptr);
    optics_text_compact(text);
    optics_gfx_canvas_release(canvas);
    optics_text_release(reference);
    optics_text_release(text);
    return OT_REPORT();
}
