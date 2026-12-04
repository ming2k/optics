/*
 * tools/optics-sc/artifact.c — identity and vocabulary of a shader artifact.
 */

#include "artifact.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *optics_sc_stage_name(optics_sc_stage stage) {
    switch (stage) {
    case OPTICS_SC_STAGE_VERTEX:
        return "vertex";
    case OPTICS_SC_STAGE_FRAGMENT:
        return "fragment";
    case OPTICS_SC_STAGE_COMPUTE:
        return "compute";
    }
    return "unknown";
}

bool optics_sc_stage_parse(const char *text, optics_sc_stage *out) {
    if (strcmp(text, "vertex") == 0) {
        *out = OPTICS_SC_STAGE_VERTEX;
        return true;
    }
    if (strcmp(text, "fragment") == 0) {
        *out = OPTICS_SC_STAGE_FRAGMENT;
        return true;
    }
    if (strcmp(text, "compute") == 0) {
        *out = OPTICS_SC_STAGE_COMPUTE;
        return true;
    }
    return false;
}

const char *optics_sc_storage_format_enum(const char *format) {
    if (strcmp(format, "rgba8") == 0)
        return "OPTICS_GFX_FORMAT_RGBA8_UNORM";
    if (strcmp(format, "rgba16f") == 0)
        return "OPTICS_GFX_FORMAT_RGBA16_SFLOAT";
    if (strcmp(format, "rgba32f") == 0)
        return "OPTICS_GFX_FORMAT_RGBA32_SFLOAT";
    return nullptr;
}

void optics_sc_artifact_release(optics_sc_artifact *artifact) {
    free(artifact->spirv);
    artifact->spirv = nullptr;
    artifact->spirv_words = 0;
}

void optics_sc_artifact_set_name(optics_sc_artifact *artifact, const char *stem) {
    (void)snprintf(artifact->name, sizeof artifact->name, "%s", stem);

    /* "custom_effect.comp" -> symbol "custom_effect_comp", upper
     * "CUSTOM_EFFECT_COMP". Any character that is not an identifier
     * character becomes '_', so a file named "my-effect.comp" still yields a
     * usable C identifier. */
    size_t n = 0;
    for (const char *c = stem; *c && n + 1 < sizeof artifact->symbol; ++c)
        artifact->symbol[n++] = (isalnum((unsigned char)*c) || *c == '_') ? *c : '_';
    artifact->symbol[n] = '\0';
    if (n == 0 || isdigit((unsigned char)artifact->symbol[0])) {
        memmove(artifact->symbol + 1, artifact->symbol, n + 1);
        artifact->symbol[0] = 's';
        n++;
    }
    for (size_t i = 0; i <= n; ++i)
        artifact->upper[i] = (char)toupper((unsigned char)artifact->symbol[i]);

    (void)snprintf(artifact->spv_basename, sizeof artifact->spv_basename, "%s.spv", stem);
}
