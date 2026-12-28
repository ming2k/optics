/* Drive the production selector through Vulkan's enumeration boundary. No ICD. */
#include "optics_test.h"
#include "selection.h"

struct VkPhysicalDevice_T {
    VkPhysicalDeviceProperties props;
    VkPhysicalDeviceDescriptorIndexingProperties indexing;
    uint32_t max_per_set;
    VkPhysicalDeviceFeatures core;
    VkPhysicalDeviceVulkan11Features v11;
    VkPhysicalDeviceVulkan12Features v12;
    VkPhysicalDeviceVulkan13Features v13;
    VkQueueFamilyProperties queues[3];
    uint32_t queue_count;
    const char *extensions[48];
    uint32_t extension_count;
    VkResult extension_result;
    uint32_t incomplete_extensions;
    uint32_t render_minor;
    uint32_t feature_queries;
};

static struct VkPhysicalDevice_T gpu[2];
static uint32_t count;
static uint32_t incomplete_devices;
static optics_gfx_device device;
static optics_gfx_vk_device_plan plan;
static optics_gfx_device_desc desc;
static optics_gfx_vk_request request;
static char messages[4096];

static void capture(optics_gfx_log_level level, const char *category, int line, const char *fmt,
                    const char *message, void *user) {
    OT_EXPECT_STR_EQ(category, "vulkan-selection");
    size_t used = strlen(messages);
    snprintf(messages + used, sizeof messages - used, "%s\n", message);
}

static void setup(uint32_t n) {
    optics_test_setenv("OPTICS_GFX_GPU_PREFERENCE", nullptr);
    count = n;
    incomplete_devices = 0;
    device = (optics_gfx_device){.log = capture};
    plan = (optics_gfx_vk_device_plan){};
    desc = (optics_gfx_device_desc)OPTICS_GFX_DEVICE_DESC_INIT;
    request = (optics_gfx_vk_request){.desc = &desc};
    messages[0] = '\0';
    for (uint32_t i = 0; i < n; ++i) {
        gpu[i] = (struct VkPhysicalDevice_T){
            .props =
                {
                    .apiVersion = VK_API_VERSION_1_3,
                    .deviceType = i ? VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU
                                    : VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU,
                    .limits = {.maxPushConstantsSize = 160,
                               .maxComputeWorkGroupInvocations = 256,
                               .maxComputeWorkGroupSize = {256, 16, 1}},
                },
            .indexing =
                {
                    .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES,
                    .maxPerStageDescriptorUpdateAfterBindSampledImages = UINT32_MAX,
                    .maxPerStageDescriptorUpdateAfterBindStorageImages = UINT32_MAX,
                    .maxPerStageDescriptorUpdateAfterBindSamplers = UINT32_MAX,
                    .maxPerStageDescriptorUpdateAfterBindStorageBuffers = UINT32_MAX,
                    .maxDescriptorSetUpdateAfterBindSampledImages = UINT32_MAX,
                    .maxDescriptorSetUpdateAfterBindStorageImages = UINT32_MAX,
                    .maxDescriptorSetUpdateAfterBindSamplers = UINT32_MAX,
                    .maxDescriptorSetUpdateAfterBindStorageBuffers = UINT32_MAX,
                    .maxPerStageUpdateAfterBindResources = UINT32_MAX,
                    .maxUpdateAfterBindDescriptorsInAllPools = UINT32_MAX,
                },
            .max_per_set = UINT32_MAX,
            .core = {.shaderSampledImageArrayDynamicIndexing = VK_TRUE,
                     .shaderStorageImageArrayDynamicIndexing = VK_TRUE,
                     .shaderStorageBufferArrayDynamicIndexing = VK_TRUE},
            .v11 = {.shaderDrawParameters = VK_TRUE},
            .v12 =
                {
                    .timelineSemaphore = VK_TRUE,
                    .bufferDeviceAddress = VK_TRUE,
                    .hostQueryReset = VK_TRUE,
                    .descriptorIndexing = VK_TRUE,
                    .descriptorBindingPartiallyBound = VK_TRUE,
                    .descriptorBindingSampledImageUpdateAfterBind = VK_TRUE,
                    .descriptorBindingStorageImageUpdateAfterBind = VK_TRUE,
                    .descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE,
                    .descriptorBindingUpdateUnusedWhilePending = VK_TRUE,
                    .runtimeDescriptorArray = VK_TRUE,
                    .shaderSampledImageArrayNonUniformIndexing = VK_TRUE,
                    .shaderStorageImageArrayNonUniformIndexing = VK_TRUE,
                    .shaderStorageBufferArrayNonUniformIndexing = VK_TRUE,
                },
            .v13 = {.dynamicRendering = VK_TRUE,
                    .synchronization2 = VK_TRUE,
                    .shaderDemoteToHelperInvocation = VK_TRUE},
            .queues = {{.queueFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT,
                        .queueCount = 1,
                        .timestampValidBits = 32}},
            .queue_count = 1,
            .render_minor = 128 + i,
        };
        snprintf(gpu[i].props.deviceName, sizeof gpu[i].props.deviceName, "GPU-%u", i);
    }
}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumeratePhysicalDevices(VkInstance instance, uint32_t *n,
                                                          VkPhysicalDevice *out) {
    if (out && incomplete_devices) {
        --incomplete_devices;
        return VK_INCOMPLETE;
    }
    if (out)
        for (uint32_t i = 0; i < count; ++i)
            out[i] = &gpu[i];
    *n = count;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties(VkPhysicalDevice pd,
                                                         VkPhysicalDeviceProperties *out) {
    *out = pd->props;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties2(VkPhysicalDevice pd,
                                                          VkPhysicalDeviceProperties2 *out) {
    out->properties = pd->props;
    for (VkBaseOutStructure *next = out->pNext; next; next = next->pNext) {
        if (next->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRM_PROPERTIES_EXT) {
            VkPhysicalDeviceDrmPropertiesEXT *drm = (void *)next;
            drm->hasRender = VK_TRUE;
            drm->renderMajor = 226;
            drm->renderMinor = pd->render_minor;
        } else if (next->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES) {
            VkPhysicalDeviceMaintenance3Properties *layout = (void *)next;
            layout->maxPerSetDescriptors = pd->max_per_set;
        } else if (next->sType ==
                   VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES) {
            VkPhysicalDeviceDescriptorIndexingProperties *indexing = (void *)next;
            *indexing = pd->indexing;
        }
    }
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures2(VkPhysicalDevice pd,
                                                        VkPhysicalDeviceFeatures2 *out) {
    ++pd->feature_queries;
    out->features = pd->core;
    VkPhysicalDeviceVulkan11Features *v11 = out->pNext;
    VkPhysicalDeviceVulkan12Features *v12 = v11->pNext;
    VkPhysicalDeviceVulkan13Features *v13 = v12->pNext;
    OT_EXPECT(v11->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
    OT_EXPECT(v12->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
    OT_EXPECT(v13->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES);
    pd->v11.sType = v11->sType;
    pd->v12.sType = v12->sType;
    pd->v13.sType = v13->sType;
    *v11 = pd->v11;
    *v12 = pd->v12;
    *v13 = pd->v13;
    v11->pNext = v12;
    v12->pNext = v13;
}

VKAPI_ATTR void VKAPI_CALL
vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice pd, VkPhysicalDeviceMemoryProperties *out) {
    *out = (VkPhysicalDeviceMemoryProperties){};
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice pd,
                                                                    uint32_t *n,
                                                                    VkQueueFamilyProperties *out) {
    *n = pd->queue_count;
    if (out)
        memcpy(out, pd->queues, *n * sizeof(*out));
}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateDeviceExtensionProperties(VkPhysicalDevice pd,
                                                                    const char *layer, uint32_t *n,
                                                                    VkExtensionProperties *out) {
    if (out && pd->incomplete_extensions) {
        --pd->incomplete_extensions;
        return VK_INCOMPLETE;
    }
    *n = pd->extension_count;
    if (out)
        for (uint32_t i = 0; i < *n; ++i)
            snprintf(out[i].extensionName, sizeof out[i].extensionName, "%s", pd->extensions[i]);
    return pd->extension_result;
}

static void expect_rejection(const char *why) {
    device = (optics_gfx_device){.log = capture};
    OT_EXPECT(optics_gfx_vk_select_device(&device, &request, &plan) ==
              OPTICS_GFX_ERROR_UNSUPPORTED);
    OT_EXPECT(device.physical_device == VK_NULL_HANDLE);
    optics_gfx_error_info error;
    optics_gfx_get_last_error(&error);
    OT_EXPECT(error.code == OPTICS_GFX_ERROR_UNSUPPORTED);
    OT_EXPECT(error.message && strstr(error.message, why));
}

static void test_ranking(void) {
    setup(2);
    gpu[0].props.limits.maxPushConstantsSize = 128;
    gpu[1].core.largePoints = VK_TRUE;
    gpu[1].core.geometryShader = VK_TRUE;
    gpu[1].queues[1] = (VkQueueFamilyProperties){
        .queueFlags = VK_QUEUE_TRANSFER_BIT | VK_QUEUE_COMPUTE_BIT, .queueCount = 1};
    gpu[1].queues[2] =
        (VkQueueFamilyProperties){.queueFlags = VK_QUEUE_TRANSFER_BIT, .queueCount = 1};
    gpu[1].queue_count = 3;
    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BUSY, "previous failure");
    OT_EXPECT(optics_gfx_vk_select_device(&device, &request, &plan) == OPTICS_GFX_OK);
    OT_EXPECT(device.physical_device == &gpu[1]);
    OT_EXPECT(strstr(messages, "GPU-0") && strstr(messages, "maxPushConstantsSize=128") &&
              strstr(messages, "160"));
    optics_gfx_error_info error;
    optics_gfx_get_last_error(&error);
    OT_EXPECT(error.code == OPTICS_GFX_ERROR_BUSY);
    OT_EXPECT_STR_EQ(error.message, "previous failure");
    OT_EXPECT(device.transfer_dedicated && device.transfer_family == 2);
    OT_EXPECT(device.graphics_family == 0 && device.graphics_queue_timestamp_valid_bits == 32);
    OT_EXPECT(gpu[1].feature_queries == 1);
    OT_EXPECT(plan.core.pNext == &plan.v11 && plan.v11.pNext == &plan.v12 &&
              plan.v12.pNext == &plan.v13 && !plan.v13.pNext);
    OT_EXPECT(plan.core.features.largePoints && device.large_points_enabled);
    OT_EXPECT(!plan.core.features.geometryShader && !device.sampler_anisotropy_enabled);
    OT_EXPECT(plan.core.features.shaderStorageBufferArrayDynamicIndexing &&
              plan.core.features.shaderSampledImageArrayDynamicIndexing &&
              plan.core.features.shaderStorageImageArrayDynamicIndexing);
    OT_EXPECT(plan.v11.shaderDrawParameters && plan.v12.runtimeDescriptorArray &&
              plan.v13.dynamicRendering);
    OT_EXPECT(!plan.v12.descriptorBindingVariableDescriptorCount);

    setup(2);
    gpu[0].v12.descriptorBindingVariableDescriptorCount = VK_TRUE;
    OT_EXPECT(optics_gfx_vk_select_device(&device, &request, &plan) == OPTICS_GFX_OK);
    OT_EXPECT(device.physical_device == &gpu[0]);
    OT_EXPECT(!plan.v12.descriptorBindingVariableDescriptorCount);
    OT_EXPECT(!device.transfer_dedicated && device.transfer_family == device.graphics_family);
    setup(2);
    optics_test_setenv("OPTICS_GFX_GPU_PREFERENCE", "integrated");
    OT_EXPECT(optics_gfx_vk_select_device(&device, &request, &plan) == OPTICS_GFX_OK);
    OT_EXPECT(device.physical_device == &gpu[1]);
}

static void test_rejections(void) {
    setup(0);
    expect_rejection("no Vulkan devices");
    setup(1);
    gpu[0].props.apiVersion = VK_API_VERSION_1_2;
    expect_rejection("Vulkan 1.2");
    OT_EXPECT(gpu[0].feature_queries == 0);
    setup(1);
    gpu[0].props.limits.maxComputeWorkGroupSize[0] = 128;
    gpu[0].props.limits.maxComputeWorkGroupSize[1] = 8;
    gpu[0].props.limits.maxComputeWorkGroupInvocations = 128;
    gpu[0].core.shaderStorageImageArrayDynamicIndexing = VK_FALSE;
    gpu[0].v12.runtimeDescriptorArray = VK_FALSE;
    gpu[0].v13.synchronization2 = VK_FALSE;
    expect_rejection("maxComputeWorkGroupInvocations=128");
    OT_EXPECT(strstr(messages, "maxComputeWorkGroupSize[0]=128"));
    OT_EXPECT(strstr(messages, "maxComputeWorkGroupSize[1]=8"));
    OT_EXPECT(strstr(messages, "shaderStorageImageArrayDynamicIndexing"));
    OT_EXPECT(strstr(messages, "runtimeDescriptorArray") && strstr(messages, "synchronization2"));
    setup(1);
    gpu[0].queues[0].queueFlags = VK_QUEUE_GRAPHICS_BIT;
    gpu[0].queues[1] =
        (VkQueueFamilyProperties){.queueFlags = VK_QUEUE_COMPUTE_BIT, .queueCount = 1};
    gpu[0].queue_count = 2;
    expect_rejection("graphics and compute");
    setup(1);
    desc.presentation = OPTICS_GFX_NATIVE_SURFACE_WAYLAND;
    expect_rejection(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    setup(1);
    gpu[0].extension_result = VK_ERROR_INITIALIZATION_FAILED;
    OT_EXPECT(optics_gfx_vk_select_device(&device, &request, &plan) ==
              OPTICS_GFX_ERROR_BACKEND_FAILURE);
    optics_gfx_error_info error;
    optics_gfx_get_last_error(&error);
    OT_EXPECT(error.backend_code == VK_ERROR_INITIALIZATION_FAILED);
}

static void expect_capacities(uint32_t sampled, uint32_t storage, uint32_t samplers,
                              uint32_t buffers) {
    OT_REQUIRE(optics_gfx_vk_select_device(&device, &request, &plan) == OPTICS_GFX_OK);
    const optics_gfx_bindless_pool *p = device.bindless.pools;
    OT_EXPECT(p[OPTICS_GFX_BINDLESS_BINDING_SAMPLED_IMAGE].capacity == sampled);
    OT_EXPECT(p[OPTICS_GFX_BINDLESS_BINDING_STORAGE_IMAGE].capacity == storage);
    OT_EXPECT(p[OPTICS_GFX_BINDLESS_BINDING_SAMPLER].capacity == samplers);
    OT_EXPECT(p[OPTICS_GFX_BINDLESS_BINDING_STORAGE_BUFFER].capacity == buffers);
}

static void test_bindless_limits(void) {
    setup(1);
    expect_capacities(16384, 4096, 256, 4096);
    VkPhysicalDeviceDescriptorIndexingProperties *p = &gpu[0].indexing;
    p->maxPerStageDescriptorUpdateAfterBindSampledImages = 21;
    p->maxPerStageDescriptorUpdateAfterBindStorageImages = 13;
    p->maxPerStageDescriptorUpdateAfterBindSamplers = 5;
    p->maxPerStageDescriptorUpdateAfterBindStorageBuffers = 9;
    expect_capacities(21, 13, 5, 9);
    p->maxDescriptorSetUpdateAfterBindSampledImages = 9;
    p->maxDescriptorSetUpdateAfterBindStorageImages = 5;
    p->maxDescriptorSetUpdateAfterBindSamplers = 3;
    p->maxDescriptorSetUpdateAfterBindStorageBuffers = 5;
    expect_capacities(9, 5, 3, 5);

    /* One fragment color output counts against the stage, separate samplers
     * count only against their own type limits and the aggregate pool. */
    p->maxPerStageUpdateAfterBindResources = 12;
    expect_capacities(5, 3, 3, 3);
    gpu[0].max_per_set = 9;
    expect_capacities(5, 3, 3, 3);
    const optics_gfx_bindless_pool *pools = device.bindless.pools;
    OT_EXPECT(pools[OPTICS_GFX_BINDLESS_BINDING_SAMPLED_IMAGE].guaranteed == 3);
    OT_EXPECT(pools[OPTICS_GFX_BINDLESS_BINDING_STORAGE_IMAGE].guaranteed == 2);
    OT_EXPECT(pools[OPTICS_GFX_BINDLESS_BINDING_SAMPLER].guaranteed == 2);
    OT_EXPECT(pools[OPTICS_GFX_BINDLESS_BINDING_STORAGE_BUFFER].guaranteed == 2);
    gpu[0].max_per_set = 0;
    expect_rejection("maxPerSetDescriptors=0");
    gpu[0].max_per_set = UINT32_MAX;
    p->maxUpdateAfterBindDescriptorsInAllPools = 9;
    expect_capacities(3, 2, 2, 2);
    p->maxUpdateAfterBindDescriptorsInAllPools = 4;
    expect_capacities(1, 1, 1, 1);
    p->maxUpdateAfterBindDescriptorsInAllPools = 3;
    expect_rejection("maxUpdateAfterBindDescriptorsInAllPools=3");
    p->maxPerStageUpdateAfterBindResources = 0;
    expect_rejection("maxPerStageUpdateAfterBindResources=0");

    setup(2);
    gpu[0].indexing.maxDescriptorSetUpdateAfterBindStorageImages = 0;
    expect_capacities(16384, 4096, 256, 4096);
    OT_EXPECT(device.physical_device == &gpu[1]);
    OT_EXPECT(strstr(messages, "zero update-after-bind capacity"));
}

static void test_drm(void) {
    const optics_gfx_device_drm_node_desc node = {
        .type = OPTICS_GFX_TYPE_DEVICE_DRM_NODE_DESC, .drm_major = 226, .drm_minor = 128};
    setup(2);
    request.drm_node = &node;
    for (uint32_t i = 0; i < count; ++i)
        gpu[i].extensions[gpu[i].extension_count++] = VK_EXT_PHYSICAL_DEVICE_DRM_EXTENSION_NAME;
    optics_test_setenv("OPTICS_GFX_GPU_PREFERENCE", "low-power");
    gpu[0].v12.bufferDeviceAddress = VK_FALSE;
    expect_rejection("bufferDeviceAddress");
    OT_EXPECT(strstr(messages, "GPU-1") && strstr(messages, "226:128"));
    OT_EXPECT(gpu[1].feature_queries == 0);
    gpu[0].v12.bufferDeviceAddress = VK_TRUE;
    OT_EXPECT(optics_gfx_vk_select_device(&device, &request, &plan) == OPTICS_GFX_OK);
    OT_EXPECT(device.physical_device == &gpu[0] && device.drm_identity.render.minor == 128);
}

static void test_extensions(void) {
    optics_gfx_device_features_desc features = OPTICS_GFX_DEVICE_FEATURES_DESC_INIT;
    features.optional =
        OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE | OPTICS_GFX_DEVICE_FEATURE_HIGH_PRIORITY_QUEUE;
    setup(2);
    request.features = &features;
    gpu[1].extensions[gpu[1].extension_count++] = VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME;
    OT_EXPECT(optics_gfx_vk_select_device(&device, &request, &plan) == OPTICS_GFX_OK);
    OT_EXPECT(device.physical_device == &gpu[0] && plan.extension_count == 0);
    OT_EXPECT(plan.priority == OPTICS_GFX_VK_PRIORITY_DEFAULT);

    setup(2);
    request.features = &features;
    features.required = OPTICS_GFX_DEVICE_FEATURE_HIGH_PRIORITY_QUEUE;
    gpu[1].extensions[gpu[1].extension_count++] = VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME;
    OT_EXPECT(optics_gfx_vk_select_device(&device, &request, &plan) == OPTICS_GFX_OK);
    OT_EXPECT(device.physical_device == &gpu[1] && plan.extension_count == 1);
    OT_EXPECT(plan.priority == OPTICS_GFX_VK_PRIORITY_REQUIRED);
    OT_EXPECT(!(device.enabled_features & OPTICS_GFX_DEVICE_FEATURE_HIGH_PRIORITY_QUEUE));
}

static void test_dmabuf_features(void) {
    setup(1);
    optics_gfx_device_features_desc features = OPTICS_GFX_DEVICE_FEATURES_DESC_INIT;
    features.optional = OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE;
    request.features = &features;
    gpu[0].extensions[gpu[0].extension_count++] = VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME;
    gpu[0].extensions[gpu[0].extension_count++] = VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME;
    gpu[0].extensions[gpu[0].extension_count++] = VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME;
    gpu[0].extensions[gpu[0].extension_count++] = VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME;
    OT_EXPECT(optics_gfx_vk_select_device(&device, &request, &plan) == OPTICS_GFX_OK);
    OT_EXPECT(plan.extension_count == 0 && device.enabled_features == 0);
    features.required = OPTICS_GFX_DEVICE_FEATURE_DMABUF;
#ifndef OPTICS_GFX_HAVE_DMABUF
    /* Even a driver advertising the complete bundle cannot supply code
     * excluded from this build. Optional requests must remain disabled. */
    gpu[0].extensions[gpu[0].extension_count++] = VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME;
    expect_rejection("dma-buf support is unavailable");
    features.required = OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE;
    expect_rejection("dma-buf support is unavailable");
    features.required = 0;
    OT_EXPECT(optics_gfx_vk_select_device(&device, &request, &plan) == OPTICS_GFX_OK);
    OT_EXPECT(plan.extension_count == 0 && device.enabled_features == 0);
#else
    OT_EXPECT(optics_gfx_vk_select_device(&device, &request, &plan) == OPTICS_GFX_OK);
    OT_EXPECT(plan.extension_count == 4 &&
              device.enabled_features == OPTICS_GFX_DEVICE_FEATURE_DMABUF);
    OT_EXPECT(!plan.external_semaphore_fd);
    features.required = OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE;
    features.optional = 0;
    expect_rejection(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
    gpu[0].extensions[gpu[0].extension_count++] = VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME;
    OT_EXPECT(optics_gfx_vk_select_device(&device, &request, &plan) == OPTICS_GFX_OK);
    OT_EXPECT(plan.extension_count == 5 && plan.external_semaphore_fd);
    OT_EXPECT(device.enabled_features ==
              (OPTICS_GFX_DEVICE_FEATURE_DMABUF | OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE));
#endif

    /* A window completion fd can use the semaphore extension alone. */
    request.features = nullptr;
    const char *semaphore = VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME;
    desc.required_device_extensions = &semaphore;
    desc.required_device_extension_count = 1;
    OT_EXPECT(optics_gfx_vk_select_device(&device, &request, &plan) == OPTICS_GFX_OK);
    OT_EXPECT(plan.extension_count == 1 && plan.external_semaphore_fd && !device.enabled_features);

    /* Raw requirements still reach Vulkan, even when they happen to form
     * a complete bundle. Only the typed request opts into gfx behavior. */
    desc.required_device_extensions = gpu[0].extensions;
    desc.required_device_extension_count = gpu[0].extension_count;
    OT_EXPECT(optics_gfx_vk_select_device(&device, &request, &plan) == OPTICS_GFX_OK);
    OT_EXPECT(device.enabled_features == 0 && plan.external_semaphore_fd);
    OT_EXPECT(plan.extension_count == gpu[0].extension_count);
    for (uint32_t i = 0; i < plan.extension_count; ++i)
        OT_EXPECT_STR_EQ(plan.extensions[i], gpu[0].extensions[i]);

#ifdef OPTICS_GFX_HAVE_DMABUF
    request.features = &features;
    features.required = OPTICS_GFX_DEVICE_FEATURE_DMABUF;
    OT_EXPECT(optics_gfx_vk_select_device(&device, &request, &plan) == OPTICS_GFX_OK);
    OT_EXPECT(plan.extension_count == 5 && plan.external_semaphore_fd);
    OT_EXPECT(device.enabled_features == OPTICS_GFX_DEVICE_FEATURE_DMABUF);
    features.required = 0;
    features.optional = OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE;
    OT_EXPECT(optics_gfx_vk_select_device(&device, &request, &plan) == OPTICS_GFX_OK);
    OT_EXPECT(plan.extension_count == 5);
    OT_EXPECT(device.enabled_features ==
              (OPTICS_GFX_DEVICE_FEATURE_DMABUF | OPTICS_GFX_DEVICE_FEATURE_DMABUF_SYNC_FILE));
#endif

    /* A required raw extension stays mandatory even with an optional feature. */
    gpu[0].extension_count--;
    expect_rejection(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
}

static void test_enumeration(void) {
    setup(1);
    incomplete_devices = 1;
    gpu[0].incomplete_extensions = 1;
    gpu[0].extensions[gpu[0].extension_count++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    desc.presentation = OPTICS_GFX_NATIVE_SURFACE_WAYLAND;
    OT_EXPECT(optics_gfx_vk_select_device(&device, &request, &plan) == OPTICS_GFX_OK);
    OT_EXPECT(incomplete_devices == 0 && gpu[0].incomplete_extensions == 0);
    OT_EXPECT(plan.extension_count == 1 && gpu[0].feature_queries == 1);

    setup(1);
    incomplete_devices = UINT32_MAX;
    OT_EXPECT(optics_gfx_vk_select_device(&device, &request, &plan) ==
              OPTICS_GFX_ERROR_BACKEND_FAILURE);
    OT_EXPECT(!gpu[0].feature_queries && !device.physical_device);
    optics_gfx_error_info error;
    optics_gfx_get_last_error(&error);
    OT_EXPECT(error.backend_code == VK_INCOMPLETE);
}

static void test_extension_capacity(void) {
    setup(1);
    char names[32][32];
    for (unsigned i = 0; i < 32; ++i) {
        snprintf(names[i], sizeof names[i], "VK_test_%u", i);
        gpu[0].extensions[gpu[0].extension_count++] = names[i];
    }
    desc.required_device_extensions = gpu[0].extensions;
    desc.required_device_extension_count = 32;
    gpu[0].extensions[gpu[0].extension_count++] = VK_EXT_MEMORY_BUDGET_EXTENSION_NAME;
    gpu[0].extensions[gpu[0].extension_count++] = VK_EXT_HDR_METADATA_EXTENSION_NAME;
    gpu[0].extensions[gpu[0].extension_count++] = VK_KHR_INCREMENTAL_PRESENT_EXTENSION_NAME;
    gpu[0].extensions[gpu[0].extension_count++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    desc.presentation = OPTICS_GFX_NATIVE_SURFACE_WAYLAND;
    OT_EXPECT(optics_gfx_vk_select_device(&device, &request, &plan) == OPTICS_GFX_OK);
    OT_EXPECT(plan.extension_count == 36 && device.has_hdr_metadata &&
              device.has_incremental_present);
    desc.required_device_extension_count = 33;
    OT_EXPECT(optics_gfx_vk_select_device(&device, &request, &plan) ==
              OPTICS_GFX_ERROR_INVALID_ARGUMENT);
}

int main(void) {
    test_ranking();
    test_rejections();
    test_bindless_limits();
    test_drm();
    test_extensions();
    test_dmabuf_features();
    test_extension_capacity();
    test_enumeration();
    return OT_REPORT();
}
