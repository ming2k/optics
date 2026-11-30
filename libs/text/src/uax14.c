/* uax14.c — Unicode Line Breaking Algorithm (UAX#14) subset (ADR-0186).
 *
 * Pinned to Unicode 15.1.0. Implements the class set and pair rules specified
 * by ADR-0186 §2 in one O(n) pass with zero heap allocation.
 */

#include "uax14.h"

#include <stdbool.h>

static bool is_combining_mark(uint32_t cp) {
    /* Combining Diacritical Marks & extensions, Variation Selectors, Emoji
     * skin-tone modifiers (Fitzpatrick U+1F3FB..U+1F3FF). */
    return (cp >= 0x0300u && cp <= 0x036Fu) || (cp >= 0x0483u && cp <= 0x0489u) ||
           (cp >= 0x0591u && cp <= 0x05BDu) || (cp >= 0x064Bu && cp <= 0x065Fu) ||
           (cp >= 0x0900u && cp <= 0x0903u) || (cp >= 0x093Cu && cp <= 0x094Fu) ||
           (cp >= 0x1AB0u && cp <= 0x1AFFu) || (cp >= 0x1DC0u && cp <= 0x1DFFu) ||
           (cp >= 0x20D0u && cp <= 0x20FFu) || (cp >= 0xFE00u && cp <= 0xFE0Fu) ||
           (cp >= 0xFE20u && cp <= 0xFE2Fu) || (cp >= 0x1F3FBu && cp <= 0x1F3FFu) ||
           (cp >= 0xE0100u && cp <= 0xE01EFu);
}

static bool is_ideographic(uint32_t cp) {
    /* CJK Unified Ideographs + Extensions, Hiragana, Katakana, Hangul
     * Syllables, Bopomofo, Fullwidth Forms (excluding CJK punctuation handled
     * explicitly), and Emoji pictographs. */
    return (cp >= 0x2E80u && cp <= 0x2FFFu) || (cp >= 0x3040u && cp <= 0x309Fu) ||
           (cp >= 0x30A0u && cp <= 0x30FFu) || (cp >= 0x3100u && cp <= 0x312Fu) ||
           (cp >= 0x3130u && cp <= 0x318Fu) || (cp >= 0x3190u && cp <= 0x31FFu) ||
           (cp >= 0x3400u && cp <= 0x4DBFu) || (cp >= 0x4E00u && cp <= 0x9FFFu) ||
           (cp >= 0xAC00u && cp <= 0xD7AFu) || (cp >= 0xF900u && cp <= 0xFAFFu) ||
           (cp >= 0x1F300u && cp <= 0x1FAFFu) || (cp >= 0x20000u && cp <= 0x2FA1Fu);
}

txt_lb_class txt_uax14_class(uint32_t cp) {
    switch (cp) {
    case 0x000Au:
        return TXT_LBC_LF;
    case 0x000Du:
        return TXT_LBC_CR;
    case 0x000Bu:
    case 0x000Cu:
    case 0x2028u:
    case 0x2029u:
        return TXT_LBC_BK;
    case 0x0085u:
        return TXT_LBC_NL;
    case 0x0020u:
        return TXT_LBC_SP;
    case 0x200Bu:
        return TXT_LBC_ZW;
    case 0x200Du:
        return TXT_LBC_ZWJ;
    case 0x2060u:
    case 0xFEFFu:
        return TXT_LBC_WJ;
    case 0x00A0u:
    case 0x2007u:
    case 0x2011u:
    case 0x202Fu:
        return TXT_LBC_GL;
    case 0x002Du:
        return TXT_LBC_HY;
    case 0x0009u:
    case 0x002Fu: /* '/' */
    case 0x007Cu: /* '|' */
    case 0x00ADu: /* soft hyphen */
    case 0x00B7u: /* middle dot */
    case 0x2010u: /* hyphen */
    case 0x2013u: /* en dash */
    case 0x2014u: /* em dash */
    case 0x2027u: /* hyphenation point */
    case 0x3000u: /* ideographic space */
        return TXT_LBC_BA;
    case '(':
    case '[':
    case '{':
    case 0x00ABu: /* « */
    case 0x2018u: /* ‘ */
    case 0x201Cu: /* “ */
    case 0x3008u: /* 〈 */
    case 0x300Au: /* 《 */
    case 0x300Cu: /* 「 */
    case 0x300Eu: /* 『 */
    case 0x3010u: /* 【 */
    case 0x3014u: /* 〔 */
    case 0xFF08u: /* （ */
    case 0xFF3Bu: /* ［ */
    case 0xFF5Bu: /* ｛ */
        return TXT_LBC_OP;
    case ')':
    case ']':
    case '}':
    case 0x00BBu: /* » */
    case 0x2019u: /* ’ */
    case 0x201Du: /* ” */
    case 0x3009u: /* 〉 */
    case 0x300Bu: /* 》 */
    case 0x300Du: /* 」 */
    case 0x300Fu: /* 』 */
    case 0x3011u: /* 】 */
    case 0x3015u: /* 〕 */
    case 0xFF09u: /* ） */
    case 0xFF3Du: /* ］ */
    case 0xFF5Du: /* ｝ */
        return TXT_LBC_CL;
    case '!':
    case '?':
    case 0xFF01u: /* ！ */
    case 0xFF1Fu: /* ？ */
        return TXT_LBC_EX;
    case ',':
    case '.':
    case ':':
    case ';':
    case 0x3001u: /* 、 */
    case 0x3002u: /* 。 */
    case 0xFF0Cu: /* ， */
    case 0xFF0Eu: /* ． */
    case 0xFF1Au: /* ： */
    case 0xFF1Bu: /* ； */
        return TXT_LBC_IS;
    case '"':
    case '\'':
        return TXT_LBC_QU;
    default:
        break;
    }

    if (cp >= '0' && cp <= '9')
        return TXT_LBC_NU;
    if (cp >= 0x2000u && cp <= 0x200Au)
        return TXT_LBC_BA;
    if (is_combining_mark(cp))
        return TXT_LBC_CM;
    if (is_ideographic(cp))
        return TXT_LBC_ID;
    return TXT_LBC_AL;
}

static bool is_mandatory_class(txt_lb_class c) {
    return c == TXT_LBC_BK || c == TXT_LBC_CR || c == TXT_LBC_LF || c == TXT_LBC_NL;
}

static bool is_lb9_base(txt_lb_class c) {
    return !is_mandatory_class(c) && c != TXT_LBC_SP && c != TXT_LBC_ZW;
}

void txt_uax14_compute(const uint32_t *cps, int ncp, uint8_t *out_breaks) {
    if (!cps || !out_breaks || ncp <= 0)
        return;

    /* `prev` is the effective class of the last non-CM/ZWJ base character
     * (LB9/LB10). `seen_sp` tracks intervening SP after `prev` (for LB8/LB14/LB18).
     * `prev_raw` is the literal previous codepoint's class (for LB8a ZWJ). */
    txt_lb_class prev = txt_uax14_class(cps[0]);
    txt_lb_class prev_raw = prev;
    if (prev == TXT_LBC_CM || prev == TXT_LBC_ZWJ)
        prev = TXT_LBC_AL; /* LB10: leading CM/ZWJ acts as AL */
    bool seen_sp = (prev == TXT_LBC_SP);
    bool after_op = (prev == TXT_LBC_OP);
    bool after_zw = (prev == TXT_LBC_ZW);

    for (int i = 1; i < ncp; i++) {
        txt_lb_class cur_raw = txt_uax14_class(cps[i]);
        txt_lb_class cur = cur_raw;
        uint8_t act = TXT_LB_NONE;

        /* LB4, LB5: Mandatory breaks after BK, NL, LF, CR (except CR x LF). */
        if (prev_raw == TXT_LBC_BK || prev_raw == TXT_LBC_NL || prev_raw == TXT_LBC_LF) {
            act = TXT_LB_MANDATORY;
        } else if (prev_raw == TXT_LBC_CR) {
            act = (cur_raw == TXT_LBC_LF) ? TXT_LB_NONE : TXT_LB_MANDATORY;
        } else if (is_mandatory_class(cur_raw)) {
            /* LB6: Do not break before hard line breaks. */
            act = TXT_LB_NONE;
        } else if (cur_raw == TXT_LBC_SP || cur_raw == TXT_LBC_ZW) {
            /* LB7: Do not break before spaces or zero-width space. */
            act = TXT_LB_NONE;
        } else if (after_zw) {
            /* LB8: Break before any character following a zero-width space,
             * even if one or more spaces intervene. */
            act = TXT_LB_ALLOWED;
        } else if (prev_raw == TXT_LBC_ZWJ) {
            /* LB8a: Do not break after a zero-width joiner. */
            act = TXT_LB_NONE;
        } else if ((cur_raw == TXT_LBC_CM || cur_raw == TXT_LBC_ZWJ) && is_lb9_base(prev) &&
                   !seen_sp) {
            /* LB9: Combining marks / ZWJ attach to the preceding base. */
            act = TXT_LB_NONE;
        } else {
            if (cur == TXT_LBC_CM || cur == TXT_LBC_ZWJ)
                cur = TXT_LBC_AL; /* LB10 */

            /* LB11: Do not break before or after Word Joiner. */
            if (cur == TXT_LBC_WJ || (!seen_sp && prev == TXT_LBC_WJ)) {
                act = TXT_LB_NONE;
            } else if (!seen_sp && prev == TXT_LBC_GL) {
                /* LB12: Do not break after NBSP/glue. */
                act = TXT_LB_NONE;
            } else if (cur == TXT_LBC_CL || cur == TXT_LBC_EX || cur == TXT_LBC_IS) {
                /* LB13: Do not break before closing punctuation / EX / IS. */
                act = TXT_LB_NONE;
            } else if (after_op) {
                /* LB14: Do not break after opening punctuation, even after SP. */
                act = TXT_LB_NONE;
            } else if (seen_sp) {
                /* LB18: Break after spaces. */
                act = TXT_LB_ALLOWED;
            } else if (cur == TXT_LBC_GL && prev != TXT_LBC_BA && prev != TXT_LBC_HY) {
                /* LB12a: Do not break before NBSP unless preceded by SP/BA/HY. */
                act = TXT_LB_NONE;
            } else if (prev == TXT_LBC_QU || cur == TXT_LBC_QU) {
                /* LB19: Do not break before or after ambiguous quotation marks. */
                act = TXT_LB_NONE;
            } else if (cur == TXT_LBC_BA || cur == TXT_LBC_HY) {
                /* LB21: Do not break before BA or HY. */
                act = TXT_LB_NONE;
            } else if (prev == TXT_LBC_HY && cur == TXT_LBC_NU) {
                /* LB25: Do not break between hyphen and digit (e.g. "-5"). */
                act = TXT_LB_NONE;
            } else if (prev == TXT_LBC_BA || prev == TXT_LBC_HY) {
                /* LB21: Break after BA or HY. */
                act = TXT_LB_ALLOWED;
            } else if (prev == TXT_LBC_NU && cur == TXT_LBC_NU) {
                /* LB25: Do not break inside numbers. */
                act = TXT_LB_NONE;
            } else if (prev == TXT_LBC_IS && (cur == TXT_LBC_NU || cur == TXT_LBC_AL)) {
                /* LB25/LB29: Do not break between IS and NU/AL (e.g. "3.14", "a.b"). */
                act = TXT_LB_NONE;
            } else if ((prev == TXT_LBC_AL || prev == TXT_LBC_NU) &&
                       (cur == TXT_LBC_AL || cur == TXT_LBC_NU)) {
                /* LB28/LB23: Do not break between AL/NU pairs. */
                act = TXT_LB_NONE;
            } else if (prev == TXT_LBC_ID || cur == TXT_LBC_ID) {
                /* LB30/LB30b: Ideographs break freely against ID/AL/NU/OP
                 * (OP × ID and ID × CL/EX/IS were already handled above). */
                act = TXT_LB_ALLOWED;
            } else if (prev == TXT_LBC_CL && cur == TXT_LBC_OP) {
                act = TXT_LB_ALLOWED;
            } else {
                /* Default LB31: break everywhere else (e.g. EX ÷ AL, CL ÷ AL). */
                act = TXT_LB_ALLOWED;
            }
        }

        out_breaks[i - 1] = act;

        /* Advance state. */
        if (cur_raw == TXT_LBC_SP) {
            seen_sp = true;
            prev_raw = TXT_LBC_SP;
            /* Preserve after_op and after_zw across spaces (LB8, LB14). */
        } else if ((cur_raw == TXT_LBC_CM || cur_raw == TXT_LBC_ZWJ) && is_lb9_base(prev) &&
                   !seen_sp) {
            /* LB9: CM/ZWJ absorbed into `prev`; only `prev_raw` changes. */
            prev_raw = cur_raw;
        } else {
            prev_raw = cur_raw;
            prev = (cur_raw == TXT_LBC_CM || cur_raw == TXT_LBC_ZWJ) ? TXT_LBC_AL : cur_raw;
            seen_sp = false;
            after_op = (prev == TXT_LBC_OP);
            after_zw = (prev == TXT_LBC_ZW);
        }
    }

    /* LB3: Always break at the end of text. */
    out_breaks[ncp - 1] = TXT_LB_MANDATORY;
}
