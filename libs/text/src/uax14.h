/* uax14.h — Unicode Line Breaking Algorithm (UAX#14) subset (ADR-0186).
 *
 * Pinned to Unicode 15.1.0. Private to liboptics_text: computes break
 * opportunities over a decoded codepoint array without allocation.
 */
#ifndef OPTICS_TEXT_UAX14_H
#define OPTICS_TEXT_UAX14_H

#include <stdint.h>

#define OPTICS_TEXT_UNICODE_VERSION "15.1.0"

/* Break action AFTER codepoint i (0..ncp-1). */
typedef enum txt_lb_action : uint8_t {
    TXT_LB_NONE = 0,      /* no break permitted */
    TXT_LB_ALLOWED = 1,   /* soft break opportunity */
    TXT_LB_MANDATORY = 2, /* mandatory line break (LF, CR, BK, NL, EOT) */
} txt_lb_action;

/* UAX#14 line-breaking classes covered by ADR-0186 §2. */
typedef enum txt_lb_class : uint8_t {
    TXT_LBC_AL = 0,   /* ordinary alphabetic / symbols */
    TXT_LBC_BK = 1,   /* mandatory break (VT, FF, LS, PS) */
    TXT_LBC_CR = 2,   /* carriage return */
    TXT_LBC_LF = 3,   /* line feed */
    TXT_LBC_NL = 4,   /* next line (U+0085) */
    TXT_LBC_SP = 5,   /* space (U+0020) */
    TXT_LBC_ZW = 6,   /* zero-width space (U+200B) */
    TXT_LBC_WJ = 7,   /* word joiner (U+2060, U+FEFF) */
    TXT_LBC_GL = 8,   /* glue / non-breaking (U+00A0, U+2011, U+202F) */
    TXT_LBC_BA = 9,   /* break after (tab, dashes, soft hyphen, ideographic space, slash) */
    TXT_LBC_HY = 10,  /* hyphen-minus (U+002D) */
    TXT_LBC_OP = 11,  /* opening punctuation */
    TXT_LBC_CL = 12,  /* closing punctuation */
    TXT_LBC_EX = 13,  /* exclamation / interrogation */
    TXT_LBC_IS = 14,  /* infix numeric separator */
    TXT_LBC_QU = 15,  /* ambiguous quotation */
    TXT_LBC_CM = 16,  /* combining mark / variation selector */
    TXT_LBC_ZWJ = 17, /* zero-width joiner (U+200D) */
    TXT_LBC_ID = 18,  /* ideographic / CJK / emoji */
    TXT_LBC_NU = 19,  /* numeric */
} txt_lb_class;

/* Classify one Unicode scalar value into its UAX#14 class. */
txt_lb_class txt_uax14_class(uint32_t cp);

/* Fill `out_breaks[0..ncp-1]` with TXT_LB_* actions for `cps[0..ncp-1]`.
 * `out_breaks[ncp - 1]` is always TXT_LB_MANDATORY when ncp > 0.
 * No allocations; safe on ncp <= 0 or null pointers (no-op). */
void txt_uax14_compute(const uint32_t *cps, int ncp, uint8_t *out_breaks);

#endif /* OPTICS_TEXT_UAX14_H */
