/* AFontMatcher returns one instance for a UTF-16 run, including a last-resort
 * font for missing characters. Verify the cmap before admitting a patch face. */
#include "txt_platform_font.h"

#include <android/api-level.h>
#include <android/font.h>
#include <android/font_matcher.h>
#include <android/system_fonts.h>
#include <hb-ot.h>
#include <hb.h>
#include <limits.h>
#include <strings.h>

struct txtp_charset {
    hb_set_t *unicodes;
};

bool txtp_charset_has_char(const txtp_charset *cs, uint32_t cp) {
    return cs && hb_set_has(cs->unicodes, cp);
}

void txtp_font_match_clear(txtp_font_match *m) {
    if (!m)
        return;
    if (m->charset && m->charset->unicodes)
        hb_set_destroy(m->charset->unicodes);
    free(m->charset);
    free(m->path);
    free(m->axes);
    *m = (txtp_font_match){};
}

void txtp_font_list_free(txtp_font_list *list) {
    if (!list)
        return;
    for (int i = 0; i < list->count; ++i)
        txtp_font_match_clear(&list->matches[i]);
    free(list->matches);
    free(list);
}

static bool copy_instance(const AFont *font, uint32_t cp, txtp_font_match *m) {
    if (!font)
        return false;
    const char *path = AFont_getFontFilePath(font);
    if (!path)
        return false;
    m->path = strdup(path);
    m->index = (long)AFont_getCollectionIndex(font);
    m->charset = calloc(1, sizeof *m->charset);
    if (!m->path || !m->charset)
        return false;
    hb_blob_t *blob = hb_blob_create_from_file(m->path);
    hb_face_t *face = hb_face_create(blob, (unsigned)m->index);
    hb_blob_destroy(blob);
    m->charset->unicodes = hb_set_create();
    hb_face_collect_unicodes(face, m->charset->unicodes);
    hb_face_destroy(face);
    if (!txtp_charset_has_char(m->charset, cp))
        return false;

    m->axis_count = AFont_getAxisCount(font);
    if (m->axis_count) {
        m->axes = calloc(m->axis_count, sizeof *m->axes);
        if (!m->axes)
            return false;
        for (size_t i = 0; i < m->axis_count; ++i)
            m->axes[i] = (txtp_axis){AFont_getAxisTag(font, i), AFont_getAxisValue(font, i)};
    }
    return true;
}

/* Standalone NDK executables have no app font collection. On some devices
 * calling AFontMatcher_match there dereferences an uninitialized collection
 * inside libminikin. Use the NDK iterator outside the application runtime.
 * Inspect family metadata rather than guessing OEM-specific file paths. */
static bool family_matches(const char *family, const AFont *font) {
    if (strcmp(family, "sans-serif") == 0)
        return !AFont_getLocale(font);
    const char *path = AFont_getFontFilePath(font);
    if (!path)
        return false;
    hb_blob_t *blob = hb_blob_create_from_file(path);
    hb_face_t *face = hb_face_create(blob, (unsigned)AFont_getCollectionIndex(font));
    hb_blob_destroy(blob);
    char name[256] = {};
    unsigned size = sizeof name - 1;
    hb_ot_name_get_utf8(face, HB_OT_NAME_ID_FONT_FAMILY, HB_LANGUAGE_INVALID, &size, name);
    hb_face_destroy(face);
    if (strcmp(family, "monospace") == 0)
        return strcasestr(name, "mono") != nullptr;
    if (strcmp(family, "serif") == 0)
        return strcasestr(name, "serif") && !strcasestr(name, "sans");
    return strcasecmp(name, family) == 0;
}

static bool match_standalone(const char *family, int weight, bool italic, uint32_t cp,
                             txtp_font_match *out) {
    ASystemFontIterator *fonts = ASystemFontIterator_open();
    if (!fonts)
        return false;
    txtp_font_match best = {};
    int best_score = INT_MAX;
    AFont *font;
    while ((font = ASystemFontIterator_next(fonts))) {
        int score = abs((int)AFont_getWeight(font) - weight);
        if (AFont_isItalic(font) != italic)
            score += 1000;
        if (score < best_score && !family_matches(family, font))
            score += 2000;
        if (score < best_score) {
            txtp_font_match candidate = {};
            if (copy_instance(font, cp, &candidate)) {
                txtp_font_match_clear(&best);
                best = candidate;
                best_score = score;
            } else {
                txtp_font_match_clear(&candidate);
            }
        }
        AFont_close(font);
        if (!best_score)
            break;
    }
    ASystemFontIterator_close(fonts);
    if (!best.path)
        return false;
    *out = best;
    return true;
}

bool txt_platform_font_query_codepoint(const char *family_name, float weight, bool italic,
                                       uint32_t cp, txtp_font_match *out) {
    if (!out || !family_name || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
        return false;
    uint16_t units[2] = {(uint16_t)cp};
    uint32_t count = 1;
    if (cp > 0xffff) {
        uint32_t offset = cp - 0x10000;
        units[0] = (uint16_t)(0xd800 + (offset >> 10));
        units[1] = (uint16_t)(0xdc00 + (offset & 1023));
        count = 2;
    }
    if (!(weight >= 1))
        weight = 400;
    const uint16_t target = (uint16_t)(weight > 1000 ? 1000 : weight);
    if (android_get_application_target_sdk_version() == __ANDROID_API_FUTURE__)
        return match_standalone(family_name, target, italic, cp, out);
    AFontMatcher *matcher = AFontMatcher_create();
    if (!matcher)
        return false;
    AFontMatcher_setStyle(matcher, target, italic);
    AFont *font = AFontMatcher_match(matcher, family_name, units, count, nullptr);
    AFontMatcher_destroy(matcher);
    if (!font)
        return false;
    txtp_font_match match = {};
    bool found = copy_instance(font, cp, &match);
    AFont_close(font);
    if (found)
        *out = match;
    else
        txtp_font_match_clear(&match);
    return found;
}

txtp_font_list *txt_platform_font_query_family(const char *family_name, float weight, bool italic,
                                               int max_results) {
    if (max_results <= 0)
        return nullptr;
    txtp_font_list *list = calloc(1, sizeof *list);
    if (!list)
        return nullptr;
    list->matches = calloc(1, sizeof *list->matches);
    if (!list->matches ||
        !txt_platform_font_query_codepoint(family_name, weight, italic, 'A', list->matches)) {
        txtp_font_list_free(list);
        return nullptr;
    }
    list->count = 1;
    return list;
}
