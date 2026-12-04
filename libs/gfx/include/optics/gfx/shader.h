/*
 * gfx/shader.h — a validated shader module (ADR-0197).
 *
 * A module is bytecode plus the facts that were reflected from it at build time
 * by `optics-sc`: the entry point, the stage, the push-constant extent, the
 * workgroup size, and the storage-image format the shader writes. Pipeline
 * factories take a module, so nothing about a shader is re-typed at a call site
 * and a disagreement is reported by name instead of as a black frame.
 *
 *   optics_sc emits <stem>.shader.h, which #embeds the bytecode and defines
 *   <STEM>_MODULE_DESC — a ready-made optics_gfx_shader_module_desc initialiser.
 *
 * Lifetime: a module is immutable and reference counted. A pipeline retains the
 * module it was built from until the pipeline is released, so a caller may drop
 * its own reference immediately after creating the pipeline.
 *
 * Modules are host-only: creation takes no device, so a module is not a GPU
 * resource per frame and holds a single small allocation (its own bookkeeping —
 * the bytecode is the caller's array, borrowed). It therefore does not appear in
 * the device allocation ledger; a leaked module is a host leak, not a GPU one.
 *
 * Validation performed by optics_gfx_shader_module_create (all failures name
 * the offending fact):
 *   - spirv is non-null, 4-byte aligned, and at least one word;
 *   - contract_abi equals OPTICS_GFX_SHADER_ABI of this library;
 *   - stage is a stage this API accepts;
 *   - push_constant_bytes does not exceed OPTICS_GFX_PUSH_CONSTANT_BYTES;
 *   - storage_format is OPTICS_GFX_FORMAT_UNDEFINED (the shader writes no
 *     storage image) or a format gfx can bind as a storage image.
 */

#ifndef OPTICS_GFX_SHADER_H
#define OPTICS_GFX_SHADER_H

#include <optics/gfx/core.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct optics_gfx_shader_module optics_gfx_shader_module;

typedef enum optics_gfx_shader_stage : uint32_t {
    OPTICS_GFX_SHADER_STAGE_VERTEX = 0,
    OPTICS_GFX_SHADER_STAGE_FRAGMENT = 1,
    OPTICS_GFX_SHADER_STAGE_COMPUTE = 2,
} optics_gfx_shader_stage;

/* What reflection established about a module. Every field is a constant baked
 * into the generated header, so a mismatch is a build error wherever it can be
 * one and a named error everywhere else. */
typedef struct optics_gfx_shader_info {
    /* OPTICS_GFX_SHADER_ABI the shader was compiled against
     * (<optics/gfx/shaders/optics_gfx_abi.h>). */
    uint32_t contract_abi;
    /* The storage-image format this shader writes through binding 1, or
     * OPTICS_GFX_FORMAT_UNDEFINED when it writes none. This is the fact that
     * makes a format mismatch detectable before a dispatch. */
    optics_gfx_format storage_format;
    /* Bytes of push constants the shader declares. A pipeline built from this
     * module is created with exactly this range. */
    uint16_t push_constant_bytes;
    /* Compute workgroup size from [numthreads(x, y, z)]; {0, 0, 0} for a
     * non-compute stage. Size a dispatch with it instead of a literal. */
    uint16_t workgroup[3];
    /* FNV-1a over the bytecode: the identity of the compiled shader, useful as
     * a cache key and for logging which artifact a process is running. */
    uint32_t content_hash;
} optics_gfx_shader_info;

typedef struct optics_gfx_shader_module_desc {
    optics_gfx_struct_type type; /* OPTICS_GFX_TYPE_SHADER_MODULE_DESC */
    const void *next;            /* must be nullptr */
    const uint32_t *spirv;       /* 4-byte aligned SPIR-V words */
    size_t spirv_word_count;
    const char *entry_point; /* nullptr ⇒ "main" */
    optics_gfx_shader_stage stage;
    /* Reflected facts. optics-sc emits these as a constant initialiser. */
    optics_gfx_shader_info info;
} optics_gfx_shader_module_desc;

#define OPTICS_GFX_SHADER_MODULE_DESC_INIT {.type = OPTICS_GFX_TYPE_SHADER_MODULE_DESC}

/* Errors:
 *   OPTICS_GFX_ERROR_INVALID_ARGUMENT — null out, wrong `type`, non-null `next`,
 *     null/misaligned/empty `spirv`, unknown `stage`, push extent above
 *     OPTICS_GFX_PUSH_CONSTANT_BYTES, or an unaccepted storage format.
 *   OPTICS_GFX_ERROR_UNSUPPORTED — `info.contract_abi` differs from this
 *     library's OPTICS_GFX_SHADER_ABI (the artifact was built against another
 *     version of the contract; rebuild it).
 *   OPTICS_GFX_ERROR_OUT_OF_MEMORY */
OPTICS_GFX_NODISCARD OPTICS_GFX_API optics_gfx_result optics_gfx_shader_module_create(
    const optics_gfx_shader_module_desc *desc, optics_gfx_shader_module **out);

OPTICS_GFX_NODISCARD OPTICS_GFX_API optics_gfx_shader_module *
optics_gfx_shader_module_retain(optics_gfx_shader_module *m);
OPTICS_GFX_API void optics_gfx_shader_module_release(optics_gfx_shader_module *m);

/* The reflected facts, by value. A null module yields an all-zero info. */
OPTICS_GFX_API optics_gfx_shader_info
optics_gfx_shader_module_info(const optics_gfx_shader_module *m);

/* Bytecode the module was created from — borrowed, valid while the module
 * lives. For a tool that lists artifacts or writes them to disk. */
OPTICS_GFX_API const uint32_t *optics_gfx_shader_module_spirv(const optics_gfx_shader_module *m,
                                                              size_t *out_word_count);

/* Entry point name (never null; "main" when the descriptor left it unset). */
OPTICS_GFX_API const char *optics_gfx_shader_module_entry_point(const optics_gfx_shader_module *m);

#ifdef __cplusplus
}
#endif

#endif /* OPTICS_GFX_SHADER_H */
