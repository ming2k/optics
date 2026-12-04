/*
 * Shader modules (ADR-0197).
 *
 * A module is the validated form of bytecode plus the facts optics-sc reflected
 * from it. It exists so a pipeline factory receives one thing that answers every
 * question a pipeline needs — entry point, stage, push extent, storage format —
 * instead of four loose fields, three of which are derivable and one of which is
 * not derivable at all.
 *
 * Validation here is the last line: the generated header already asserts the
 * contract ABI and the push extent at C compile time. What this function adds is
 * protection for a caller that did NOT use the generated header (a hand-built
 * descriptor, a Rust binding composing one from constants) and for a binary
 * that met an artifact built against another contract version at run time.
 */
#include "internal.h"
#include "shader_internal.h"

#include <optics/gfx/shader.h>

#include <stdatomic.h>
#include <stdlib.h>

struct optics_gfx_shader_module {
    atomic_uint ref_count;
    optics_gfx_shader_info info;
    const uint32_t *spirv;
    size_t spirv_words;
    const char *entry_point;
    optics_gfx_shader_stage stage;
    /* True when the module owns `spirv` (staged from a file) rather than
     * borrowing a generated header's static array. */
    bool owns_spirv;
};

/* A storage binding is declared with one pixel format per pipeline, so gfx can
 * only promise the formats it maps to a VkFormat (ADR-0069). A shader asking for
 * anything else would enumerate a binding whose format no image in the tree
 * has. */
static bool storage_format_supported(optics_gfx_format format) {
    switch (format) {
    case OPTICS_GFX_FORMAT_UNDEFINED: /* the shader writes no storage image */
    case OPTICS_GFX_FORMAT_RGBA8_UNORM:
    case OPTICS_GFX_FORMAT_RGBA16_SFLOAT:
    case OPTICS_GFX_FORMAT_RGBA32_SFLOAT:
        return true;
    default:
        return false;
    }
}

static bool stage_supported(optics_gfx_shader_stage stage) {
    return stage == OPTICS_GFX_SHADER_STAGE_VERTEX || stage == OPTICS_GFX_SHADER_STAGE_FRAGMENT ||
           stage == OPTICS_GFX_SHADER_STAGE_COMPUTE;
}

uint32_t optics_gfx_shader_vertex_format_components(optics_gfx_format format) {
    switch (format) {
    case OPTICS_GFX_FORMAT_R8_UNORM:
    case OPTICS_GFX_FORMAT_R32_SFLOAT:
        return 1;
    case OPTICS_GFX_FORMAT_RG32_SFLOAT:
        return 2;
    case OPTICS_GFX_FORMAT_RGB32_SFLOAT:
        return 3;
    case OPTICS_GFX_FORMAT_RGBA8_UNORM:
    case OPTICS_GFX_FORMAT_BGRA8_UNORM:
    case OPTICS_GFX_FORMAT_RGBA8_SRGB:
    case OPTICS_GFX_FORMAT_BGRA8_SRGB:
    case OPTICS_GFX_FORMAT_RGB10A2_UNORM:
    case OPTICS_GFX_FORMAT_RGBA16_SFLOAT:
    case OPTICS_GFX_FORMAT_RGBA32_SFLOAT:
        return 4;
    default:
        return 0;
    }
}

static bool varying_list_supported(const optics_gfx_shader_varying *list, uint32_t count) {
    if (count > OPTICS_GFX_SHADER_MAX_VARYINGS)
        return false;
    for (uint32_t i = 0; i < count; ++i) {
        if (list[i].components < 1u || list[i].components > 4u)
            return false;
        if (list[i].scalar != OPTICS_GFX_SHADER_SCALAR_FLOAT32 &&
            list[i].scalar != OPTICS_GFX_SHADER_SCALAR_SINT32 &&
            list[i].scalar != OPTICS_GFX_SHADER_SCALAR_UINT32)
            return false;
        for (uint32_t j = i + 1; j < count; ++j) {
            if (list[i].location == list[j].location)
                return false;
        }
    }
    return true;
}

static bool vertex_info_supported(const optics_gfx_shader_info *info) {
    if (info->vertex_input_count > OPTICS_GFX_SHADER_MAX_VERTEX_ATTRIBUTES)
        return false;
    if (!varying_list_supported(info->vertex_outputs, info->vertex_output_count))
        return false;
    for (uint32_t i = 0; i < info->vertex_input_count; ++i) {
        if (optics_gfx_shader_vertex_format_components(info->vertex_attributes[i].format) == 0)
            return false;
        for (uint32_t j = i + 1; j < info->vertex_input_count; ++j) {
            if (info->vertex_attributes[i].location == info->vertex_attributes[j].location)
                return false;
        }
    }
    return true;
}

static optics_gfx_result module_create(const optics_gfx_shader_module_desc *desc,
                                       optics_gfx_shader_module **out, bool take_ownership) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!desc || desc->type != OPTICS_GFX_TYPE_SHADER_MODULE_DESC || desc->next) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "shader module desc needs its type tag and a null `next`");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (!desc->spirv || desc->spirv_word_count == 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "shader module needs bytecode (spirv is null or empty)");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (((uintptr_t)desc->spirv % alignof(uint32_t)) != 0) {
        /* A byte array handed over unsized (e.g. Rust's include_bytes!, whose
         * array is align 1) lands here instead of in vkCreateShaderModule. */
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "spirv is not 4-byte aligned; pass uint32 words, not a byte array");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->spirv_word_count < 5u || desc->spirv[0] != 0x07230203u) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "spirv is not a SPIR-V module (missing magic/header)");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (!stage_supported(desc->stage)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "shader module stage is not vertex, fragment or compute");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->info.push_constant_bytes > OPTICS_GFX_PUSH_CONSTANT_BYTES) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "shader module declares more push constants than the guaranteed budget");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (!storage_format_supported(desc->info.storage_format)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "shader module declares a storage-image format gfx cannot bind");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (!vertex_info_supported(&desc->info)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "shader module declares an invalid vertex input list");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->stage != OPTICS_GFX_SHADER_STAGE_VERTEX && desc->info.vertex_input_count != 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "only a vertex module may declare vertex inputs");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->info.color_output_count > 1u) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "shader module declares more than one colour output; gfx exposes one");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->stage != OPTICS_GFX_SHADER_STAGE_FRAGMENT && desc->info.color_output_count != 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "only a fragment module may declare a colour output");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->stage != OPTICS_GFX_SHADER_STAGE_VERTEX && desc->info.vertex_output_count != 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "only a vertex module may declare vertex outputs");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->stage != OPTICS_GFX_SHADER_STAGE_FRAGMENT && desc->info.fragment_input_count != 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "only a fragment module may declare fragment inputs");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->stage == OPTICS_GFX_SHADER_STAGE_FRAGMENT &&
        !varying_list_supported(desc->info.fragment_inputs, desc->info.fragment_input_count)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "shader module declares an invalid fragment input list");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (desc->info.contract_abi != OPTICS_GFX_SHADER_ABI) {
        /* The artifact was compiled against another version of the published
         * contract. Refusing is the only safe answer: its push layout or binding
         * numbers may have moved. */
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "shader was compiled against a different shader contract; "
                        "rebuild it with the installed optics-gfx-shaders");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }

    /* Modules are immutable and device-independent: a descriptor is a copy of
     * constants plus a borrowed (static) byte array, so there is nothing to
     * allocate through a device ledger. */
    optics_gfx_shader_module *m = calloc(1, sizeof(*m));
    if (!m) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY, "shader module allocation failed");
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    atomic_init(&m->ref_count, 1u);
    m->info = desc->info;
    m->spirv = desc->spirv;
    m->spirv_words = desc->spirv_word_count;
    m->entry_point = desc->entry_point ? desc->entry_point : "main";
    m->stage = desc->stage;
    m->owns_spirv = take_ownership;
    *out = m;
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_shader_module_create(const optics_gfx_shader_module_desc *desc,
                                                  optics_gfx_shader_module **out) {
    return module_create(desc, out, false);
}

optics_gfx_result optics_gfx_shader_module_create_owning(const optics_gfx_shader_module_desc *desc,
                                                         uint32_t *spirv, size_t spirv_word_count,
                                                         optics_gfx_shader_module **out) {
    optics_gfx_shader_module_desc staged = desc ? *desc : (optics_gfx_shader_module_desc){};
    staged.spirv = spirv;
    staged.spirv_word_count = spirv_word_count;
    optics_gfx_result r = module_create(&staged, out, true);
    if (r != OPTICS_GFX_OK)
        free(spirv); /* ownership transfers only on success */
    return r;
}

optics_gfx_shader_module *optics_gfx_shader_module_retain(optics_gfx_shader_module *m) {
    if (m)
        atomic_fetch_add_explicit(&m->ref_count, 1u, memory_order_relaxed);
    return m;
}

void optics_gfx_shader_module_release(optics_gfx_shader_module *m) {
    if (!m)
        return;
    if (atomic_fetch_sub_explicit(&m->ref_count, 1u, memory_order_acq_rel) == 1u) {
        if (m->owns_spirv)
            free((void *)m->spirv);
        free(m);
    }
}

optics_gfx_shader_info optics_gfx_shader_module_info(const optics_gfx_shader_module *m) {
    return m ? m->info : (optics_gfx_shader_info){};
}

const uint32_t *optics_gfx_shader_module_spirv(const optics_gfx_shader_module *m,
                                               size_t *out_word_count) {
    if (out_word_count)
        *out_word_count = m ? m->spirv_words : 0;
    return m ? m->spirv : nullptr;
}

const char *optics_gfx_shader_module_entry_point(const optics_gfx_shader_module *m) {
    return m ? m->entry_point : "main";
}

/* ---- internal accessors (never installed) ------------------------- */

optics_gfx_shader_stage optics_gfx_shader_module_stage(const optics_gfx_shader_module *m) {
    return m ? m->stage : OPTICS_GFX_SHADER_STAGE_COMPUTE;
}

const uint32_t *optics_gfx_shader_module_words(const optics_gfx_shader_module *m,
                                               size_t *out_word_count) {
    if (out_word_count)
        *out_word_count = m ? m->spirv_words : 0;
    return m ? m->spirv : nullptr;
}

const char *optics_gfx_shader_module_entry(const optics_gfx_shader_module *m) {
    return m ? m->entry_point : "main";
}
