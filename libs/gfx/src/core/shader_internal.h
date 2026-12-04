/*
 * Internal shader-module surface. Never installed.
 *
 * The public API answers every question a *caller* asks. A pipeline factory
 * inside the library also needs two things the public surface does not expose —
 * the bytecode words and the stage — without a `size_t` out-parameter dance.
 */
#ifndef OPTICS_GFX_SHADER_INTERNAL_H
#define OPTICS_GFX_SHADER_INTERNAL_H

#include <optics/gfx/shader.h>

/* Stage the module was created for. */
optics_gfx_shader_stage optics_gfx_shader_module_stage(const optics_gfx_shader_module *m);

/* Bytecode words and entry point, for the two pipeline factories. A module
 * guarantees both non-null (create rejects an empty one). */
const uint32_t *optics_gfx_shader_module_words(const optics_gfx_shader_module *m,
                                               size_t *out_word_count);
const char *optics_gfx_shader_module_entry(const optics_gfx_shader_module *m);

/* Create a module that takes ownership of `spirv` (a heap array of
 * `spirv_word_count` words) and frees it with the module. The public API
 * borrows, because a generated header's bytecode is a static array; a caller that
 * *stages* bytecode (the dev reload helper reads it from disk) would otherwise
 * have to leak the staging buffer to keep the borrow valid. Ownership is
 * transferred only on success; on failure the caller still owns it. */
optics_gfx_result optics_gfx_shader_module_create_owning(const optics_gfx_shader_module_desc *desc,
                                                         uint32_t *spirv, size_t spirv_word_count,
                                                         optics_gfx_shader_module **out);

#endif /* OPTICS_GFX_SHADER_INTERNAL_H */
