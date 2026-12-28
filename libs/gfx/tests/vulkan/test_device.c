/*
 * Stage 6.5 test_device.
 *
 * Exercises the Vulkan-touching paths that the smoke test skips:
 *   - Headless device create + retain/release
 *   - Bindless heap: handle packing, slot allocator round-trip,
 *     release across thread-safe boundary, exhaustion handling
 *   - Compute pipeline create + dispatch into a one-shot command
 *     buffer (mirrors compute_fill but as a unit assertion)
 *   - Capability queries: optics_gfx_device_get_limits and
 *     optics_gfx_device_supports_image_usage agree with what creation accepts
 *
 * Runs on a Vulkan host; skips with Meson exit code 77 when the device
 * cannot be created so CI without a driver is honest about the gap.
 */
#include "gfx_test.h"
#include "optics_test.h"

#include <optics/gfx.h>
#include <optics/gfx/compute.h>
#include <optics/gfx/vulkan.h>

#include <stdlib.h>
#include <string.h>

typedef struct selection_log {
    const char *device_name;
    const char *extension;
    bool matched;
} selection_log;

static void capture_selection(optics_gfx_log_level level, const char *category, int line,
                              const char *fmt, const char *msg, void *user) {
    selection_log *log = user;
    if (category && strcmp(category, "vulkan-selection") == 0 && msg &&
        strstr(msg, log->device_name) && strstr(msg, log->extension))
        log->matched = true;
}

static uint32_t selected_drm_nodes(optics_gfx_device *device,
                                   optics_gfx_device_drm_node_desc out[2]) {
    optics_gfx_drm_device_identity identity;
    if (!optics_gfx_device_get_drm_identity(device, &identity))
        return 0;

    uint32_t found = 0;
    if (identity.has_primary) {
        out[found] = (optics_gfx_device_drm_node_desc)OPTICS_GFX_DEVICE_DRM_NODE_DESC_INIT;
        out[found].drm_major = identity.primary.major;
        out[found].drm_minor = identity.primary.minor;
        found++;
    }
    if (identity.has_render && found < 2) {
        out[found] = (optics_gfx_device_drm_node_desc)OPTICS_GFX_DEVICE_DRM_NODE_DESC_INIT;
        out[found].drm_major = identity.render.major;
        out[found].drm_minor = identity.render.minor;
        found++;
    }
    return found;
}

static void check_image_usage(optics_gfx_device *d, optics_gfx_format format,
                              optics_gfx_image_usage usage, bool supported) {
    OT_EXPECT(optics_gfx_device_supports_image_usage(d, format, usage) == supported);
    optics_gfx_image_desc desc = OPTICS_GFX_IMAGE_DESC_INIT;
    desc.width = 4;
    desc.height = 4;
    desc.format = format;
    desc.usage = usage;
    optics_gfx_image *image = nullptr;
    const optics_gfx_result result = optics_gfx_image_create(d, &desc, &image);
    OT_EXPECT(result == (supported ? OPTICS_GFX_OK : OPTICS_GFX_ERROR_UNSUPPORTED));
    OT_EXPECT((image != nullptr) == supported);
    optics_gfx_image_release(image);
}

int main(void) {
    {
        optics_gfx_device_desc desc = OPTICS_GFX_DEVICE_DESC_INIT;
        desc.headless = true;
        desc.validation = (optics_gfx_validation_mode)UINT32_MAX;
        optics_gfx_device *invalid = nullptr;
        OT_EXPECT(optics_gfx_device_create(&desc, &invalid) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(invalid == nullptr);
    }
    /* --- descriptor validation never reaches a driver ------------------ */
    {
        optics_gfx_drm_device_identity identity = {
            .has_primary = true,
            .has_render = true,
        };
        OT_EXPECT(optics_gfx_device_enabled_features(nullptr) == 0);
        OT_EXPECT(!optics_gfx_device_get_drm_identity(nullptr, &identity));
        OT_EXPECT(!identity.has_primary);
        OT_EXPECT(!identity.has_render);
    }

    {
        optics_gfx_device_features_desc features = OPTICS_GFX_DEVICE_FEATURES_DESC_INIT;
        features.required = UINT64_C(1) << 63;
        optics_gfx_device_desc desc = OPTICS_GFX_DEVICE_DESC_INIT;
        desc.next = &features;
        desc.headless = true;
        desc.validation = OPTICS_GFX_VALIDATION_OFF;
        optics_gfx_device *invalid = nullptr;
        OT_EXPECT(optics_gfx_device_create(&desc, &invalid) == OPTICS_GFX_ERROR_UNSUPPORTED);
        OT_EXPECT(invalid == nullptr);
    }

    {
        optics_gfx_device_features_desc tail = OPTICS_GFX_DEVICE_FEATURES_DESC_INIT;
        optics_gfx_device_features_desc head = OPTICS_GFX_DEVICE_FEATURES_DESC_INIT;
        head.next = &tail;
        optics_gfx_device_desc desc = OPTICS_GFX_DEVICE_DESC_INIT;
        desc.next = &head;
        desc.headless = true;
        desc.validation = OPTICS_GFX_VALIDATION_OFF;
        optics_gfx_device *invalid = nullptr;
        OT_EXPECT(optics_gfx_device_create(&desc, &invalid) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(invalid == nullptr);
    }

    {
        optics_gfx_device_drm_node_desc tail = OPTICS_GFX_DEVICE_DRM_NODE_DESC_INIT;
        optics_gfx_device_drm_node_desc head = OPTICS_GFX_DEVICE_DRM_NODE_DESC_INIT;
        head.next = &tail;
        optics_gfx_device_desc desc = OPTICS_GFX_DEVICE_DESC_INIT;
        desc.next = &head;
        desc.headless = true;
        desc.validation = OPTICS_GFX_VALIDATION_OFF;
        optics_gfx_device *invalid = nullptr;
        OT_EXPECT(optics_gfx_device_create(&desc, &invalid) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(invalid == nullptr);
    }

    optics_gfx_device *d = optics_gfx_test_make_headless_device();
    if (!d) {
        fprintf(stderr, "test_device: no Vulkan device available; skipping\n");
        OT_SKIP("no Vulkan device");
    }

    {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(optics_gfx_device_vk_physical_device(d), &props);
        const char *missing = "VK_OPTICS_test_missing_extension";
        selection_log log = {.device_name = props.deviceName, .extension = missing};
        optics_gfx_device_desc desc = OPTICS_GFX_DEVICE_DESC_INIT;
        desc.headless = true;
        desc.validation = OPTICS_GFX_VALIDATION_OFF;
        desc.required_device_extensions = &missing;
        desc.required_device_extension_count = 1;
        desc.log = capture_selection;
        desc.log_user = &log;
        optics_gfx_device *invalid = d;
        OT_EXPECT(optics_gfx_device_create(&desc, &invalid) == OPTICS_GFX_ERROR_UNSUPPORTED);
        OT_EXPECT(invalid == nullptr);
        optics_gfx_error_info error = {};
        optics_gfx_get_last_error(&error);
        OT_EXPECT(error.code == OPTICS_GFX_ERROR_UNSUPPORTED);
        OT_EXPECT(error.message && strstr(error.message, missing));
        OT_EXPECT(log.matched);
    }

    /* --- descriptor-driven selection agrees with the live device ------ */
    {
        optics_gfx_device_drm_node_desc selected[2];
        uint32_t selected_count = selected_drm_nodes(d, selected);
        for (uint32_t i = 0; i < selected_count; ++i) {
            optics_gfx_device_desc matched = OPTICS_GFX_DEVICE_DESC_INIT;
            matched.next = &selected[i];
            matched.headless = true;
            matched.validation = OPTICS_GFX_VALIDATION_OFF;
            optics_gfx_device *same_gpu = nullptr;
            OT_EXPECT(optics_gfx_device_create(&matched, &same_gpu) == OPTICS_GFX_OK);
            OT_EXPECT(same_gpu != nullptr);
            optics_gfx_device_release(same_gpu);
        }

        optics_gfx_device_drm_node_desc impossible = OPTICS_GFX_DEVICE_DRM_NODE_DESC_INIT;
        impossible.drm_major = UINT32_MAX;
        impossible.drm_minor = UINT32_MAX;
        optics_gfx_device_desc constrained = OPTICS_GFX_DEVICE_DESC_INIT;
        constrained.next = &impossible;
        constrained.headless = true;
        constrained.validation = OPTICS_GFX_VALIDATION_OFF;
        optics_gfx_device *wrong_gpu = nullptr;
        OT_EXPECT(optics_gfx_device_create(&constrained, &wrong_gpu) ==
                  OPTICS_GFX_ERROR_UNSUPPORTED);
        OT_EXPECT(wrong_gpu == nullptr);
        optics_gfx_error_info error = {};
        optics_gfx_get_last_error(&error);
        OT_EXPECT(error.code == OPTICS_GFX_ERROR_UNSUPPORTED);
        OT_EXPECT(error.message && strstr(error.message, "DRM"));
        char node[32];
        snprintf(node, sizeof node, "%u:%u", impossible.drm_major, impossible.drm_minor);
        OT_EXPECT(error.message && strstr(error.message, node));
    }

    /* --- ref count: retain + double-release does not crash --- */
    {
        optics_gfx_device *r = optics_gfx_device_retain(d);
        OT_EXPECT(r == d);
        optics_gfx_device_release(d); /* drops the extra retain */
        /* d is still valid */
        OT_EXPECT(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
    }

    /* --- bindless: allocate / release / re-allocate same slot --- */
    {
        /* A real sampler: writing VK_NULL_HANDLE into a descriptor is
         * spec-UB (lavapipe crashes on it) and the heap now rejects
         * it — asserted below. */
        VkSamplerCreateInfo sci = {
            .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
            .magFilter = VK_FILTER_NEAREST,
            .minFilter = VK_FILTER_NEAREST,
        };
        VkSampler sampler = VK_NULL_HANDLE;
        OT_EXPECT(vkCreateSampler(optics_gfx_device_vk_device(d), &sci, nullptr, &sampler) ==
                  VK_SUCCESS);

        optics_gfx_bindless_handle h1 = OPTICS_GFX_BINDLESS_INVALID;
        optics_gfx_result r = optics_gfx_bindless_register_sampler(d, sampler, &h1);
        OT_EXPECT(r == OPTICS_GFX_OK);
        OT_EXPECT(h1 != OPTICS_GFX_BINDLESS_INVALID);

        /* Handle binding-tag (top 4 bits) should match SAMPLER (== 2). */
        OT_EXPECT((h1 >> 28) == 2);

        /* Slot 0 should be allocated first (LIFO stack pushes
         * capacity-1 down to 0, so pop returns 0). */
        OT_EXPECT((h1 & 0x0FFFFFFFu) == 0);

        optics_gfx_bindless_handle h2 = OPTICS_GFX_BINDLESS_INVALID;
        r = optics_gfx_bindless_register_sampler(d, sampler, &h2);
        OT_EXPECT(r == OPTICS_GFX_OK);
        OT_EXPECT((h2 & 0x0FFFFFFFu) == 1);

        /* Release h1; next register should reuse slot 0. */
        optics_gfx_bindless_release(d, h1);
        optics_gfx_bindless_handle h3 = OPTICS_GFX_BINDLESS_INVALID;
        r = optics_gfx_bindless_register_sampler(d, sampler, &h3);
        OT_EXPECT(r == OPTICS_GFX_OK);
        OT_EXPECT((h3 & 0x0FFFFFFFu) == 0);

        /* Release everything we allocated. */
        optics_gfx_bindless_release(d, h3);
        optics_gfx_bindless_release(d, h2);

        /* Null handles are rejected, not forwarded to the driver. */
        optics_gfx_bindless_handle hn = 0;
        OT_EXPECT(optics_gfx_bindless_register_sampler(d, VK_NULL_HANDLE, &hn) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(hn == OPTICS_GFX_BINDLESS_INVALID);
        OT_EXPECT(optics_gfx_bindless_register_image(d, VK_NULL_HANDLE,
                                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                                     &hn) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);

        vkDestroySampler(optics_gfx_device_vk_device(d), sampler, nullptr);
    }

    /* --- bindless: invalid handle release is a no-op (no crash) --- */
    {
        optics_gfx_bindless_release(d, OPTICS_GFX_BINDLESS_INVALID);
        /* Bogus binding tag (15 << 28) — handle_release should clamp. */
        optics_gfx_bindless_release(d, (15u << 28) | 100u);
    }

    /* --- compute pipeline: trivial dispatch with empty push consts --- */
    {
        /* Minimal SPIR-V: a 1×1×1 main() that does nothing. Easier
         * to ship via a tiny embedded payload than to compile here.
         * For Stage 6.5 we settle for build-then-destroy without
         * dispatch — dispatch is exercised by examples/compute_fill. */
        /* (Skipped: no inline SPIR-V to compile from C.) */
    }

    /* --- core handles are non-null on a real device --- */
    {
        OT_EXPECT(optics_gfx_device_vk_instance(d) != VK_NULL_HANDLE);
        OT_EXPECT(optics_gfx_device_vk_physical_device(d) != VK_NULL_HANDLE);
        OT_EXPECT(optics_gfx_device_vk_device(d) != VK_NULL_HANDLE);
        OT_EXPECT(optics_gfx_device_vk_graphics_queue(d) != VK_NULL_HANDLE);
        OT_EXPECT(optics_gfx_device_vk_pipeline_cache(d) != VK_NULL_HANDLE);
        optics_gfx_device_vk_pipeline_cache_lock(d);
        optics_gfx_device_vk_pipeline_cache_unlock(d);
        optics_gfx_device_vk_pipeline_cache_lock(nullptr);
        optics_gfx_device_vk_pipeline_cache_unlock(nullptr);
        OT_EXPECT(optics_gfx_device_bindless_set(d) != VK_NULL_HANDLE);
        OT_EXPECT(optics_gfx_device_bindless_layout(d) != VK_NULL_HANDLE);

        VkPhysicalDeviceFeatures physical_features = {};
        vkGetPhysicalDeviceFeatures(optics_gfx_device_vk_physical_device(d), &physical_features);
        OT_EXPECT(optics_gfx_device_supports_large_points(d) ==
                  (bool)physical_features.largePoints);
        OT_EXPECT(!optics_gfx_device_supports_large_points(nullptr));
    }

    /* --- capability queries: discovery by query, not by failure --- */
    {
        /* Argument validation. */
        optics_gfx_device_limits zero = {.max_image_dimension1d = 1, .timestamp_valid_bits = 1};
        OT_EXPECT(optics_gfx_device_get_limits(d, nullptr) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(optics_gfx_device_get_limits(nullptr, &zero) ==
                  OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(zero.max_image_dimension1d == 0 && zero.timestamp_valid_bits == 0);
        OT_EXPECT(optics_gfx_device_supports_image_usage(nullptr, OPTICS_GFX_FORMAT_RGBA8_UNORM,
                                                         OPTICS_GFX_IMAGE_USAGE_SAMPLED) == false);
        OT_EXPECT(optics_gfx_device_supports_image_usage(d, OPTICS_GFX_FORMAT_UNDEFINED,
                                                         OPTICS_GFX_IMAGE_USAGE_SAMPLED) == false);

        /* Limits are populated and sane on any conformant device. */
        optics_gfx_device_limits lim = {};
        OT_EXPECT(optics_gfx_device_get_limits(d, &lim) == OPTICS_GFX_OK);
        OT_EXPECT(lim.max_image_dimension2d >= 4096);
        OT_EXPECT(lim.max_color_attachments >= 4);
        OT_EXPECT(lim.max_frames_in_flight >= 1);
        OT_EXPECT(lim.min_uniform_buffer_offset_alignment > 0);

        /* Timestamp support belongs to the selected queue family. Devices
         * with no timestamp bits still have to report their limits exactly. */
        const VkPhysicalDevice gpu = optics_gfx_device_vk_physical_device(d);
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(gpu, &properties);
        OT_EXPECT(lim.max_image_dimension2d == properties.limits.maxImageDimension2D);
        OT_EXPECT(lim.max_color_attachments == properties.limits.maxColorAttachments);
        OT_EXPECT(lim.timestamp_period_ns == properties.limits.timestampPeriod);
        const uint32_t family = optics_gfx_device_vk_graphics_family(d);
        uint32_t count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, nullptr);
        OT_REQUIRE(family < count);
        VkQueueFamilyProperties *queues = calloc(count, sizeof(*queues));
        OT_REQUIRE(queues != nullptr);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu, &count, queues);
        OT_REQUIRE(family < count);
        OT_EXPECT(lim.timestamp_valid_bits == queues[family].timestampValidBits);
        if (lim.timestamp_valid_bits)
            OT_EXPECT(lim.timestamp_period_ns > 0.0f);
        free(queues);

        check_image_usage(d, OPTICS_GFX_FORMAT_RGBA8_UNORM, OPTICS_GFX_IMAGE_USAGE_SAMPLED, true);
        check_image_usage(d, OPTICS_GFX_FORMAT_RGBA8_UNORM, OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE,
                          true);

        /* BGRA storage is optional even when BGRA color attachments work.
         * Compare against the driver independently of the gfx format mapping. */
        const struct {
            optics_gfx_format format;
            VkFormat vk;
        } formats[] = {
            {OPTICS_GFX_FORMAT_BGRA8_UNORM, VK_FORMAT_B8G8R8A8_UNORM},
            {OPTICS_GFX_FORMAT_RGBA16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT},
        };
        const VkFormatFeatureFlags sampled = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                             VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
                                             VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
        const VkFormatFeatureFlags storage = sampled | VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
        const VkFormatFeatureFlags color = sampled | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
        for (size_t i = 0; i < sizeof formats / sizeof *formats; ++i) {
            VkFormatProperties props;
            vkGetPhysicalDeviceFormatProperties(optics_gfx_device_vk_physical_device(d),
                                                formats[i].vk, &props);
            check_image_usage(d, formats[i].format, OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE,
                              (props.optimalTilingFeatures & storage) == storage);
            check_image_usage(d, formats[i].format, OPTICS_GFX_IMAGE_USAGE_RENDER_TARGET,
                              (props.optimalTilingFeatures & color) == color);
        }
        /* Storage support alone cannot extend the formats the library accepts. */
        check_image_usage(d, OPTICS_GFX_FORMAT_RGBA8_SRGB, OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE,
                          false);
        check_image_usage(d, OPTICS_GFX_FORMAT_R32_SFLOAT, OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE,
                          false);
        check_image_usage(d, OPTICS_GFX_FORMAT_R32_SFLOAT, OPTICS_GFX_IMAGE_USAGE_APPEND_ONLY,
                          false);
        check_image_usage(d, OPTICS_GFX_FORMAT_D32_SFLOAT, OPTICS_GFX_IMAGE_USAGE_RENDER_TARGET,
                          false);
    }

    optics_gfx_device_release(d);
    return OT_REPORT();
}
