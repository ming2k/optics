/*
 * tools/optics-sc/reflect.c — reflection extraction and contract validation
 * (ADR-0197).
 *
 * Everything a pipeline descriptor used to be told by hand is derived here, once,
 * and checked against the installed contract header:
 *
 *   - push-constant size and per-field offsets, re-laid-out with C rules so a
 *     disagreement is a build error rather than a wrong pixel;
 *   - the storage-image format the shader writes;
 *   - the entry point and stage;
 *   - the workgroup size a dispatch must be sized against.
 */

#include "reflect.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set_error(char *error, size_t error_size, const char *format, ...) {
    if (!error || !error_size)
        return;
    va_list args;
    va_start(args, format);
    (void)vsnprintf(error, error_size, format, args);
    va_end(args);
}

static uint32_t array_length(const optics_sc_json_doc *doc, uint32_t array) {
    uint32_t count = 0;
    while (optics_sc_json_array_at(doc, array, count) != UINT32_MAX && count < 4096u)
        count++;
    return count;
}

static uint32_t fnv1a(const uint32_t *words, uint32_t count) {
    uint32_t hash = 2166136261u;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t word = words[i];
        for (int byte = 0; byte < 4; ++byte) {
            hash ^= (word >> (byte * 8)) & 0xffu;
            hash *= 16777619u;
        }
    }
    return hash;
}

bool optics_sc_read_spirv(optics_sc_artifact *artifact, const char *path, char *error,
                          size_t error_size) {
    FILE *file = fopen(path, "rb");
    if (!file) {
        set_error(error, error_size, "cannot open %s", path);
        return false;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        set_error(error, error_size, "cannot size %s", path);
        return false;
    }
    long size = ftell(file);
    if (size <= 0 || (size % 4) != 0) {
        fclose(file);
        set_error(error, error_size, "%s is not a SPIR-V module (size %ld is not a multiple of 4)",
                  path, size);
        return false;
    }
    rewind(file);
    uint32_t words = (uint32_t)(size / 4);
    uint32_t *buffer = malloc((size_t)words * sizeof *buffer);
    if (!buffer) {
        fclose(file);
        set_error(error, error_size, "out of memory reading %s", path);
        return false;
    }
    size_t got = fread(buffer, sizeof *buffer, words, file);
    fclose(file);
    if (got != words) {
        free(buffer);
        set_error(error, error_size, "short read on %s", path);
        return false;
    }
    if (buffer[0] != 0x07230203u) {
        free(buffer);
        set_error(error, error_size, "%s does not start with the SPIR-V magic number", path);
        return false;
    }
    free(artifact->spirv);
    artifact->spirv = buffer;
    artifact->spirv_words = words;
    artifact->content_hash = fnv1a(buffer, words);
    return true;
}

typedef struct scalar_type {
    const char *slang;
    const char *c;
    uint32_t size;
    uint32_t align;
} scalar_type;

/* Slang scalar spellings that have an unambiguous C counterpart. `float16` is
 * deliberately absent: its alignment depends on both the compiler and the
 * packing rules, and guessing is exactly what this tool exists to stop. */
static const scalar_type SCALARS[] = {
    {"bool", "uint32_t", 4, 4},   {"int8", "int8_t", 1, 1},     {"uint8", "uint8_t", 1, 1},
    {"int16", "int16_t", 2, 2},   {"uint16", "uint16_t", 2, 2}, {"int32", "int32_t", 4, 4},
    {"uint32", "uint32_t", 4, 4}, {"int64", "int64_t", 8, 8},   {"uint64", "uint64_t", 8, 8},
    {"float32", "float", 4, 4},   {"float64", "double", 8, 8},
};

static const scalar_type *find_scalar(const char *slang) {
    for (size_t i = 0; i < sizeof SCALARS / sizeof SCALARS[0]; ++i) {
        if (strcmp(SCALARS[i].slang, slang) == 0)
            return &SCALARS[i];
    }
    return nullptr;
}

static uint32_t round_up(uint32_t value, uint32_t alignment) {
    return alignment ? (value + alignment - 1u) / alignment * alignment : value;
}

static bool starts_with_ci(const char *text, const char *prefix) {
    while (*prefix) {
        char a = *text++;
        char b = *prefix++;
        if (a >= 'a' && a <= 'z')
            a = (char)(a - 'a' + 'A');
        if (b >= 'a' && b <= 'z')
            b = (char)(b - 'a' + 'A');
        if (a != b)
            return false;
    }
    return true;
}

/* Map one reflected vertex-input type to the only vertex formats gfx exposes
 * today: float32 scalars and 2/3/4-component float vectors. Anything else is
 * rejected by name instead of being handed to a pipeline whose VkFormat would
 * disagree with the shader's type. */
static bool reflect_vertex_input(optics_sc_artifact *artifact, const optics_sc_json_doc *doc,
                                 uint32_t field, uint32_t location, const char *name, char *error,
                                 size_t error_size) {
    if (artifact->vertex_input_count >= OPTICS_SC_MAX_VERTEX_INPUTS) {
        set_error(error, error_size,
                  "vertex shader declares more than %u inputs; gfx supports %u attributes",
                  (uint32_t)OPTICS_SC_MAX_VERTEX_INPUTS, (uint32_t)OPTICS_SC_MAX_VERTEX_INPUTS);
        return false;
    }

    char type_kind[24] = "";
    if (!optics_sc_json_string_at(doc, field, "type.kind", type_kind, sizeof type_kind)) {
        set_error(error, error_size, "vertex input '%s' has no reflected type", name);
        return false;
    }
    if (strcmp(type_kind, "scalar") != 0 && strcmp(type_kind, "vector") != 0) {
        set_error(error, error_size,
                  "vertex input '%s' is a %s; gfx vertex attributes are float32 scalars or "
                  "2/3/4-component vectors",
                  name, type_kind);
        return false;
    }

    uint32_t components = 1;
    const char *scalar_path = "type.scalarType";
    if (strcmp(type_kind, "vector") == 0) {
        scalar_path = "type.elementType.scalarType";
        if (!optics_sc_json_uint_at(doc, field, "type.elementCount", &components)) {
            set_error(error, error_size, "vertex input '%s' has no vector length", name);
            return false;
        }
    }
    if (components < 1 || components > 4) {
        set_error(error, error_size, "vertex input '%s' has %u components; use 1..4", name,
                  components);
        return false;
    }

    char scalar[24] = "";
    if (!optics_sc_json_string_at(doc, field, scalar_path, scalar, sizeof scalar)) {
        set_error(error, error_size, "vertex input '%s' has no scalar type", name);
        return false;
    }
    if (strcmp(scalar, "float32") != 0) {
        set_error(error, error_size,
                  "vertex input '%s' is %s x%u; gfx vertex attributes are float32 only "
                  "(R32/RG32/RGB32/RGBA32_SFLOAT)",
                  name, scalar, components);
        return false;
    }

    for (uint32_t i = 0; i < artifact->vertex_input_count; ++i) {
        if (artifact->vertex_inputs[i].location == location) {
            set_error(error, error_size,
                      "vertex inputs '%s' and '%s' both use location %u; locations are unique",
                      artifact->vertex_inputs[i].name, name, location);
            return false;
        }
    }

    optics_sc_vertex_input *out = &artifact->vertex_inputs[artifact->vertex_input_count++];
    (void)snprintf(out->name, sizeof out->name, "%s", name);
    out->location = location;
    (void)snprintf(out->format_name, sizeof out->format_name, "float32%s%u",
                   components > 1 ? "x" : "", components);
    switch (components) {
    case 1:
        out->format_enum = "OPTICS_GFX_FORMAT_R32_SFLOAT";
        break;
    case 2:
        out->format_enum = "OPTICS_GFX_FORMAT_RG32_SFLOAT";
        break;
    case 3:
        out->format_enum = "OPTICS_GFX_FORMAT_RGB32_SFLOAT";
        break;
    default:
        out->format_enum = "OPTICS_GFX_FORMAT_RGBA32_SFLOAT";
        break;
    }
    return true;
}

static bool reflect_vertex_inputs(optics_sc_artifact *artifact, const optics_sc_json_doc *doc,
                                  uint32_t entry, char *error, size_t error_size) {
    uint32_t params = optics_sc_json_path(doc, entry, "parameters");
    if (params == UINT32_MAX)
        return true;

    uint32_t parameter_count = array_length(doc, params);
    for (uint32_t i = 0; i < parameter_count; ++i) {
        uint32_t parameter = optics_sc_json_array_at(doc, params, i);
        char semantic[64] = "";
        (void)optics_sc_json_string_at(doc, parameter, "semanticName", semantic, sizeof semantic);
        if (starts_with_ci(semantic, "SV_VERTEXID") || starts_with_ci(semantic, "SV_INSTANCEID"))
            continue;

        char type_kind[24] = "";
        if (!optics_sc_json_string_at(doc, parameter, "type.kind", type_kind, sizeof type_kind))
            continue;

        if (strcmp(type_kind, "struct") == 0) {
            uint32_t fields = optics_sc_json_path(doc, parameter, "type.fields");
            if (fields == UINT32_MAX)
                continue;
            uint32_t field_count = array_length(doc, fields);
            for (uint32_t f = 0; f < field_count; ++f) {
                uint32_t field = optics_sc_json_array_at(doc, fields, f);
                char fsemantic[64] = "";
                (void)optics_sc_json_string_at(doc, field, "semanticName", fsemantic,
                                               sizeof fsemantic);
                if (starts_with_ci(fsemantic, "SV_"))
                    continue;
                char binding_kind[32] = "";
                if (!optics_sc_json_string_at(doc, field, "binding.kind", binding_kind,
                                              sizeof binding_kind) ||
                    strcmp(binding_kind, "varyingInput") != 0)
                    continue;
                uint32_t location = 0;
                char name[64] = "";
                if (!optics_sc_json_uint_at(doc, field, "binding.index", &location) ||
                    !optics_sc_json_string_at(doc, field, "name", name, sizeof name)) {
                    set_error(error, error_size, "vertex input field %u has no location/name", f);
                    return false;
                }
                if (!reflect_vertex_input(artifact, doc, field, location, name, error, error_size))
                    return false;
            }
            continue;
        }

        char binding_kind[32] = "";
        if (!optics_sc_json_string_at(doc, parameter, "binding.kind", binding_kind,
                                      sizeof binding_kind) ||
            strcmp(binding_kind, "varyingInput") != 0)
            continue;

        uint32_t location = 0;
        char name[64] = "";
        if (!optics_sc_json_uint_at(doc, parameter, "binding.index", &location) ||
            !optics_sc_json_string_at(doc, parameter, "name", name, sizeof name)) {
            set_error(error, error_size, "vertex input %u has no location/name", i);
            return false;
        }
        if (!reflect_vertex_input(artifact, doc, parameter, location, name, error, error_size))
            return false;
    }

    /* Deterministic output order: an artifact must not depend on whatever order
     * Slang happened to emit. */
    for (uint32_t i = 1; i < artifact->vertex_input_count; ++i) {
        optics_sc_vertex_input key = artifact->vertex_inputs[i];
        uint32_t j = i;
        while (j > 0 && artifact->vertex_inputs[j - 1].location > key.location) {
            artifact->vertex_inputs[j] = artifact->vertex_inputs[j - 1];
            --j;
        }
        artifact->vertex_inputs[j] = key;
    }
    return true;
}

/* Slang's reflection JSON has been observed to report offset 0 for a pointer
 * field spelled with [[vk::offset(N)]] even though the emitted SPIR-V carries
 * offset N. Reflection is the convenient source, but SPIR-V is the authority
 * the driver reads, so the two are compared here. A disagreement is a build
 * error that tells the author to spell padding as fields (ADR-0199). */
static bool spirv_push_layout(const optics_sc_artifact *artifact, uint32_t *offsets,
                              uint32_t *out_members, char *error, size_t error_size) {
    enum {
        SPIRV_OP_TYPE_STRUCT = 30,
        SPIRV_OP_TYPE_POINTER = 32,
        SPIRV_OP_VARIABLE = 59,
        SPIRV_OP_MEMBER_DECORATE = 72,
        SPIRV_STORAGE_PUSH_CONSTANT = 9,
        SPIRV_DECORATION_OFFSET = 35,
    };
    const uint32_t *words = artifact->spirv;
    uint32_t count = artifact->spirv_words;
    if (!words || count < 5)
        return true; /* no bytecode to inspect */

    uint32_t pointer_id = 0;
    for (uint32_t i = 5; i < count;) {
        uint32_t word = words[i];
        uint32_t opcode = word & 0xffffu;
        uint32_t length = word >> 16;
        if (length == 0 || i + length > count)
            break;
        if (opcode == SPIRV_OP_VARIABLE && length >= 4 &&
            words[i + 3] == SPIRV_STORAGE_PUSH_CONSTANT) {
            if (pointer_id != 0) {
                set_error(error, error_size,
                          "SPIR-V declares more than one push-constant variable; one entry point "
                          "may have one block");
                return false;
            }
            pointer_id = words[i + 1];
        }
        i += length;
    }
    if (pointer_id == 0) {
        *out_members = 0;
        return true; /* the shader uses no push constants */
    }

    uint32_t struct_id = 0;
    for (uint32_t i = 5; i < count;) {
        uint32_t word = words[i];
        uint32_t opcode = word & 0xffffu;
        uint32_t length = word >> 16;
        if (length == 0 || i + length > count)
            break;
        if (opcode == SPIRV_OP_TYPE_POINTER && length >= 4 && words[i + 1] == pointer_id) {
            struct_id = words[i + 3];
            break;
        }
        i += length;
    }
    if (struct_id == 0) {
        set_error(error, error_size,
                  "the push-constant variable's pointer type is not declared in SPIR-V");
        return false;
    }

    uint32_t members = 0;
    for (uint32_t i = 5; i < count;) {
        uint32_t word = words[i];
        uint32_t opcode = word & 0xffffu;
        uint32_t length = word >> 16;
        if (length == 0 || i + length > count)
            break;
        if (opcode == SPIRV_OP_TYPE_STRUCT && length >= 2 && words[i + 1] == struct_id) {
            members = length - 2u;
            break;
        }
        i += length;
    }
    if (members > OPTICS_SC_MAX_PUSH_FIELDS) {
        set_error(error, error_size, "SPIR-V push struct has %u members; the tool supports %u",
                  members, (uint32_t)OPTICS_SC_MAX_PUSH_FIELDS);
        return false;
    }

    bool seen[OPTICS_SC_MAX_PUSH_FIELDS] = {};
    for (uint32_t i = 5; i < count;) {
        uint32_t word = words[i];
        uint32_t opcode = word & 0xffffu;
        uint32_t length = word >> 16;
        if (length == 0 || i + length > count)
            break;
        if (opcode == SPIRV_OP_MEMBER_DECORATE && length >= 5 && words[i + 1] == struct_id &&
            words[i + 3] == SPIRV_DECORATION_OFFSET) {
            uint32_t member = words[i + 2];
            if (member >= members) {
                set_error(error, error_size,
                          "SPIR-V decorates member %u of a %u-member push struct", member, members);
                return false;
            }
            offsets[member] = words[i + 4];
            seen[member] = true;
        }
        i += length;
    }
    for (uint32_t i = 0; i < members; ++i) {
        if (!seen[i]) {
            set_error(error, error_size, "SPIR-V push struct member %u has no Offset decoration",
                      i);
            return false;
        }
    }
    *out_members = members;
    return true;
}

static bool check_push_layout_against_spirv(const optics_sc_artifact *artifact, char *error,
                                            size_t error_size) {
    if (!artifact->has_push)
        return true;
    uint32_t spirv_offsets[OPTICS_SC_MAX_PUSH_FIELDS] = {};
    uint32_t members = 0;
    if (!spirv_push_layout(artifact, spirv_offsets, &members, error, error_size))
        return false;
    if (members == 0) {
        /* The shader declares a block but never reads it, so Slang removed the
         * push variable. There is no bytecode offset to disagree with; the
         * declared extent stays in the artifact for a host that sizes its own
         * pipeline layout from it. */
        return true;
    }
    if (members != artifact->push_field_count) {
        set_error(error, error_size,
                  "reflection lists %u push fields but SPIR-V has %u members; the shader's block "
                  "and the reflected block disagree",
                  artifact->push_field_count, members);
        return false;
    }
    for (uint32_t i = 0; i < members; ++i) {
        const optics_sc_push_field *field = &artifact->push_fields[i];
        if (field->offset != spirv_offsets[i]) {
            set_error(error, error_size,
                      "push field '%s': reflection reports offset %u but SPIR-V places it at %u; "
                      "spell padding as explicit fields instead of [[vk::offset]]",
                      field->name, field->offset, spirv_offsets[i]);
            return false;
        }
    }
    return true;
}

static const char *scalar_enum_for(const char *scalar) {
    if (strcmp(scalar, "float32") == 0)
        return "OPTICS_GFX_SHADER_SCALAR_FLOAT32";
    if (strcmp(scalar, "int32") == 0)
        return "OPTICS_GFX_SHADER_SCALAR_SINT32";
    if (strcmp(scalar, "uint32") == 0)
        return "OPTICS_GFX_SHADER_SCALAR_UINT32";
    return nullptr;
}

static bool add_varying(optics_sc_varying *list, uint32_t *count, const optics_sc_json_doc *doc,
                        uint32_t field, uint32_t location, const char *name, char *error,
                        size_t error_size) {
    if (*count >= OPTICS_SC_MAX_VERTEX_INPUTS) {
        set_error(error, error_size, "more than %u varyings; gfx supports %u",
                  (uint32_t)OPTICS_SC_MAX_VERTEX_INPUTS, (uint32_t)OPTICS_SC_MAX_VERTEX_INPUTS);
        return false;
    }
    for (uint32_t i = 0; i < *count; ++i) {
        if (list[i].location == location) {
            set_error(error, error_size,
                      "varyings '%s' and '%s' both use location %u; locations are unique",
                      list[i].name, name, location);
            return false;
        }
    }

    char type_kind[24] = "";
    if (!optics_sc_json_string_at(doc, field, "type.kind", type_kind, sizeof type_kind)) {
        set_error(error, error_size, "varying '%s' has no reflected type", name);
        return false;
    }
    if (strcmp(type_kind, "scalar") != 0 && strcmp(type_kind, "vector") != 0) {
        set_error(error, error_size,
                  "varying '%s' is a %s; use a scalar or a 1..4-component vector", name, type_kind);
        return false;
    }

    uint32_t components = 1;
    const char *scalar_path = "type.scalarType";
    if (strcmp(type_kind, "vector") == 0) {
        scalar_path = "type.elementType.scalarType";
        if (!optics_sc_json_uint_at(doc, field, "type.elementCount", &components)) {
            set_error(error, error_size, "varying '%s' has no vector length", name);
            return false;
        }
    }
    if (components < 1 || components > 4) {
        set_error(error, error_size, "varying '%s' has %u components; use 1..4", name, components);
        return false;
    }

    char scalar[16] = "";
    if (!optics_sc_json_string_at(doc, field, scalar_path, scalar, sizeof scalar)) {
        set_error(error, error_size, "varying '%s' has no scalar type", name);
        return false;
    }
    const char *scalar_enum = scalar_enum_for(scalar);
    if (!scalar_enum) {
        set_error(error, error_size,
                  "varying '%s' is %s; gfx supports float32/int32/uint32 varyings", name, scalar);
        return false;
    }

    optics_sc_varying *out = &list[(*count)++];
    (void)snprintf(out->name, sizeof out->name, "%s", name);
    out->location = location;
    out->components = components;
    (void)snprintf(out->scalar_name, sizeof out->scalar_name, "%s", scalar);
    out->scalar_enum = scalar_enum;
    return true;
}

static void sort_varyings(optics_sc_varying *list, uint32_t count) {
    for (uint32_t i = 1; i < count; ++i) {
        optics_sc_varying key = list[i];
        uint32_t j = i;
        while (j > 0 && list[j - 1].location > key.location) {
            list[j] = list[j - 1];
            --j;
        }
        list[j] = key;
    }
}

static bool reflect_vertex_outputs(optics_sc_artifact *artifact, const optics_sc_json_doc *doc,
                                   uint32_t entry, char *error, size_t error_size) {
    uint32_t result = optics_sc_json_path(doc, entry, "result");
    if (result == UINT32_MAX)
        return true;

    char result_kind[24] = "";
    if (!optics_sc_json_string_at(doc, result, "type.kind", result_kind, sizeof result_kind))
        return true;

    if (strcmp(result_kind, "struct") == 0) {
        uint32_t fields = optics_sc_json_path(doc, result, "type.fields");
        uint32_t field_count = fields == UINT32_MAX ? 0 : array_length(doc, fields);
        for (uint32_t f = 0; f < field_count; ++f) {
            uint32_t field = optics_sc_json_array_at(doc, fields, f);
            char semantic[64] = "";
            char binding_kind[32] = "";
            (void)optics_sc_json_string_at(doc, field, "semanticName", semantic, sizeof semantic);
            (void)optics_sc_json_string_at(doc, field, "binding.kind", binding_kind,
                                           sizeof binding_kind);
            if (starts_with_ci(semantic, "SV_"))
                continue;
            if (strcmp(binding_kind, "varyingOutput") != 0)
                continue;
            uint32_t location = 0;
            char name[64] = "";
            if (!optics_sc_json_uint_at(doc, field, "binding.index", &location) ||
                !optics_sc_json_string_at(doc, field, "name", name, sizeof name)) {
                set_error(error, error_size, "vertex output field %u has no location/name", f);
                return false;
            }
            if (!add_varying(artifact->vertex_outputs, &artifact->vertex_output_count, doc, field,
                             location, name, error, error_size))
                return false;
        }
    } else if (strcmp(result_kind, "vector") == 0 || strcmp(result_kind, "scalar") == 0) {
        char semantic[64] = "";
        char binding_kind[32] = "";
        (void)optics_sc_json_string_at(doc, result, "semanticName", semantic, sizeof semantic);
        (void)optics_sc_json_string_at(doc, result, "binding.kind", binding_kind,
                                       sizeof binding_kind);
        if (!starts_with_ci(semantic, "SV_") && strcmp(binding_kind, "varyingOutput") == 0) {
            uint32_t location = 0;
            char name[64] = "result";
            (void)optics_sc_json_uint_at(doc, result, "binding.index", &location);
            (void)optics_sc_json_string_at(doc, result, "name", name, sizeof name);
            if (!add_varying(artifact->vertex_outputs, &artifact->vertex_output_count, doc, result,
                             location, name, error, error_size))
                return false;
        }
    }

    sort_varyings(artifact->vertex_outputs, artifact->vertex_output_count);
    return true;
}

static bool reflect_fragment_inputs(optics_sc_artifact *artifact, const optics_sc_json_doc *doc,
                                    uint32_t entry, char *error, size_t error_size) {
    uint32_t params = optics_sc_json_path(doc, entry, "parameters");
    if (params == UINT32_MAX)
        return true;

    uint32_t parameter_count = array_length(doc, params);
    for (uint32_t i = 0; i < parameter_count; ++i) {
        uint32_t parameter = optics_sc_json_array_at(doc, params, i);
        char semantic[64] = "";
        (void)optics_sc_json_string_at(doc, parameter, "semanticName", semantic, sizeof semantic);
        if (starts_with_ci(semantic, "SV_"))
            continue;

        char type_kind[24] = "";
        if (!optics_sc_json_string_at(doc, parameter, "type.kind", type_kind, sizeof type_kind))
            continue;

        if (strcmp(type_kind, "struct") == 0) {
            uint32_t fields = optics_sc_json_path(doc, parameter, "type.fields");
            uint32_t field_count = fields == UINT32_MAX ? 0 : array_length(doc, fields);
            for (uint32_t f = 0; f < field_count; ++f) {
                uint32_t field = optics_sc_json_array_at(doc, fields, f);
                char fsemantic[64] = "";
                char binding_kind[32] = "";
                (void)optics_sc_json_string_at(doc, field, "semanticName", fsemantic,
                                               sizeof fsemantic);
                (void)optics_sc_json_string_at(doc, field, "binding.kind", binding_kind,
                                               sizeof binding_kind);
                if (starts_with_ci(fsemantic, "SV_"))
                    continue;
                if (strcmp(binding_kind, "varyingInput") != 0)
                    continue;
                uint32_t location = 0;
                char name[64] = "";
                if (!optics_sc_json_uint_at(doc, field, "binding.index", &location) ||
                    !optics_sc_json_string_at(doc, field, "name", name, sizeof name)) {
                    set_error(error, error_size, "fragment input field %u has no location/name", f);
                    return false;
                }
                if (!add_varying(artifact->fragment_inputs, &artifact->fragment_input_count, doc,
                                 field, location, name, error, error_size))
                    return false;
            }
            continue;
        }

        char binding_kind[32] = "";
        if (!optics_sc_json_string_at(doc, parameter, "binding.kind", binding_kind,
                                      sizeof binding_kind) ||
            strcmp(binding_kind, "varyingInput") != 0)
            continue;
        uint32_t location = 0;
        char name[64] = "";
        if (!optics_sc_json_uint_at(doc, parameter, "binding.index", &location) ||
            !optics_sc_json_string_at(doc, parameter, "name", name, sizeof name)) {
            set_error(error, error_size, "fragment input %u has no location/name", i);
            return false;
        }
        if (!add_varying(artifact->fragment_inputs, &artifact->fragment_input_count, doc, parameter,
                         location, name, error, error_size))
            return false;
    }

    sort_varyings(artifact->fragment_inputs, artifact->fragment_input_count);
    return true;
}

static bool reflect_fragment_outputs(optics_sc_artifact *artifact, const optics_sc_json_doc *doc,
                                     uint32_t entry, char *error, size_t error_size) {
    uint32_t result = optics_sc_json_path(doc, entry, "result");
    if (result == UINT32_MAX) {
        artifact->color_output_count = 0;
        return true;
    }

    char result_kind[24] = "";
    if (!optics_sc_json_string_at(doc, result, "type.kind", result_kind, sizeof result_kind)) {
        set_error(error, error_size, "fragment entry point result has no reflected type");
        return false;
    }

    uint32_t outputs = 0;
    if (strcmp(result_kind, "struct") == 0) {
        uint32_t fields = optics_sc_json_path(doc, result, "type.fields");
        uint32_t field_count = fields == UINT32_MAX ? 0 : array_length(doc, fields);
        for (uint32_t f = 0; f < field_count; ++f) {
            uint32_t field = optics_sc_json_array_at(doc, fields, f);
            char semantic[64] = "";
            char binding_kind[32] = "";
            (void)optics_sc_json_string_at(doc, field, "semanticName", semantic, sizeof semantic);
            (void)optics_sc_json_string_at(doc, field, "binding.kind", binding_kind,
                                           sizeof binding_kind);
            if (starts_with_ci(semantic, "SV_DEPTH"))
                continue;
            if (starts_with_ci(semantic, "SV_TARGET") || strcmp(binding_kind, "varyingOutput") == 0)
                outputs++;
        }
    } else if (strcmp(result_kind, "vector") == 0 || strcmp(result_kind, "scalar") == 0) {
        outputs = 1;
    }

    if (outputs != 1) {
        set_error(error, error_size,
                  "fragment entry point '%s' writes %u colour outputs; gfx graphics pipelines "
                  "expose exactly one colour attachment (return one SV_Target value)",
                  artifact->entry_point, outputs);
        return false;
    }
    artifact->color_output_count = outputs;
    return true;
}

bool optics_sc_reflect(optics_sc_artifact *artifact, const optics_sc_json_doc *doc,
                       const optics_sc_contract *contract, optics_sc_stage expected, char *error,
                       size_t error_size) {
    const uint32_t root = 0;
    artifact->contract_abi = contract->abi;

    /* ---- entry point ------------------------------------------------- */
    uint32_t entry_points = optics_sc_json_path(doc, root, "entryPoints");
    if (entry_points == UINT32_MAX) {
        set_error(error, error_size,
                  "reflection has no entryPoints: is the source a shader module?");
        return false;
    }
    uint32_t entry_count = array_length(doc, entry_points);
    if (entry_count == 0) {
        set_error(error, error_size, "reflection lists no entry points");
        return false;
    }
    if (entry_count > 1) {
        set_error(error, error_size,
                  "reflection lists %u entry points; compile one entry point per artifact "
                  "(-entry) so a module names exactly one",
                  entry_count);
        return false;
    }
    uint32_t entry = optics_sc_json_array_at(doc, entry_points, 0);
    if (!optics_sc_json_string_at(doc, entry, "name", artifact->entry_point,
                                  sizeof artifact->entry_point)) {
        set_error(error, error_size, "reflection entry point has no name");
        return false;
    }

    char stage_text[32];
    if (!optics_sc_json_string_at(doc, entry, "stage", stage_text, sizeof stage_text)) {
        set_error(error, error_size, "reflection entry point has no stage");
        return false;
    }
    optics_sc_stage stage = OPTICS_SC_STAGE_COMPUTE;
    if (!optics_sc_stage_parse(stage_text, &stage)) {
        set_error(error, error_size, "entry point '%s' has unsupported stage '%s'",
                  artifact->entry_point, stage_text);
        return false;
    }
    if (stage != expected) {
        set_error(error, error_size, "entry point '%s' is a %s shader but --stage %s was requested",
                  artifact->entry_point, stage_text, optics_sc_stage_name(expected));
        return false;
    }
    artifact->stage = stage;

    if (stage == OPTICS_SC_STAGE_VERTEX) {
        if (!reflect_vertex_inputs(artifact, doc, entry, error, error_size) ||
            !reflect_vertex_outputs(artifact, doc, entry, error, error_size))
            return false;
    } else if (stage == OPTICS_SC_STAGE_FRAGMENT) {
        if (!reflect_fragment_inputs(artifact, doc, entry, error, error_size) ||
            !reflect_fragment_outputs(artifact, doc, entry, error, error_size))
            return false;
    }

    if (stage == OPTICS_SC_STAGE_COMPUTE) {
        uint32_t group = optics_sc_json_path(doc, entry, "threadGroupSize");
        uint32_t components = group == UINT32_MAX ? 0 : array_length(doc, group);
        if (components < 3) {
            set_error(error, error_size,
                      "compute entry point '%s' has no reflected threadGroupSize; "
                      "declare [numthreads(x, y, z)]",
                      artifact->entry_point);
            return false;
        }
        for (uint32_t i = 0; i < 3; ++i) {
            if (!optics_sc_json_uint(doc, optics_sc_json_array_at(doc, group, i),
                                     &artifact->workgroup[i]) ||
                artifact->workgroup[i] == 0) {
                set_error(error, error_size,
                          "compute entry point '%s' has a zero workgroup dimension",
                          artifact->entry_point);
                return false;
            }
        }
        artifact->has_workgroup = true;
    }

    /* ---- descriptor bindings ---------------------------------------- */
    uint32_t parameters = optics_sc_json_path(doc, root, "parameters");
    if (parameters == UINT32_MAX) {
        set_error(error, error_size, "reflection has no parameters array");
        return false;
    }
    bool seen_sampled = false, seen_storage = false, seen_sampler = false, seen_buffer = false;
    uint32_t parameter_count = array_length(doc, parameters);
    for (uint32_t i = 0; i < parameter_count; ++i) {
        uint32_t parameter = optics_sc_json_array_at(doc, parameters, i);
        char binding_kind[32];
        if (!optics_sc_json_string_at(doc, parameter, "binding.kind", binding_kind,
                                      sizeof binding_kind))
            continue;
        if (strcmp(binding_kind, "descriptorTableSlot") != 0)
            continue;
        uint32_t index = 0;
        if (!optics_sc_json_uint_at(doc, parameter, "binding.index", &index))
            continue;

        if (index == contract->binding_sampled_image) {
            seen_sampled = true;
        } else if (index == contract->binding_storage_image) {
            seen_storage = true;
            if (!optics_sc_json_string_at(doc, parameter, "format", artifact->storage_format,
                                          sizeof artifact->storage_format)) {
                set_error(error, error_size,
                          "the storage-image binding (%u) has no reflected image format; "
                          "declare it with [[vk::image_format(\"rgba8\")]] or as RWTexture2D",
                          index);
                return false;
            }
        } else if (index == contract->binding_sampler) {
            seen_sampler = true;
        } else if (index == contract->binding_storage_buffer) {
            seen_buffer = true;
        } else {
            set_error(error, error_size,
                      "binding %u is outside the published contract (bindings %u..%u); "
                      "the descriptor set is not yours to extend",
                      index, contract->binding_sampled_image, contract->binding_count - 1u);
            return false;
        }
    }

    /* A shader may legitimately declare no descriptor at all: a vertex-only
     * pipeline, or a compute kernel that addresses everything through a
     * push-constant buffer device address. What it may not do is open a binding
     * outside the published contract, which the loop above rejects. */
    (void)seen_sampled;
    (void)seen_sampler;
    (void)seen_buffer;
    if (seen_storage) {
        artifact->storage_format_enum = optics_sc_storage_format_enum(artifact->storage_format);
        if (!artifact->storage_format_enum) {
            set_error(error, error_size,
                      "storage-image format '%s' has no optics_gfx_format; supported: "
                      "rgba8, rgba16f, rgba32f",
                      artifact->storage_format);
            return false;
        }
        (void)snprintf(artifact->storage_format_enum_name,
                       sizeof artifact->storage_format_enum_name, "%s",
                       artifact->storage_format_enum);
    }

    /* ---- push constants --------------------------------------------- */
    for (uint32_t i = 0; i < parameter_count; ++i) {
        uint32_t parameter = optics_sc_json_array_at(doc, parameters, i);
        char kind[32];
        if (!optics_sc_json_string_at(doc, parameter, "binding.kind", kind, sizeof kind))
            continue;
        if (strcmp(kind, "pushConstantBuffer") != 0)
            continue;

        uint32_t fields = optics_sc_json_path(doc, parameter, "type.elementType.fields");
        if (fields == UINT32_MAX) {
            set_error(error, error_size,
                      "the push-constant block is not a struct with reflected fields");
            return false;
        }
        uint32_t field_count = array_length(doc, fields);
        if (field_count > OPTICS_SC_MAX_PUSH_FIELDS) {
            set_error(error, error_size, "push block has %u fields; the tool supports %u",
                      field_count, (uint32_t)OPTICS_SC_MAX_PUSH_FIELDS);
            return false;
        }
        /* The byte extent is reflection arithmetic and needs no C type mapping:
         * every field reports its own offset, size and alignment, so the block
         * ends at round_up(furthest offset + size, block alignment) — the same
         * figure C's `sizeof` produces. That matters because a host struct is
         * pushed whole: a caller whose `push_bytes` is its own `sizeof` must not
         * be rejected by a range one padding byte short (ADR-0197).
         *
         * This gate runs for every shader, including the ones whose host layout
         * is hand-owned (the canvas union), because exceeding the budget is
         * never legitimate. */
        uint32_t reflected_end = 0;
        uint32_t block_align = 1;
        for (uint32_t f = 0; f < field_count; ++f) {
            uint32_t field = optics_sc_json_array_at(doc, fields, f);
            uint32_t offset = 0, size = 0, alignment = 0;
            if (!optics_sc_json_uint_at(doc, field, "binding.offset", &offset) ||
                !optics_sc_json_uint_at(doc, field, "binding.size", &size)) {
                char name[64] = "";
                (void)optics_sc_json_string_at(doc, field, "name", name, sizeof name);
                set_error(error, error_size, "push field '%s' has no reflected offset/size", name);
                return false;
            }
            /* The first size entry carries the type's own alignment. */
            uint32_t sizes = optics_sc_json_path(doc, field, "type.sizes");
            uint32_t first =
                sizes == UINT32_MAX ? UINT32_MAX : optics_sc_json_array_at(doc, sizes, 0);
            if (first != UINT32_MAX)
                (void)optics_sc_json_uint_at(doc, first, "alignment", &alignment);
            if (alignment > block_align)
                block_align = alignment;
            if (offset + size > reflected_end)
                reflected_end = offset + size;

            if (!artifact->want_push_struct) {
                /* The host owns this layout (the canvas union), so no C struct
                 * is generated — but the reflected field offsets are still
                 * emitted, and the host static_asserts its own members against
                 * them (ADR-0199). */
                optics_sc_push_field *out = &artifact->push_fields[artifact->push_field_count];
                if (!optics_sc_json_string_at(doc, field, "name", out->name, sizeof out->name)) {
                    set_error(error, error_size, "push field %u has no name", f);
                    return false;
                }
                out->c_type[0] = '\0';
                out->vector_length = 0;
                out->offset = offset;
                out->size = size;
                artifact->push_field_count++;
            }
        }
        uint32_t reflected_bytes = round_up(reflected_end, block_align);
        artifact->has_push = true;
        artifact->push_bytes = reflected_bytes;
        if (reflected_bytes > contract->push_constant_bytes) {
            set_error(error, error_size,
                      "the push block is %u bytes; the contract guarantees %u "
                      "(OPTICS_GFX_SHADER_PUSH_CONSTANT_BYTES). Shrink the block or move the "
                      "payload into a bindless storage buffer (ADR-0182)",
                      reflected_bytes, contract->push_constant_bytes);
            return false;
        }
        if (!artifact->want_push_struct) {
            /* The caller keeps a shared layout (canvas). The extent and the
             * reflected offsets are the whole contract this header states. */
            if (!check_push_layout_against_spirv(artifact, error, error_size))
                return false;
            break;
        }

        uint32_t cursor = 0;
        uint32_t struct_align = 1;
        for (uint32_t f = 0; f < field_count; ++f) {
            uint32_t field = optics_sc_json_array_at(doc, fields, f);
            optics_sc_push_field *out = &artifact->push_fields[artifact->push_field_count];

            if (!optics_sc_json_string_at(doc, field, "name", out->name, sizeof out->name)) {
                set_error(error, error_size, "push field %u has no name", f);
                return false;
            }

            char type_kind[24];
            if (!optics_sc_json_string_at(doc, field, "type.kind", type_kind, sizeof type_kind)) {
                set_error(error, error_size, "push field '%s' has no type", out->name);
                return false;
            }
            /* A device address is a `Pointer<T>` in Slang and a `uint64_t` on
             * the host (`optics_gfx_buffer_device_address`). Both sides agree
             * on size and alignment, so it needs no guessing. */
            if (strcmp(type_kind, "pointer") == 0) {
                uint32_t reflected_offset = 0, reflected_size = 0;
                if (!optics_sc_json_uint_at(doc, field, "binding.offset", &reflected_offset) ||
                    !optics_sc_json_uint_at(doc, field, "binding.size", &reflected_size) ||
                    reflected_size != 8u) {
                    set_error(error, error_size,
                              "push field '%s' is a device address; a pointer must occupy 8 bytes",
                              out->name);
                    return false;
                }
                (void)snprintf(out->c_type, sizeof out->c_type, "uint64_t");
                out->vector_length = 0;
                out->offset = reflected_offset;
                out->size = 8;
                artifact->push_field_count++;
                cursor = reflected_offset + 8u;
                if (8u > struct_align)
                    struct_align = 8u;
                continue;
            }
            if (strcmp(type_kind, "scalar") != 0 && strcmp(type_kind, "vector") != 0) {
                set_error(error, error_size,
                          "push field '%s' is a %s; gfx push blocks accept scalars, vec2/vec4 "
                          "and device-address pointers, so the C layout is unambiguous "
                          "(ADR-0197)",
                          out->name, type_kind);
                return false;
            }

            /* Reflection puts the element type one level down for a vector
             * ("type.elementType.scalarType") and on the field for a scalar. */
            char scalar_text[24];
            const char *scalar_path = strcmp(type_kind, "vector") == 0
                                          ? "type.elementType.scalarType"
                                          : "type.scalarType";
            if (!optics_sc_json_string_at(doc, field, scalar_path, scalar_text,
                                          sizeof scalar_text)) {
                set_error(error, error_size, "push field '%s' has no scalar type", out->name);
                return false;
            }
            const scalar_type *scalar = find_scalar(scalar_text);
            if (!scalar) {
                set_error(error, error_size,
                          "push field '%s' uses Slang type '%s', which has no unambiguous C "
                          "counterpart; use float32/int32/uint32/int64/uint64/bool",
                          out->name, scalar_text);
                return false;
            }

            uint32_t vector_length = 0;
            if (strcmp(type_kind, "vector") == 0 &&
                !optics_sc_json_uint_at(doc, field, "type.elementCount", &vector_length)) {
                set_error(error, error_size, "push field '%s' has no vector length", out->name);
                return false;
            }
            if (vector_length == 3) {
                set_error(error, error_size,
                          "push field '%s' is a 3-component vector; std140 places the next field "
                          "at 16 bytes while C would place it at 12. Use a vec4 plus a scalar "
                          "instead (ADR-0197)",
                          out->name);
                return false;
            }
            if (vector_length != 0 && vector_length != 2 && vector_length != 4) {
                set_error(error, error_size,
                          "push field '%s' has %u components; only 2 and 4 are supported",
                          out->name, vector_length);
                return false;
            }

            uint32_t field_align = scalar->align;
            uint32_t field_size = scalar->size;
            if (vector_length) {
                field_size = scalar->size * vector_length;
                field_align = field_size; /* C's alignas form matches std140 for 2 and 4 */
            }

            uint32_t reflected_offset = 0, reflected_size = 0;
            if (!optics_sc_json_uint_at(doc, field, "binding.offset", &reflected_offset) ||
                !optics_sc_json_uint_at(doc, field, "binding.size", &reflected_size)) {
                set_error(error, error_size, "push field '%s' has no reflected offset/size",
                          out->name);
                return false;
            }

            uint32_t c_offset = round_up(cursor, field_align);
            if (c_offset != reflected_offset) {
                set_error(error, error_size,
                          "push field '%s': Slang places it at offset %u but the C struct would "
                          "place it at %u. Insert explicit padding in the Slang struct so the two "
                          "layouts agree (ADR-0197)",
                          out->name, reflected_offset, c_offset);
                return false;
            }
            if (reflected_size != field_size) {
                set_error(error, error_size,
                          "push field '%s': Slang reserves %u bytes but %s occupies %u in C",
                          out->name, reflected_size, scalar->c, field_size);
                return false;
            }
            cursor = c_offset + field_size;
            if (field_align > struct_align)
                struct_align = field_align;

            (void)snprintf(out->c_type, sizeof out->c_type, "%s", scalar->c);
            out->vector_length = vector_length;
            out->offset = reflected_offset;
            out->size = field_size;
            artifact->push_field_count++;
        }

        uint32_t c_size = round_up(cursor, struct_align);
        /* C rounds a struct's size up to its own alignment, and the extent above
         * was computed the same way, so the two must now be equal: a difference
         * means a field type whose C layout is not the layout reflection
         * described. */
        if (c_size != reflected_bytes || struct_align != block_align) {
            set_error(error, error_size,
                      "the push block is %u bytes in reflection but %u under C rules; a field "
                      "type has no unambiguous C counterpart (ADR-0197)",
                      reflected_bytes, c_size);
            return false;
        }
        if (c_size > contract->push_constant_bytes) {
            set_error(error, error_size,
                      "the push block is %u bytes under C rules; the contract guarantees %u "
                      "(OPTICS_GFX_SHADER_PUSH_CONSTANT_BYTES). Shrink the block or move the "
                      "payload into a bindless storage buffer (ADR-0182)",
                      c_size, contract->push_constant_bytes);
            return false;
        }
        artifact->push_bytes = c_size;
        if (!check_push_layout_against_spirv(artifact, error, error_size))
            return false;
        break;
    }

    return true;
}
