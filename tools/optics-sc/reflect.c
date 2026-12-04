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
            /* The caller keeps a shared layout (canvas). The extent above is the
             * whole contract this header states. */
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
        break;
    }

    return true;
}
