/*
 * Validation-clean assertion. Forces the Vulkan validation layers ON
 * and installs a log callback that counts WARN/ERROR messages.
 * Exercises a representative lifecycle (device + bindless + image +
 * compute pipeline + dispatch) and fails if any validation message
 * fired. Skips if validation isn't available on the test host.
 */
#include "gfx_test.h"
#include "optics_test.h"
#include <optics/gfx.h>
#include <optics/gfx/canvas.h>
#include <optics/gfx/compute.h>
#include <optics/gfx/dmabuf.h>
#include <optics/gfx/vulkan.h>

#include <stdalign.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

alignas(uint32_t) static const unsigned char bindless_contract_comp_spv[] = {
#embed "bindless_contract.comp.spv"
};
alignas(uint32_t) static const unsigned char effect_backdrop_comp_spv[] = {
#embed "effect_backdrop.comp.spv"
};
alignas(uint32_t) static const unsigned char effect_backdrop_16f_comp_spv[] = {
#embed "effect_backdrop_16f.comp.spv"
};
alignas(uint32_t) static const unsigned char effect_blur_comp_spv[] = {
#embed "effect_blur.comp.spv"
};
alignas(uint32_t) static const unsigned char effect_blur_16f_comp_spv[] = {
#embed "effect_blur_16f.comp.spv"
};
alignas(uint32_t) static const unsigned char effect_shadow_comp_spv[] = {
#embed "effect_shadow.comp.spv"
};
alignas(uint32_t) static const unsigned char effect_shadow_16f_comp_spv[] = {
#embed "effect_shadow_16f.comp.spv"
};
alignas(uint32_t) static const unsigned char fill_pattern_comp_spv[] = {
#embed "fill_pattern.comp.spv"
};

static atomic_uint g_validation_errors = 0;
static atomic_uint g_validation_warns = 0;

static void counting_logger(optics_gfx_log_level level, const char *file, int line, const char *fmt,
                            const char *msg, void *user) {
    (void)file;
    (void)line;
    (void)fmt;
    (void)user;
    if (level == OPTICS_GFX_LOG_ERROR)
        atomic_fetch_add(&g_validation_errors, 1u);
    if (level == OPTICS_GFX_LOG_WARN)
        atomic_fetch_add(&g_validation_warns, 1u);
    /* Echo so failures are diagnosable. */
    if (level >= OPTICS_GFX_LOG_WARN && msg)
        fprintf(stderr, "[gfx validation] %s\n", msg);
}

#define COUNT 256u
#define WORKGROUP 64u
#define BYTES (COUNT * sizeof(float))

typedef struct push_constants {
    uint64_t out_buffer_address;
    uint32_t count;
    uint32_t _pad;
} push_constants;

static_assert(sizeof(push_constants) == 16, "push_constants size must be 16");

static void validate_compute_pipelines(optics_gfx_device *device) {
    /* Check the built-in effects in both storage formats and the public
     * bindless contract against the device's enabled features. */
    const struct {
        const unsigned char *bytes;
        size_t size;
        uint32_t push_bytes;
    } shaders[] = {
        {effect_backdrop_comp_spv, sizeof(effect_backdrop_comp_spv), 52},
        {effect_backdrop_16f_comp_spv, sizeof(effect_backdrop_16f_comp_spv), 52},
        {effect_blur_comp_spv, sizeof(effect_blur_comp_spv), 32},
        {effect_blur_16f_comp_spv, sizeof(effect_blur_16f_comp_spv), 32},
        {effect_shadow_comp_spv, sizeof(effect_shadow_comp_spv), 56},
        {effect_shadow_16f_comp_spv, sizeof(effect_shadow_16f_comp_spv), 56},
        {bindless_contract_comp_spv, sizeof(bindless_contract_comp_spv), 24},
    };
    for (size_t i = 0; i < sizeof shaders / sizeof shaders[0]; ++i) {
        optics_gfx_compute_pipeline_desc desc = OPTICS_GFX_COMPUTE_PIPELINE_DESC_INIT;
        desc.spirv = (const uint32_t *)shaders[i].bytes;
        desc.spirv_word_count = shaders[i].size / sizeof(uint32_t);
        desc.push_constant_bytes = shaders[i].push_bytes;
        optics_gfx_compute_pipeline *pipeline = nullptr;
        OT_EXPECT(optics_gfx_compute_pipeline_create(device, &desc, &pipeline) == OPTICS_GFX_OK);
        optics_gfx_compute_pipeline_release(pipeline);
    }
}

int main(void) {
    optics_gfx_device *d = optics_gfx_test_make_validation_device(counting_logger);
    if (!d) {
        const char *required = getenv("OPTICS_TEST_REQUIRE_VALIDATION");
        OT_REQUIRE(!required || !*required || strcmp(required, "0") == 0);
        OT_SKIP("validation layer unavailable");
    }

    /* The built-in canvas shaders must match the enabled device features. */
    {
        optics_gfx_surface *surface = nullptr;
        optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
        sd.width = 16;
        sd.height = 16;
        OT_REQUIRE(optics_gfx_surface_create(d, &sd, &surface) == OPTICS_GFX_OK);
        optics_gfx_canvas *canvas = nullptr;
        optics_gfx_canvas_desc cd = OPTICS_GFX_CANVAS_DESC_INIT;
        cd.surface = surface;
        OT_EXPECT(optics_gfx_canvas_create(&cd, &canvas) == OPTICS_GFX_OK);
        optics_gfx_canvas_release(canvas);
        optics_gfx_surface_release(surface);
    }

    validate_compute_pipelines(d);

    /* --- bindless lifecycle via optics_gfx_image_create --- */
    {
        optics_gfx_image_desc desc = OPTICS_GFX_IMAGE_DESC_INIT;
        desc.width = 8;
        desc.height = 8;
        desc.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
        optics_gfx_image *im = nullptr;
        OT_EXPECT(optics_gfx_image_create(d, &desc, &im) == OPTICS_GFX_OK);
        optics_gfx_image_release(im);
    }

    /* --- compute pipeline + dispatch --- */
    VkDevice vk = optics_gfx_device_vk_device(d);
    VkQueue queue = optics_gfx_device_vk_graphics_queue(d);
    uint32_t qfam = optics_gfx_device_vk_graphics_family(d);

    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void *mapped = nullptr;
    {
        VkBufferCreateInfo bci = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = BYTES,
            .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        OT_EXPECT(vkCreateBuffer(vk, &bci, nullptr, &buffer) == VK_SUCCESS);

        VkMemoryRequirements mr;
        vkGetBufferMemoryRequirements(vk, buffer, &mr);
        uint32_t mt = optics_gfx_test_find_memory_type(d, mr.memoryTypeBits,
                                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                           VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VkMemoryAllocateFlagsInfo afi = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,
            .flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT,
        };
        VkMemoryAllocateInfo mai = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .pNext = &afi,
            .allocationSize = mr.size,
            .memoryTypeIndex = mt,
        };
        OT_EXPECT(vkAllocateMemory(vk, &mai, nullptr, &memory) == VK_SUCCESS);
        vkBindBufferMemory(vk, buffer, memory, 0);
        vkMapMemory(vk, memory, 0, VK_WHOLE_SIZE, 0, &mapped);
    }

    VkBufferDeviceAddressInfo bdai = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
        .buffer = buffer,
    };
    uint64_t baddr = vkGetBufferDeviceAddress(vk, &bdai);

    optics_gfx_compute_pipeline_desc pdesc = OPTICS_GFX_COMPUTE_PIPELINE_DESC_INIT;
    pdesc.spirv = (const uint32_t *)fill_pattern_comp_spv;
    pdesc.spirv_word_count = sizeof(fill_pattern_comp_spv) / sizeof(uint32_t);
    pdesc.push_constant_bytes = sizeof(push_constants);
    optics_gfx_compute_pipeline *pipe = nullptr;
    OT_EXPECT(optics_gfx_compute_pipeline_create(d, &pdesc, &pipe) == OPTICS_GFX_OK);

    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo pci = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex = qfam,
        .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
    };
    vkCreateCommandPool(vk, &pci, nullptr, &pool);

    VkCommandBuffer cmd;
    VkCommandBufferAllocateInfo cbai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    vkAllocateCommandBuffers(vk, &cbai, &cmd);

    VkCommandBufferBeginInfo cbbi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    vkBeginCommandBuffer(cmd, &cbbi);

    push_constants pc = {.out_buffer_address = baddr, .count = COUNT};
    optics_gfx_compute_dispatch(
        &(optics_gfx_compute_dispatch_opts){.cmd = cmd,
                                            .pipeline = pipe,
                                            .push_constants = &pc,
                                            .push_bytes = sizeof(pc),
                                            .group_x = (COUNT + WORKGROUP - 1) / WORKGROUP,
                                            .group_y = 1,
                                            .group_z = 1});

    VkMemoryBarrier2 mb = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
        .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT,
    };
    VkDependencyInfo di = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1,
        .pMemoryBarriers = &mb,
    };
    vkCmdPipelineBarrier2(cmd, &di);
    vkEndCommandBuffer(cmd);

    VkCommandBufferSubmitInfo cbsi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
                                      .commandBuffer = cmd};
    VkSubmitInfo2 si = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .commandBufferInfoCount = 1,
        .pCommandBufferInfos = &cbsi,
    };
    VkFence fence;
    VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    vkCreateFence(vk, &fci, nullptr, &fence);
    vkQueueSubmit2(queue, 1, &si, fence);
    vkWaitForFences(vk, 1, &fence, VK_TRUE, UINT64_MAX);
    vkDestroyFence(vk, fence, nullptr);

    vkDestroyCommandPool(vk, pool, nullptr);
    optics_gfx_compute_pipeline_release(pipe);
    if (mapped)
        vkUnmapMemory(vk, memory);
    if (memory)
        vkFreeMemory(vk, memory, nullptr);
    if (buffer)
        vkDestroyBuffer(vk, buffer, nullptr);
    /* --- ADR-0110: abandoning a submitted frame must reset the offscreen
     * export semaphore ---
     * A deferred/rejected external flip abandons the frame instead of
     * presenting it, so the export semaphore that the abandoned
     * `vkQueueSubmit2` signalled is left signalled with no exported payload.
     * The retry reuses the *same* ring slot, so `optics_gfx_surface_begin_frame`
     * must recreate that semaphore — otherwise the retry's submit signals an
     * already-signalled binary semaphore. Only a validation layer observes
     * that, which is exactly what this binary enables. */
    {
        /* The dma-buf features are opt-in, so the validation device above
         * does not expose them; a device that enables both is the only
         * configuration where an exportable offscreen surface exists *and*
         * the layers report misuse of it. */
        optics_gfx_device *dd = optics_gfx_test_make_validation_dmabuf_device(counting_logger);
        if (dd) {
            uint64_t modifiers[512];
            uint32_t modifier_count = 512;
            if (optics_gfx_dmabuf_format_modifiers(
                    dd, &(optics_gfx_dmabuf_format_modifiers_opts){
                            .format = OPTICS_GFX_FORMAT_BGRA8_UNORM,
                            .out_modifiers = modifiers,
                            .inout_count = &modifier_count}) == OPTICS_GFX_OK) {
                optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
                sd.width = 16;
                sd.height = 16;
                optics_gfx_surface_dmabuf_desc dm = OPTICS_GFX_SURFACE_DMABUF_DESC_INIT;
                if (modifier_count > 0) {
                    dm.modifiers = modifiers;
                    dm.modifier_count = modifier_count;
                    sd.next = &dm;
                }
                optics_gfx_surface *surface = nullptr;
                if (optics_gfx_surface_create(dd, &sd, &surface) == OPTICS_GFX_OK && surface) {
                    if (optics_gfx_surface_exportable(surface)) {
                        optics_gfx_frame *abandoned = nullptr;
                        OT_EXPECT(optics_gfx_surface_begin_frame(surface, nullptr, &abandoned) ==
                                  OPTICS_GFX_OK);
                        OT_EXPECT(optics_gfx_frame_submit(abandoned) == OPTICS_GFX_OK);
                        optics_gfx_frame_abandon(abandoned);
                        /* Abandon released the borrow: the same ring slot
                         * begins again with no advance, and the submit's
                         * already-signalled export semaphore must have been
                         * reset (a validation error otherwise). */
                        OT_EXPECT(optics_gfx_frame_present(abandoned) ==
                                  OPTICS_GFX_ERROR_INVALID_STATE);

                        optics_gfx_frame *retry = nullptr;
                        OT_EXPECT(optics_gfx_surface_begin_frame(surface, nullptr, &retry) ==
                                  OPTICS_GFX_OK);
                        OT_EXPECT(optics_gfx_frame_submit(retry) == OPTICS_GFX_OK);
                        OT_EXPECT(optics_gfx_frame_present(retry) == OPTICS_GFX_OK);
                    }
                    optics_gfx_surface_release(surface);
                }
            }
            optics_gfx_device_release(dd);
        }
    }

    optics_gfx_device_release(d);

    /* Final assertion: zero validation errors, zero validation warnings.
     * If this trips, the failing message has already been printed via
     * counting_logger above. */
    unsigned errs = atomic_load(&g_validation_errors);
    unsigned warns = atomic_load(&g_validation_warns);
    if (errs || warns) {
        fprintf(stderr, "validation: %u errors, %u warnings\n", errs, warns);
    }
    OT_EXPECT(errs == 0);
    OT_EXPECT(warns == 0);

    return OT_REPORT();
}
