/*
 * GPU integration: dispatch a compute pipeline against a host-visible
 * storage buffer, read back, assert every output value matches the
 * known pattern. Closest thing to a render-to-image golden test
 * without a swapchain.
 */
#include "gfx_test.h"
#include "optics_test.h"
#include <optics/gfx.h>
#include <optics/gfx/compute.h>
#include <optics/gfx/vulkan.h>

#include <pthread.h>
#include <stdalign.h>
#include <string.h>

alignas(uint32_t) static const unsigned char fill_pattern_comp_spv[] = {
#embed "fill_pattern.comp.spv"
};

#define COUNT 1024u
#define WORKGROUP 64u
#define BYTES (COUNT * sizeof(float))

typedef struct push_constants {
    uint64_t out_buffer_address;
    uint32_t count;
    uint32_t _pad;
} push_constants;
static_assert(sizeof(push_constants) == 16, "push_constants size must be 16");

typedef struct submit_job {
    optics_gfx_compute_dispatch_opts dispatch;
    optics_gfx_result result;
} submit_job;

static void *submit_worker(void *user) {
    submit_job *job = user;
    job->result = optics_gfx_compute_submit(&job->dispatch, 1);
    return nullptr;
}

/* Hold the graphics queue behind a timeline wait. Every producer must
 * return before the host signal, and only eight batches may be queued. */
static void test_deferred_compute(optics_gfx_device *d, optics_gfx_compute_pipeline *pipe,
                                  uint64_t address, void *mapped) {
    VkDevice vk = optics_gfx_device_vk_device(d);
    VkSemaphoreTypeCreateInfo type = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
                                      .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE};
    VkSemaphoreCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &type};
    VkSemaphore gate = VK_NULL_HANDLE;
    OT_REQUIRE(vkCreateSemaphore(vk, &ci, nullptr, &gate) == VK_SUCCESS);
    VkSemaphoreSubmitInfo wait = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
                                  .semaphore = gate,
                                  .value = 1,
                                  .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    VkSubmitInfo2 submit = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
                            .waitSemaphoreInfoCount = 1,
                            .pWaitSemaphoreInfos = &wait};
    memset(mapped, 0xCD, BYTES);
    OT_REQUIRE(vkQueueSubmit2(optics_gfx_device_vk_graphics_queue(d), 1, &submit, VK_NULL_HANDLE) ==
               VK_SUCCESS);

    constexpr uint32_t batches = 8;
    constexpr uint32_t span = COUNT / batches;
    push_constants pushes[batches];
    submit_job jobs[batches];
    pthread_t threads[batches];
    for (uint32_t i = 0; i < batches; i++) {
        pushes[i] = (push_constants){.out_buffer_address = address + i * span * sizeof(float),
                                     .count = span};
        jobs[i] = (submit_job){.dispatch = {.pipeline = pipe,
                                            .push_constants = &pushes[i],
                                            .push_bytes = sizeof(pushes[i]),
                                            .group_x = span / WORKGROUP,
                                            .group_y = 1,
                                            .group_z = 1}};
        OT_REQUIRE(pthread_create(&threads[i], nullptr, submit_worker, &jobs[i]) == 0);
    }
    for (uint32_t i = 0; i < batches; i++) {
        OT_REQUIRE(pthread_join(threads[i], nullptr) == 0);
        OT_EXPECT(jobs[i].result == OPTICS_GFX_OK);
    }
    /* A rejected ninth batch would overwrite the pattern across slices. */
    pushes[0].count = COUNT;
    jobs[0].dispatch.group_x = COUNT / WORKGROUP;
    OT_EXPECT(optics_gfx_compute_submit(&jobs[0].dispatch, 1) == OPTICS_GFX_ERROR_TIMEOUT);
    optics_gfx_compute_pipeline_release(pipe);
    VkSemaphoreSignalInfo signal = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, .semaphore = gate, .value = 1};
    OT_REQUIRE(vkSignalSemaphore(vk, &signal) == VK_SUCCESS);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
    vkDestroySemaphore(vk, gate, nullptr);
    const float *out = mapped;
    for (uint32_t i = 0; i < COUNT; i++)
        OT_EXPECT_NEAR(out[i], (float)(i % span) * 0.01f, 1e-3f);
}

int main(void) {
    optics_gfx_device *d = optics_gfx_test_make_headless_device();
    if (!d) {
        fprintf(stderr, "test_compute_golden: no Vulkan device; skipping\n");
        OT_SKIP("no Vulkan device");
    }

    VkDevice vk = optics_gfx_device_vk_device(d);
    VkQueue queue = optics_gfx_device_vk_graphics_queue(d);
    uint32_t qfam = optics_gfx_device_vk_graphics_family(d);

    /* --- buffer with device address --- */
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
        OT_EXPECT(mt != UINT32_MAX);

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
        memset(mapped, 0xCD, BYTES); /* poison so the dispatch writes are observable */
    }

    VkBufferDeviceAddressInfo bdai = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
        .buffer = buffer,
    };
    uint64_t buffer_addr = vkGetBufferDeviceAddress(vk, &bdai);
    OT_EXPECT(buffer_addr != 0);

    /* --- pipeline --- */
    optics_gfx_compute_pipeline_desc pdesc = OPTICS_GFX_COMPUTE_PIPELINE_DESC_INIT;
    pdesc.spirv = (const uint32_t *)fill_pattern_comp_spv;
    pdesc.spirv_word_count = sizeof(fill_pattern_comp_spv) / sizeof(uint32_t);
    pdesc.push_constant_bytes = sizeof(push_constants);
    optics_gfx_compute_pipeline *pipe = nullptr;
    OT_EXPECT(optics_gfx_compute_pipeline_create(d, &pdesc, &pipe) == OPTICS_GFX_OK);
    OT_EXPECT(pipe != nullptr);

    /* --- one-shot command buffer --- */
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo pci = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex = qfam,
        .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
    };
    vkCreateCommandPool(vk, &pci, nullptr, &pool);

    VkCommandBuffer cmd = VK_NULL_HANDLE;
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

    push_constants pc = {
        .out_buffer_address = buffer_addr,
        .count = COUNT,
    };
    optics_gfx_compute_dispatch_opts dispatch = {
        .cmd = cmd,
        .pipeline = pipe,
        .push_constants = &pc,
        .push_bytes = sizeof(pc),
        .group_x = (COUNT + WORKGROUP - 1) / WORKGROUP,
        .group_y = 1,
        .group_z = 1,
    };
    /* Direct and queued dispatch reject the same malformed push data. */
    optics_gfx_compute_dispatch_opts invalid[] = {dispatch, dispatch, dispatch};
    invalid[0].push_bytes--;
    invalid[1].push_constants = nullptr;
    invalid[2].push_bytes += 4;
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; i++) {
        optics_gfx_set_diagnostic(&(optics_gfx_error_info){});
        optics_gfx_compute_dispatch(&invalid[i]);
        optics_gfx_error_info error = {};
        optics_gfx_get_last_error(&error);
        OT_EXPECT(error.code == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        invalid[i].cmd = nullptr;
        OT_EXPECT(optics_gfx_compute_submit(&invalid[i], 1) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    }
    optics_gfx_compute_dispatch(&dispatch);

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

    VkCommandBufferSubmitInfo cbsi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
        .commandBuffer = cmd,
    };
    VkSubmitInfo2 si = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .commandBufferInfoCount = 1,
        .pCommandBufferInfos = &cbsi,
    };
    VkFence fence = VK_NULL_HANDLE;
    VkFenceCreateInfo fci = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    vkCreateFence(vk, &fci, nullptr, &fence);
    vkQueueSubmit2(queue, 1, &si, fence);
    vkWaitForFences(vk, 1, &fence, VK_TRUE, UINT64_MAX);
    vkDestroyFence(vk, fence, nullptr);

    /* --- assert golden output --- */
    const float *out = mapped;
    for (uint32_t i = 0; i < COUNT; ++i) {
        float want = (float)i * 0.01f;
        OT_EXPECT_NEAR(out[i], want, 1e-3f);
    }

    vkDestroyCommandPool(vk, pool, nullptr);
    test_deferred_compute(d, pipe, buffer_addr, mapped);
    if (mapped)
        vkUnmapMemory(vk, memory);
    if (memory)
        vkFreeMemory(vk, memory, nullptr);
    if (buffer)
        vkDestroyBuffer(vk, buffer, nullptr);
    optics_gfx_device_release(d);
    return OT_REPORT();
}
