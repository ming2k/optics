/* test_uax14.c — UAX#14 line-breaking class & pair-rule unit tests (ADR-0186).
 *
 * Compiles uax14.c directly (hidden-visibility internal TU); runs on every
 * host with no GPU or font dependency.
 */

#include "../../../libs/text/src/uax14.h"
#include "optics_test.h"

#include <stdio.h>
#include <string.h>

static void check_breaks(const uint32_t *cps, int n, const uint8_t *expected) {
    uint8_t got[64] = {};
    OT_REQUIRE(n > 0 && n <= 64);
    txt_uax14_compute(cps, n, got);
    for (int i = 0; i < n; i++)
        OT_EXPECT(got[i] == expected[i]);
}

/* ---- pair-table conformance -------------------------------------------
 *
 * The ADR's ordered pair rules expressed a second time, as a decision
 * function over classes. The test walks every ordered pair of representative
 * codepoints and requires txt_uax14_compute to agree: two routes, one table.
 * Any rule reordering or dropped class shows up as a failing pair.
 */
static uint8_t expected_pair(txt_lb_class p, txt_lb_class c) {
    const txt_lb_class p_raw = p;
    if (p == TXT_LBC_CM || p == TXT_LBC_ZWJ)
        p = TXT_LBC_AL; /* LB10: leading combining mark acts as AL */

    const bool p_mand = p == TXT_LBC_BK || p == TXT_LBC_CR || p == TXT_LBC_LF || p == TXT_LBC_NL;
    const bool c_mand = c == TXT_LBC_BK || c == TXT_LBC_CR || c == TXT_LBC_LF || c == TXT_LBC_NL;
    if (p == TXT_LBC_BK || p == TXT_LBC_NL || p == TXT_LBC_LF)
        return TXT_LB_MANDATORY; /* LB4/LB5 */
    if (p == TXT_LBC_CR)
        return c == TXT_LBC_LF ? TXT_LB_NONE : TXT_LB_MANDATORY; /* LB5 */
    if (c_mand)
        return TXT_LB_NONE; /* LB6 */
    if (c == TXT_LBC_SP || c == TXT_LBC_ZW)
        return TXT_LB_NONE; /* LB7 */
    if (p_raw == TXT_LBC_ZW)
        return TXT_LB_ALLOWED; /* LB8 */
    if (p_raw == TXT_LBC_ZWJ)
        return TXT_LB_NONE; /* LB8a (before LB10 would erase the ZWJ) */
    if ((c == TXT_LBC_CM || c == TXT_LBC_ZWJ) && !p_mand && p != TXT_LBC_SP && p != TXT_LBC_ZW)
        return TXT_LB_NONE; /* LB9 */
    if (c == TXT_LBC_CM || c == TXT_LBC_ZWJ)
        c = TXT_LBC_AL; /* LB10 */
    if (p == TXT_LBC_WJ || c == TXT_LBC_WJ)
        return TXT_LB_NONE; /* LB11 */
    if (p == TXT_LBC_GL)
        return TXT_LB_NONE; /* LB12 */
    if (c == TXT_LBC_CL || c == TXT_LBC_EX || c == TXT_LBC_IS)
        return TXT_LB_NONE; /* LB13 */
    if (p == TXT_LBC_OP)
        return TXT_LB_NONE; /* LB14 */
    if (p == TXT_LBC_SP)
        return TXT_LB_ALLOWED; /* LB18 (after LB13/LB14, which forbid the break) */
    if (c == TXT_LBC_GL && p != TXT_LBC_BA && p != TXT_LBC_HY)
        return TXT_LB_NONE; /* LB12a (LB21 break-after wins over GL) */
    if (p == TXT_LBC_QU || c == TXT_LBC_QU)
        return TXT_LB_NONE; /* LB19 */
    if (c == TXT_LBC_BA || c == TXT_LBC_HY)
        return TXT_LB_NONE; /* LB21 */
    if (p == TXT_LBC_HY && c == TXT_LBC_NU)
        return TXT_LB_NONE; /* LB25 */
    if (p == TXT_LBC_BA || p == TXT_LBC_HY)
        return TXT_LB_ALLOWED; /* LB21 + LB25 exception */
    if (p == TXT_LBC_NU && c == TXT_LBC_NU)
        return TXT_LB_NONE; /* LB25 */
    if (p == TXT_LBC_IS && (c == TXT_LBC_NU || c == TXT_LBC_AL))
        return TXT_LB_NONE; /* LB25 */
    if ((p == TXT_LBC_AL || p == TXT_LBC_NU) && (c == TXT_LBC_AL || c == TXT_LBC_NU))
        return TXT_LB_NONE; /* LB28/LB23 */
    return TXT_LB_ALLOWED;  /* ID and everything else (LB30/LB31) */
}

static void pair_table_conformance(void) {
    static const struct {
        uint32_t cp;
        txt_lb_class cls;
    } reps[] = {
        {'a', TXT_LBC_AL},     {0x2028u, TXT_LBC_BK},  {0x000Du, TXT_LBC_CR}, {0x000Au, TXT_LBC_LF},
        {0x0085u, TXT_LBC_NL}, {' ', TXT_LBC_SP},      {0x200Bu, TXT_LBC_ZW}, {0x2060u, TXT_LBC_WJ},
        {0x00A0u, TXT_LBC_GL}, {'/', TXT_LBC_BA},      {'-', TXT_LBC_HY},     {'(', TXT_LBC_OP},
        {')', TXT_LBC_CL},     {'!', TXT_LBC_EX},      {',', TXT_LBC_IS},     {'"', TXT_LBC_QU},
        {0x0301u, TXT_LBC_CM}, {0x200Du, TXT_LBC_ZWJ}, {0x4E00u, TXT_LBC_ID}, {'5', TXT_LBC_NU},
    };
    const int n = (int)(sizeof reps / sizeof reps[0]);
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < n; j++) {
            const uint32_t cps[2] = {reps[i].cp, reps[j].cp};
            uint8_t br[2] = {0, 0};
            txt_uax14_compute(cps, 2, br);
            const uint8_t want = expected_pair(reps[i].cls, reps[j].cls);
            if (br[0] != want) {
                fprintf(stderr, "pair mismatch: %d/%d got %u want %u\n", i, j, br[0], want);
            }
            OT_EXPECT(br[0] == want);
            OT_EXPECT(br[1] == TXT_LB_MANDATORY);
        }
    }
}

int main(void) {
    /* Pinned Unicode version string is non-empty. */
    OT_EXPECT(strlen(OPTICS_TEXT_UNICODE_VERSION) > 0);

    /* Mandatory breaks: LF, CR, CR x LF, BK (U+2028), NL (U+0085). */
    {
        const uint32_t cps[] = {'a', '\n', 'b'};
        const uint8_t exp[] = {TXT_LB_NONE, TXT_LB_MANDATORY, TXT_LB_MANDATORY};
        check_breaks(cps, 3, exp);
    }
    {
        const uint32_t cps[] = {'a', '\r', '\n', 'b'};
        const uint8_t exp[] = {TXT_LB_NONE, TXT_LB_NONE, TXT_LB_MANDATORY, TXT_LB_MANDATORY};
        check_breaks(cps, 4, exp);
    }
    {
        const uint32_t cps[] = {'a', '\r', 'b'};
        const uint8_t exp[] = {TXT_LB_NONE, TXT_LB_MANDATORY, TXT_LB_MANDATORY};
        check_breaks(cps, 3, exp);
    }
    {
        const uint32_t cps[] = {'a', 0x2028u, 'b', 0x0085u, 'c'};
        const uint8_t exp[] = {TXT_LB_NONE, TXT_LB_MANDATORY, TXT_LB_NONE, TXT_LB_MANDATORY,
                               TXT_LB_MANDATORY};
        check_breaks(cps, 5, exp);
    }

    /* SP: never break before SP (LB7), break after SP (LB18). */
    {
        const uint32_t cps[] = {'h', 'i', ' ', ' ', 'y', 'o'};
        const uint8_t exp[] = {TXT_LB_NONE,    TXT_LB_NONE, TXT_LB_NONE,
                               TXT_LB_ALLOWED, TXT_LB_NONE, TXT_LB_MANDATORY};
        check_breaks(cps, 6, exp);
    }

    /* ZW (U+200B): break after ZW even with intervening SP (LB8). */
    {
        const uint32_t cps[] = {'a', 0x200Bu, ' ', 'b'};
        const uint8_t exp[] = {TXT_LB_NONE, TXT_LB_NONE, TXT_LB_ALLOWED, TXT_LB_MANDATORY};
        check_breaks(cps, 4, exp);
    }

    /* WJ (U+2060) & GL (NBSP U+00A0): never break around WJ or NBSP. */
    {
        const uint32_t cps[] = {'a', 0x2060u, 'b', 0x00A0u, 'c'};
        const uint8_t exp[] = {TXT_LB_NONE, TXT_LB_NONE, TXT_LB_NONE, TXT_LB_NONE,
                               TXT_LB_MANDATORY};
        check_breaks(cps, 5, exp);
    }

    /* HY (hyphen-minus): break after HY before AL, do NOT break before NU. */
    {
        const uint32_t cps[] = {'a', '-', 'b'};
        const uint8_t exp[] = {TXT_LB_NONE, TXT_LB_ALLOWED, TXT_LB_MANDATORY};
        check_breaks(cps, 3, exp);
    }
    {
        const uint32_t cps[] = {'-', '5'};
        const uint8_t exp[] = {TXT_LB_NONE, TXT_LB_MANDATORY};
        check_breaks(cps, 2, exp);
    }

    /* BA (slash, en-dash, middle dot): never break before, break after. */
    {
        const uint32_t cps[] = {'a', '/', 'b', 0x00B7u, 'c'};
        const uint8_t exp[] = {TXT_LB_NONE, TXT_LB_ALLOWED, TXT_LB_NONE, TXT_LB_ALLOWED,
                               TXT_LB_MANDATORY};
        check_breaks(cps, 5, exp);
    }

    /* OP / CL / EX / IS: never break after OP (even with SP), never before CL/EX/IS. */
    {
        const uint32_t cps[] = {'(', ' ', 'a', ')', '!', '.'};
        const uint8_t exp[] = {TXT_LB_NONE, TXT_LB_NONE, TXT_LB_NONE,
                               TXT_LB_NONE, TXT_LB_NONE, TXT_LB_MANDATORY};
        check_breaks(cps, 6, exp);
    }

    /* Numeric sequences: NU x NU, NU x IS x NU. */
    {
        const uint32_t cps[] = {'3', '.', '1', '4'};
        const uint8_t exp[] = {TXT_LB_NONE, TXT_LB_NONE, TXT_LB_NONE, TXT_LB_MANDATORY};
        check_breaks(cps, 4, exp);
    }

    /* Combining mark (CM) & ZWJ attach to base; LB8a forbids break after ZWJ. */
    {
        const uint32_t cps[] = {'e', 0x0301u, 'x'};
        const uint8_t exp[] = {TXT_LB_NONE, TXT_LB_NONE, TXT_LB_MANDATORY};
        check_breaks(cps, 3, exp);
    }
    {
        const uint32_t cps[] = {0x1F469u, 0x200Du, 0x1F4BBu}; /* woman technologist */
        const uint8_t exp[] = {TXT_LB_NONE, TXT_LB_NONE, TXT_LB_MANDATORY};
        check_breaks(cps, 3, exp);
    }

    /* CJK ideographs: break between ID ÷ ID, but OP × ID and ID × CL/IS. */
    {
        const uint32_t cps[] = {0x300Cu, 0x4F60u, 0x597Du, 0x3002u, 0x300Du}; /* 「你好。」 */
        const uint8_t exp[] = {TXT_LB_NONE, TXT_LB_ALLOWED, TXT_LB_NONE, TXT_LB_NONE,
                               TXT_LB_MANDATORY};
        check_breaks(cps, 5, exp);
    }

    /* Null / empty safety. */
    txt_uax14_compute(nullptr, 0, nullptr);

    pair_table_conformance();

    return OT_REPORT();
}
