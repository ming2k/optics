/*
 * Developer-loop shader reload (ADR-0197, phase 4).
 *
 * This test only exists in a tree configured with `-Ddev_shader_reload=true`. It
 * pins the helper that makes "edit the .slang file, see it" cheap without putting
 * a compiler or file I/O into the shipped library:
 *
 *   - a real `.spv` on disk becomes a module whose reflected facts match the
 *     artifact it was compiled from;
 *   - a pipeline built from a reloaded module runs, and replacing the pipeline
 *     while a frame is in flight is safe (the mechanism is asserted in
 *     `test_pipeline_swap.c`; here it is exercised through the reload path);
 *   - a file that is not SPIR-V is refused rather than accepted as an empty
 *     module.
 */
#include "gfx_test.h"
#include "optics_test.h"
#include <optics/gfx.h>
#include <optics/gfx/compute.h>
#include <optics/gfx/vulkan.h>

#include "../../../libs/gfx/dev/reload.h"

#include "fill_pattern.comp.shader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COUNT 256u

typedef struct fill_push {
    uint64_t out_buffer_address;
    uint32_t count;
    uint32_t _pad;
} fill_push;

/* Write the artifact's bytecode next to the test binary, the way a build system
 * would after `optics-sc build`. */
static bool write_bytes(const char *path, const uint32_t *words, size_t count) {
    FILE *file = fopen(path, "wb");
    if (!file)
        return false;
    size_t written = fwrite(words, sizeof *words, count, file);
    fclose(file);
    return written == count;
}

int main(void) {
    optics_gfx_device *d = optics_gfx_test_make_headless_device();
    if (!d) {
        fprintf(stderr, "test_dev_shader_reload: no Vulkan device; skipping\n");
        OT_SKIP("no Vulkan device");
    }

    char spv_path[512];
    (void)snprintf(spv_path, sizeof spv_path, "%s.dev-reload.spv",
                   getenv("MESON_BUILD_ROOT") ? getenv("MESON_BUILD_ROOT") : ".");
    OT_EXPECT(write_bytes(spv_path, FILL_PATTERN_COMP_SPIRV_WORDS, FILL_PATTERN_COMP_SPV_WORDS));

    optics_gfx_shader_module *module = nullptr;
    OT_EXPECT(optics_gfx_dev_module_reload(
                  &(optics_gfx_dev_module_reload_opts){
                      .desc = &(optics_gfx_shader_module_desc)FILL_PATTERN_COMP_MODULE_DESC,
                      .spv_path = spv_path,
                  },
                  &module) == OPTICS_GFX_OK);
    OT_EXPECT(module != nullptr);
    if (!module) {
        remove(spv_path);
        OT_REPORT();
        return 1;
    }

    /* The reloaded bytes are the same artifact, so the reflected facts the
     * generated header states are still the facts of this module. */
    size_t words = 0;
    const uint32_t *spirv = optics_gfx_shader_module_spirv(module, &words);
    OT_EXPECT(words == FILL_PATTERN_COMP_SPV_WORDS);
    OT_EXPECT(spirv != nullptr &&
              memcmp(spirv, FILL_PATTERN_COMP_SPIRV_WORDS, words * sizeof(uint32_t)) == 0);
    OT_EXPECT(optics_gfx_shader_module_info(module).push_constant_bytes ==
              FILL_PATTERN_COMP_PUSH_BYTES);

    /* ---- a pipeline from the reloaded module actually runs ------------ */
    optics_gfx_buffer *out_buf = nullptr;
    {
        optics_gfx_buffer_desc bd = OPTICS_GFX_BUFFER_DESC_INIT;
        bd.size = COUNT * sizeof(float);
        bd.usage = OPTICS_GFX_BUFFER_USAGE_STORAGE;
        bd.location = OPTICS_GFX_BUFFER_HOST_VISIBLE;
        bd.device_address = true;
        OT_EXPECT(optics_gfx_buffer_create(d, &bd, &out_buf) == OPTICS_GFX_OK);
    }
    optics_gfx_compute_pipeline *pipeline = nullptr;
    OT_EXPECT(optics_gfx_compute_pipeline_create(
                  d,
                  &(optics_gfx_compute_pipeline_desc){.type = OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC,
                                                      .module = module},
                  &pipeline) == OPTICS_GFX_OK);
    /* The pipeline retained the module; the developer loop's next reload will
     * release this reference, so drop ours now. */
    optics_gfx_shader_module_release(module);

    if (pipeline && out_buf) {
        const fill_push push = {.out_buffer_address = optics_gfx_buffer_device_address(out_buf),
                                .count = COUNT};
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        OT_EXPECT(optics_gfx_oneshot_begin(d, &cmd) == OPTICS_GFX_OK);
        optics_gfx_compute_dispatch(&(optics_gfx_compute_dispatch_opts){
            .cmd = cmd,
            .pipeline = pipeline,
            .push_constants = &push,
            .push_bytes = sizeof push,
            .group_x = (COUNT + FILL_PATTERN_COMP_WORKGROUP_X - 1u) / FILL_PATTERN_COMP_WORKGROUP_X,
            .group_y = 1,
            .group_z = 1,
        });
        OT_EXPECT(optics_gfx_oneshot_submit_and_end(d, cmd) == OPTICS_GFX_OK);
        optics_gfx_device_wait_idle(d);

        const float *data = (const float *)optics_gfx_buffer_mapped(out_buf);
        OT_EXPECT(data != nullptr);
        if (data) {
            /* fill_pattern writes i * 0.01f, so the shader provably ran. */
            OT_EXPECT(data[0] == 0.0f);
            OT_EXPECT(data[1] > 0.0099f && data[1] < 0.0101f);
            OT_EXPECT(data[COUNT - 1] > 2.54f && data[COUNT - 1] < 2.56f);
        }
    }
    if (pipeline)
        optics_gfx_compute_pipeline_release(pipeline);
    if (out_buf)
        optics_gfx_buffer_release(out_buf);

    /* ---- a junk file is refused, never accepted as an empty module ---- */
    {
        char junk_path[512];
        (void)snprintf(junk_path, sizeof junk_path, "%s.junk", spv_path);
        FILE *junk = fopen(junk_path, "wb");
        OT_EXPECT(junk != nullptr);
        if (junk) {
            fputs("0123456789abcdef", junk); /* 16 bytes, not SPIR-V */
            fclose(junk);
            optics_gfx_shader_module *bogus = nullptr;
            /* Deliberately 16 bytes — a multiple of the word size — so this case
             * tests the magic-number check rather than the length check: a length
             * check alone would accept it and fail later, in the driver. */
            OT_EXPECT(optics_gfx_dev_module_reload(
                          &(optics_gfx_dev_module_reload_opts){
                              .desc = &(optics_gfx_shader_module_desc)FILL_PATTERN_COMP_MODULE_DESC,
                              .spv_path = junk_path,
                          },
                          &bogus) == OPTICS_GFX_ERROR_UNSUPPORTED);
            OT_EXPECT(bogus == nullptr);
            remove(junk_path);
        }

        /* A missing path is refused too. */
        optics_gfx_shader_module *missing = nullptr;
        OT_EXPECT(optics_gfx_dev_module_reload(
                      &(optics_gfx_dev_module_reload_opts){
                          .desc = &(optics_gfx_shader_module_desc)FILL_PATTERN_COMP_MODULE_DESC,
                          .spv_path = "/nonexistent/optics/nope.spv",
                      },
                      &missing) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(missing == nullptr);
    }

    remove(spv_path);
    optics_gfx_device_release(d);
    return OT_REPORT();
}
