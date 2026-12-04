/*
 * Development-only shader reload (ADR-0197). Never installed.
 *
 * The whole implementation is "read a file, hand the words to the public module
 * constructor": the value is in *where* it lives, not in what it does. Keeping it
 * out of liboptics_gfx is what lets the shipped library promise no file I/O and
 * no runtime shader handling, while a developer still gets save-and-run.
 */
#include "../../dev/reload.h"

#include "../core/internal.h"
#include "../core/shader_internal.h"

#include <stdio.h>
#include <stdlib.h>

optics_gfx_result optics_gfx_dev_module_reload(const optics_gfx_dev_module_reload_opts *opts,
                                               optics_gfx_shader_module **out) {
    if (!opts || !out || !opts->desc || !opts->spv_path)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;

    FILE *file = fopen(opts->spv_path, "rb");
    if (!file) {
        optics_gfx_set_last_error(OPTICS_GFX_ERROR_INVALID_ARGUMENT, __func__, __FILE__, __LINE__,
                                  "cannot open the shader bytecode", 0);
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    long size = ftell(file);
    if (size <= 0 || (size % 4) != 0) {
        fclose(file);
        optics_gfx_set_last_error(OPTICS_GFX_ERROR_UNSUPPORTED, __func__, __FILE__, __LINE__,
                                  "the file is not a SPIR-V module", 0);
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    rewind(file);
    size_t words = (size_t)size / sizeof(uint32_t);
    uint32_t *bytecode = malloc(words * sizeof *bytecode);
    if (!bytecode) {
        fclose(file);
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    size_t read = fread(bytecode, sizeof *bytecode, words, file);
    fclose(file);
    if (read != words) {
        free(bytecode);
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    /* A word count alone is not evidence: a text file of a multiple-of-four
     * length would otherwise become a "module" that fails later, at pipeline
     * creation, with a driver message instead of a filename. */
    if (bytecode[0] != 0x07230203u) {
        free(bytecode);
        optics_gfx_set_last_error(OPTICS_GFX_ERROR_UNSUPPORTED, __func__, __FILE__, __LINE__,
                                  "the file does not start with the SPIR-V magic number", 0);
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }

    /* The staging array becomes the module's own: a module borrows bytecode by
     * contract, and this helper allocates it, so ownership has to transfer or the
     * buffer would have to be leaked to keep the borrow valid. */
    optics_gfx_result r = optics_gfx_shader_module_create_owning(opts->desc, bytecode, words, out);
    return r;
}
