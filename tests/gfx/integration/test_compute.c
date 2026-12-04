/*
 * Shader module + compute pipeline contract (ADR-0197).
 *
 * A shader module is the validated form of bytecode. Its whole purpose is that
 * the rejections below are *named* — each one is a fact reflection established,
 * so a caller learns which fact is wrong instead of watching a black frame.
 *
 * The pipeline cases then check that a factory accepts only the module shape it
 * can use. None of these reach the driver: a module that fails creation never
 * becomes a VkShaderModule, and a pipeline that fails these checks never reaches
 * vkCreateComputePipelines.
 */
#include "gfx_test.h"
#include "optics_test.h"
#include <optics/gfx.h>
#include <optics/gfx/compute.h>
#include <optics/gfx/shader.h>

/* Five words: the SPIR-V header, enough for the API to accept and never a real
 * module (the happy path with real bytecode lives in
 * examples/getting_started/custom_effect and in the effect tests, which build
 * from generated artifacts). */
static const uint32_t fake_spirv[5] = {0x07230203u, 0x00010000u, 0u, 0u, 0u};

static optics_gfx_shader_module_desc module_desc(optics_gfx_shader_stage stage) {
    optics_gfx_shader_module_desc desc = OPTICS_GFX_SHADER_MODULE_DESC_INIT;
    desc.spirv = fake_spirv;
    desc.spirv_word_count = 5;
    desc.stage = stage;
    desc.info = (optics_gfx_shader_info){.contract_abi = OPTICS_GFX_SHADER_ABI};
    return desc;
}

int main(void) {
    /* --- descriptor shape ----------------------------------------------- */
    {
        optics_gfx_shader_module *m = nullptr;
        OT_EXPECT(optics_gfx_shader_module_create(nullptr, &m) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(m == nullptr);

        optics_gfx_shader_module_desc desc = module_desc(OPTICS_GFX_SHADER_STAGE_COMPUTE);
        OT_EXPECT(optics_gfx_shader_module_create(&desc, nullptr) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);

        desc = module_desc(OPTICS_GFX_SHADER_STAGE_COMPUTE);
        desc.type = OPTICS_GFX_TYPE_UNKNOWN;
        OT_EXPECT(optics_gfx_shader_module_create(&desc, &m) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(m == nullptr);

        desc = module_desc(OPTICS_GFX_SHADER_STAGE_COMPUTE);
        desc.next = &desc;
        OT_EXPECT(optics_gfx_shader_module_create(&desc, &m) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(m == nullptr);
    }

    /* --- bytecode facts ------------------------------------------------- */
    {
        optics_gfx_shader_module *m = nullptr;

        optics_gfx_shader_module_desc desc = module_desc(OPTICS_GFX_SHADER_STAGE_COMPUTE);
        desc.spirv = nullptr;
        OT_EXPECT(optics_gfx_shader_module_create(&desc, &m) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);

        desc = module_desc(OPTICS_GFX_SHADER_STAGE_COMPUTE);
        desc.spirv_word_count = 0;
        OT_EXPECT(optics_gfx_shader_module_create(&desc, &m) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);

        /* A word array without the SPIR-V magic is not bytecode. */
        static const uint32_t not_spirv[5] = {0u, 0u, 0u, 0u, 0u};
        desc = module_desc(OPTICS_GFX_SHADER_STAGE_COMPUTE);
        desc.spirv = not_spirv;
        OT_EXPECT(optics_gfx_shader_module_create(&desc, &m) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(m == nullptr);

        desc = module_desc(OPTICS_GFX_SHADER_STAGE_COMPUTE);
        desc.spirv_word_count = 4;
        OT_EXPECT(optics_gfx_shader_module_create(&desc, &m) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);

        /* An unaligned buffer is the `include_bytes!` failure mode: the address
         * is checked here, so it never reaches vkCreateShaderModule. */
        desc = module_desc(OPTICS_GFX_SHADER_STAGE_COMPUTE);
        desc.spirv = (const uint32_t *)(const void *)((const char *)fake_spirv + 1);
        OT_EXPECT(optics_gfx_shader_module_create(&desc, &m) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(m == nullptr);
    }

    /* --- reflected facts the library cannot honour ----------------------- */
    {
        optics_gfx_shader_module *m = nullptr;

        optics_gfx_shader_module_desc desc = module_desc(OPTICS_GFX_SHADER_STAGE_COMPUTE);
        desc.stage = (optics_gfx_shader_stage)99;
        OT_EXPECT(optics_gfx_shader_module_create(&desc, &m) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);

        /* One byte past the published budget: refused at the module, so the
         * device-limit path in the pipeline factory stays unreachable. */
        desc = module_desc(OPTICS_GFX_SHADER_STAGE_COMPUTE);
        desc.info.push_constant_bytes = (uint16_t)(OPTICS_GFX_PUSH_CONSTANT_BYTES + 1u);
        OT_EXPECT(optics_gfx_shader_module_create(&desc, &m) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);

        desc = module_desc(OPTICS_GFX_SHADER_STAGE_COMPUTE);
        desc.info.storage_format = OPTICS_GFX_FORMAT_BGRA8_UNORM; /* not a storage format */
        OT_EXPECT(optics_gfx_shader_module_create(&desc, &m) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(m == nullptr);
    }

    /* --- an artifact built against another contract version -------------- */
    {
        optics_gfx_shader_module *m = nullptr;
        optics_gfx_shader_module_desc desc = module_desc(OPTICS_GFX_SHADER_STAGE_COMPUTE);
        desc.info.contract_abi = OPTICS_GFX_SHADER_ABI + 1u;
        OT_EXPECT(optics_gfx_shader_module_create(&desc, &m) == OPTICS_GFX_ERROR_UNSUPPORTED);
        OT_EXPECT(m == nullptr);
    }

    /* --- the accepted shape, and what it publishes ---------------------- */
    {
        optics_gfx_shader_module *m = nullptr;
        optics_gfx_shader_module_desc desc = module_desc(OPTICS_GFX_SHADER_STAGE_COMPUTE);
        desc.info.storage_format = OPTICS_GFX_FORMAT_RGBA16_SFLOAT;
        desc.info.push_constant_bytes = 32;
        desc.info.workgroup[0] = 8;
        desc.info.workgroup[1] = 8;
        desc.info.workgroup[2] = 1;
        desc.info.content_hash = 0xdeadbeefu;
        OT_EXPECT(optics_gfx_shader_module_create(&desc, &m) == OPTICS_GFX_OK);
        OT_EXPECT(m != nullptr);

        optics_gfx_shader_info info = optics_gfx_shader_module_info(m);
        OT_EXPECT(info.contract_abi == OPTICS_GFX_SHADER_ABI);
        OT_EXPECT(info.storage_format == OPTICS_GFX_FORMAT_RGBA16_SFLOAT);
        OT_EXPECT(info.push_constant_bytes == 32);
        OT_EXPECT(info.workgroup[0] == 8 && info.workgroup[1] == 8 && info.workgroup[2] == 1);
        OT_EXPECT(info.content_hash == 0xdeadbeefu);

        size_t words = 0;
        OT_EXPECT(optics_gfx_shader_module_spirv(m, &words) == fake_spirv);
        OT_EXPECT(words == 5);
        /* An unset entry point is "main", never null. */
        OT_EXPECT(strcmp(optics_gfx_shader_module_entry_point(m), "main") == 0);

        OT_EXPECT(optics_gfx_shader_module_retain(m) == m);
        optics_gfx_shader_module_release(m); /* drop the retain */
        optics_gfx_shader_module_release(m); /* final */

        /* A null module answers instead of crashing, so a caller can log. */
        OT_EXPECT(optics_gfx_shader_module_info(nullptr).contract_abi == 0);
        OT_EXPECT(optics_gfx_shader_module_spirv(nullptr, nullptr) == nullptr);
        OT_EXPECT(strcmp(optics_gfx_shader_module_entry_point(nullptr), "main") == 0);
        optics_gfx_shader_module_release(nullptr);
    }

    /* --- the pipeline factory accepts only a module it can use ----------- */
    {
        optics_gfx_compute_pipeline *p = nullptr;
        OT_EXPECT(optics_gfx_compute_pipeline_create(nullptr, nullptr, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(p == nullptr);

        optics_gfx_compute_pipeline_desc desc = OPTICS_GFX_COMPUTE_PIPELINE_DESC_INIT;
        /* No module at all. */
        OT_EXPECT(optics_gfx_compute_pipeline_create(nullptr, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(p == nullptr);

        /* A fragment-stage module is not a compute pipeline. Checked before any
         * device is touched, so it is assertable without a Vulkan ICD. */
        optics_gfx_shader_module *fragment = nullptr;
        optics_gfx_shader_module_desc fdesc = module_desc(OPTICS_GFX_SHADER_STAGE_FRAGMENT);
        OT_EXPECT(optics_gfx_shader_module_create(&fdesc, &fragment) == OPTICS_GFX_OK);
        desc.module = fragment;
        OT_EXPECT(optics_gfx_compute_pipeline_create(nullptr, &desc, &p) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(p == nullptr);
        optics_gfx_shader_module_release(fragment);
    }

    /* --- release-NULL is a no-op ---------------------------------------- */
    optics_gfx_compute_pipeline_release(nullptr);

    /* --- vk accessors on NULL return VK_NULL_HANDLE --------------------- */
    OT_EXPECT(optics_gfx_compute_pipeline_vk_pipeline(nullptr) == VK_NULL_HANDLE);
    OT_EXPECT(optics_gfx_compute_pipeline_vk_layout(nullptr) == VK_NULL_HANDLE);

    return OT_REPORT();
}
