/* txt_platform_font_memory.c — discovery-free platform font backend.
 *
 * Returns empty system candidate lists so text shaping relies exclusively
 * on faces registered at runtime via optics_text_register_font_family
 * (ADR-0208, ADR-0228, ADR-0239). Suitable for deterministic headless
 * builds, sandboxes and targets without OS font discovery. */

#include "txt_platform_font.h"

struct txtp_charset {
    uint8_t unused;
};

static txtp_font_list empty_font_list = {};

bool txtp_charset_has_char(const txtp_charset *cs, uint32_t cp) {
    (void)cs;
    (void)cp;
    return false;
}

void txtp_font_match_clear(txtp_font_match *m) {
    if (m)
        *m = (txtp_font_match){};
}

void txtp_font_list_free(txtp_font_list *list) {
    (void)list;
}

txtp_font_list *txt_platform_font_query_family(const char *family_name, float weight, bool italic,
                                               int max_results) {
    (void)family_name;
    (void)weight;
    (void)italic;
    if (max_results <= 0)
        return nullptr;
    return &empty_font_list;
}

bool txt_platform_font_query_codepoint(const char *family_name, float weight, bool italic,
                                       uint32_t cp, txtp_font_match *out) {
    (void)family_name;
    (void)weight;
    (void)italic;
    (void)cp;
    if (out)
        *out = (txtp_font_match){};
    return false;
}
