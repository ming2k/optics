/*
 * tools/optics-sc/artifact.h — what a compiled shader *is* (ADR-0197).
 *
 * One structure carries every fact the generator emits and every fact the
 * validator checks. Reflection fills it; emit reads it. Nothing downstream of
 * reflection re-reads JSON, so an emitter cannot quietly invent a value.
 */

#ifndef OPTICS_SC_ARTIFACT_H
#define OPTICS_SC_ARTIFACT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define OPTICS_SC_MAX_PUSH_FIELDS 32
#define OPTICS_SC_NAME_MAX 96
#define OPTICS_SC_SYMBOL_MAX 128
#define OPTICS_SC_SOURCE_MAX 512

typedef enum optics_sc_stage : uint8_t {
    OPTICS_SC_STAGE_VERTEX = 0,
    OPTICS_SC_STAGE_FRAGMENT = 1,
    OPTICS_SC_STAGE_COMPUTE = 2,
} optics_sc_stage;

const char *optics_sc_stage_name(optics_sc_stage stage);

typedef struct optics_sc_push_field {
    char name[64];
    char c_type[32];        /* "uint32_t", "float", ... */
    uint32_t vector_length; /* 0 or 1 = scalar; 2/4 = the alignas-ed array form */
    uint32_t offset;
    uint32_t size;
} optics_sc_push_field;

typedef struct optics_sc_artifact {
    /* Identity */
    char name[OPTICS_SC_NAME_MAX];     /* output stem: custom_effect.comp */
    char symbol[OPTICS_SC_SYMBOL_MAX]; /* effect_blur_comp */
    char upper[OPTICS_SC_SYMBOL_MAX];  /* EFFECT_BLUR_COMP */
    char source[OPTICS_SC_SOURCE_MAX];
    char spv_basename[OPTICS_SC_NAME_MAX + 8]; /* #embed target, sibling of the header */

    optics_sc_stage stage;
    char entry_point[64];
    uint32_t workgroup[3];
    bool has_workgroup;

    /* Reflected contract facts */
    uint32_t contract_abi;
    uint32_t push_bytes;
    bool has_push;
    /* False when the host owns a shared push layout (the canvas union) and the
     * header should carry the byte extent without a per-shader struct. */
    bool want_push_struct;
    optics_sc_push_field push_fields[OPTICS_SC_MAX_PUSH_FIELDS];
    uint32_t push_field_count;
    char storage_format[24];         /* "+rgba8" style reflection spelling, "" if none */
    const char *storage_format_enum; /* OPTICS_GFX_FORMAT_* or nullptr */
    char storage_format_enum_name[48];

    /* Bytecode */
    uint32_t *spirv; /* owned */
    uint32_t spirv_words;
    uint32_t content_hash;
} optics_sc_artifact;

void optics_sc_artifact_release(optics_sc_artifact *artifact);

/* Fill the identity fields from the output stem ("custom_effect.comp"). */
void optics_sc_artifact_set_name(optics_sc_artifact *artifact, const char *stem);

/* Map a Slang stage name ("compute", "vertex", "fragment") to the enum. */
[[nodiscard]] bool optics_sc_stage_parse(const char *text, optics_sc_stage *out);

/* Map reflection's image format spelling ("rgba8", "rgba16f") to the public
 * OPTICS_GFX_FORMAT_* name. Returns nullptr when the format has no gfx storage
 * image equivalent. */
[[nodiscard]] const char *optics_sc_storage_format_enum(const char *format);

#endif /* OPTICS_SC_ARTIFACT_H */
