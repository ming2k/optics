/*
 * gfx/dev/reload.h — development-only shader hot reload (ADR-0197).
 *
 * NOT installed, NOT part of the ABI. Header path `libs/gfx/dev/`, not
 * `<optics/...>`, because a public header that `meson install` does not ship
 * would be a broken include tree (the purity gate rejects that). Compiled into
 * the library only under `-Ddev_shader_reload=true`, so an ordinary build
 * contains none of it and `liboptics_gfx` keeps its contract: no compiler, no
 * file I/O, no runtime parsing.
 *
 * A consumer builds from source with that option and includes `dev/reload.h`
 * from the source tree — that is the same audience as the inner loop it serves.
 *
 * The contract is deliberately small. It does not know what a "pass" is and it
 * does not rebuild anything for you: it reads bytecode from disk and creates a
 * module, and *you* publish the new pipeline and release the old one, which is
 * the same three lines the manual loop uses. A pipeline swapped that way is safe
 * with frames in flight — `tests/gfx/integration/test_pipeline_swap.c` is the
 * assertion behind that sentence.
 *
 * Typical inner loop, in an application that already builds pipelines from
 * generated artifacts:
 *
 *     // once per frame, while developing:
 *     optics_gfx_shader_module *fresh = nullptr;
 *     if (optics_gfx_dev_module_reload(&(optics_gfx_dev_module_reload_opts){
 *             .desc = &(optics_gfx_shader_module_desc)MY_EFFECT_COMP_MODULE_DESC,
 *             .spv_path = "/tmp/build/my_effect.comp.spv",
 *         }, &fresh) == OPTICS_GFX_OK) {
 *         optics_gfx_compute_pipeline *pipeline = nullptr;
 *         optics_gfx_compute_pipeline_create(d, &(optics_gfx_compute_pipeline_desc){
 *                 .type = OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC, .module = fresh}, &pipeline);
 *         optics_gfx_shader_module_release(fresh);
 *         optics_gfx_compute_pipeline *old = app->pipeline;
 *         app->pipeline = pipeline;          // publish
 *         optics_gfx_compute_pipeline_release(old);   // retires after in-flight work
 *     }
 *
 * The descriptor comes from the *generated header*, so the reflected facts
 * (push extent, storage format, workgroup) stay whatever `optics-sc` last
 * reported — this helper only replaces the bytes, which is exactly what changed
 * when the shader was edited. If the shader's push block changed too, rebuild
 * through optics-sc and regenerate the header: a reload that silently kept a
 * stale layout would defeat the point of reflecting it.
 */

#ifndef OPTICS_GFX_DEV_RELOAD_H
#define OPTICS_GFX_DEV_RELOAD_H

#include <optics/gfx/core.h>
#include <optics/gfx/shader.h>

/* Exported only from a library built with the option; an ordinary build has no
 * such symbol at all, which is what keeps it out of the ABI. */
#if defined(OPTICS_GFX_DEV_RELOAD)
#define OPTICS_GFX_DEV_API __attribute__((visibility("default")))
#else
#define OPTICS_GFX_DEV_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct optics_gfx_dev_module_reload_opts {
    /* Reflected facts, from the generated `<STEM>_MODULE_DESC`. Its `spirv` and
     * `spirv_word_count` fields are ignored: the bytecode comes from disk. */
    const optics_gfx_shader_module_desc *desc;
    /* Path to the freshly compiled `.spv`. */
    const char *spv_path;
} optics_gfx_dev_module_reload_opts;

/* Read `spv_path` and create a module from it plus `desc`'s reflected facts.
 * Returns OPTICS_GFX_ERROR_UNSUPPORTED when the file is not SPIR-V or its size is
 * not a whole number of words, and OPTICS_GFX_ERROR_OUT_OF_MEMORY when the file
 * cannot be staged. The caller owns the returned module. */
OPTICS_GFX_NODISCARD OPTICS_GFX_DEV_API optics_gfx_result optics_gfx_dev_module_reload(
    const optics_gfx_dev_module_reload_opts *opts, optics_gfx_shader_module **out);

#ifdef __cplusplus
}
#endif

#endif /* OPTICS_GFX_DEV_RELOAD_H */
