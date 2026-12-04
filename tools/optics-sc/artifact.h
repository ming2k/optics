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
#define OPTICS_SC_MAX_VERTEX_INPUTS 16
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
    char c_type[32];        /* "uint32_t", "float", ...; empty for extent-only rows */
    uint32_t vector_length; /* 0 or 1 = scalar; 2/4 = the alignas-ed array form */
    uint32_t offset;
    uint32_t size;
} optics_sc_push_field;

/* One vertex input as the vertex shader declares it. The host still owns the
 * stride and the byte offsets; location and format are the shader's half of the
 * contract, and `optics_gfx_graphics_pipeline_create` compares them with
 * `optics_gfx_vertex_binding` (ADR-0199). */
typedef struct optics_sc_vertex_input {
    char name[64];
    uint32_t location;
    char format_name[24];        /* reflection spelling, e.g. "float32x2" */
    const char *format_enum;     /* OPTICS_GFX_FORMAT_* or nullptr */
} optics_sc_vertex_input;

/* One vertex output or fragment input. The two sides are compared by location,
 * component count and scalar class (ADR-0199). */
typedef struct optics_sc_varying {
    char name[64];
    uint32_t location;
    uint32_t components;
    char scalar_name[16];       /* reflection spelling, e.g. "float32" */
    const char *scalar_enum;    /* OPTICS_GFX_SHADER_SCALAR_* or nullptr */
} optics_sc_varying;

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

    /* Vertex inputs (vertex stage only), sorted by location. */
    optics_sc_vertex_input vertex_inputs[OPTICS_SC_MAX_VERTEX_INPUTS];
    uint32_t vertex_input_count;

    /* Vertex outputs / fragment inputs, sorted by location. */
    optics_sc_varying vertex_outputs[OPTICS_SC_MAX_VERTEX_INPUTS];
    uint32_t vertex_output_count;
    optics_sc_varying fragment_inputs[OPTICS_SC_MAX_VERTEX_INPUTS];
    uint32_t fragment_input_count;

    /* Fragment colour attachments the entry point writes. gfx exposes one. */
    uint32_t color_output_count;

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
