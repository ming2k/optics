/* test_uax14.c — UAX#14 line-breaking class & pair-rule unit tests (ADR-0186).
 *
 * Compiles uax14.c directly (hidden-visibility internal TU); runs on every
 * host with no GPU or font dependency.
 */

#include "../../../libs/text/src/uax14.h"
#include "optics_test.h"

#include <string.h>

static void check_breaks(const uint32_t *cps, int n, const uint8_t *expected) {
    uint8_t got[64] = {};
    OT_REQUIRE(n > 0 && n <= 64);
    txt_uax14_compute(cps, n, got);
    for (int i = 0; i < n; i++)
        OT_EXPECT(got[i] == expected[i]);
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

    return OT_REPORT();
}
