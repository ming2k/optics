/*
 * Surface + swapchain / offscreen target + per-frame state.
 *
 * Caller creates VkSurfaceKHR via GLFW/SDL/raw platform code and
 * hands it in via optics_gfx_surface_desc.vk_surface_khr. gfx owns the
 * VkSwapchainKHR (or, for an offscreen surface, the per-frame color
 * images per ADR-0013 — 8-bit by default, deep-color/HDR containers
 * via the color-space and offscreen-format extensions) and the
 * per-frame command pools / semaphores / fence.
 *
 * GPU memory helpers, the transient ring, and one-shot upload paths
 * live in memory.c and oneshot.c.
 */
#include "internal.h"

#include <optics/gfx/dmabuf.h>

#ifdef OPTICS_GFX_HAVE_DMABUF
#include <fcntl.h>
#include <unistd.h> /* close() on exported dma-buf / sync fds */
#endif

/* OPTICS_GFX_DRM_FORMAT_MOD_LINEAR == 0 (see drm_fourcc.h). We avoid the libdrm header
 * dependency here because the modifier value is all we need for export, and
 * dmabuf.c (the import side) already keeps the same convention. */
#define OPTICS_GFX_DRM_FORMAT_MOD_LINEAR 0ULL
#include <optics/gfx/vulkan.h>

#include <math.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct optics_gfx_surface_image_storage {
    uint32_t capacity;
    VkImage *images;
    VkImageView *views;
    VkImageLayout *layouts;
    bool *foreign_owned;
    uint32_t *export_leases;
    /* Content epoch each presented image is synchronised with (ADR-0149). */
    uint64_t *epochs;
    bool *sync_exported;
    VkSemaphore *render_finished;
    optics_gfx_vk_alloc *allocs;
    /* Bindless sampled-image handles for the views (ADR-0069): the canvas
     * LOAD seed blit samples the previous contents of the very image it
     * will overwrite. OPTICS_GFX_BINDLESS_INVALID while unregistered. */
    uint32_t *bindless;
} optics_gfx_surface_image_storage;

struct optics_gfx_surface_dmabuf_lease {
    optics_gfx_surface *surface; /* retained */
    uint32_t slot;
};

struct optics_gfx_readback {
    optics_gfx_device *device;
    optics_gfx_staging_buf *staging;
    VkFormat format;
    optics_gfx_readback_region region;
};

/* ADR-0149 content image: created/destroyed with each swapchain generation. */
static void content_image_destroy(optics_gfx_surface *s);
static optics_gfx_result content_image_create(optics_gfx_surface *s, uint32_t w, uint32_t h,
                                              VkFormat format);

static void image_storage_free(optics_gfx_device *d, optics_gfx_surface_image_storage *storage) {
    if (!storage)
        return;
    optics_gfx_internal_free(d, storage->images);
    optics_gfx_internal_free(d, storage->views);
    optics_gfx_internal_free(d, storage->layouts);
    optics_gfx_internal_free(d, storage->foreign_owned);
    optics_gfx_internal_free(d, storage->export_leases);
    optics_gfx_internal_free(d, storage->epochs);
    optics_gfx_internal_free(d, storage->sync_exported);
    optics_gfx_internal_free(d, storage->render_finished);
    optics_gfx_internal_free(d, storage->allocs);
    optics_gfx_internal_free(d, storage->bindless);
    *storage = (optics_gfx_surface_image_storage){};
}

static void *image_storage_alloc_array(optics_gfx_device *d, uint32_t count, size_t element_size) {
    size_t bytes = 0;
    if (ckd_mul(&bytes, (size_t)count, element_size))
        return nullptr;
    return optics_gfx_internal_alloc(d, bytes);
}

static bool image_storage_alloc(optics_gfx_device *d, uint32_t count,
                                optics_gfx_surface_image_storage *storage) {
    *storage = (optics_gfx_surface_image_storage){};
    if (count == 0)
        return false;

    storage->images = image_storage_alloc_array(
        d, count, sizeof(*storage->images)); // NOLINT(bugprone-sizeof-expression)
    storage->views = image_storage_alloc_array(
        d, count, sizeof(*storage->views)); // NOLINT(bugprone-sizeof-expression)
    storage->layouts = image_storage_alloc_array(
        d, count, sizeof(*storage->layouts)); // NOLINT(bugprone-sizeof-expression)
    storage->foreign_owned = image_storage_alloc_array(d, count, sizeof(*storage->foreign_owned));
    storage->export_leases = image_storage_alloc_array(d, count, sizeof(*storage->export_leases));
    storage->epochs = image_storage_alloc_array(d, count, sizeof(*storage->epochs));
    storage->sync_exported = image_storage_alloc_array(
        d, count, sizeof(*storage->sync_exported)); // NOLINT(bugprone-sizeof-expression)
    storage->render_finished = image_storage_alloc_array(
        d, count, sizeof(*storage->render_finished)); // NOLINT(bugprone-sizeof-expression)
    storage->allocs = image_storage_alloc_array(
        d, count, sizeof(*storage->allocs)); // NOLINT(bugprone-sizeof-expression)
    storage->bindless = image_storage_alloc_array(d, count, sizeof(*storage->bindless));
    if (!storage->images || !storage->views || !storage->layouts || !storage->foreign_owned ||
        !storage->export_leases || !storage->epochs || !storage->sync_exported ||
        !storage->render_finished || !storage->allocs || !storage->bindless) {
        image_storage_free(d, storage);
        return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        storage->bindless[i] = OPTICS_GFX_BINDLESS_INVALID;
        storage->epochs[i] = OPTICS_GFX_CONTENT_EPOCH_NONE;
    }
    storage->capacity = count;
    return true;
}

static void surface_take_image_storage(optics_gfx_surface *s,
                                       optics_gfx_surface_image_storage *storage, uint32_t count) {
    s->image_count = count;
    s->image_capacity = storage->capacity;
    s->images = storage->images;
    s->image_views = storage->views;
    s->image_layouts = storage->layouts;
    s->image_foreign_owned = storage->foreign_owned;
    s->image_export_leases = storage->export_leases;
    s->image_epoch = storage->epochs;
    s->image_sync_exported = storage->sync_exported;
    s->render_finished = storage->render_finished;
    s->image_allocs = storage->allocs;
    s->image_bindless = storage->bindless;
    *storage = (optics_gfx_surface_image_storage){};
}

static void surface_free_image_storage(optics_gfx_surface *s) {
    optics_gfx_surface_image_storage storage = {
        .capacity = s->image_capacity,
        .images = s->images,
        .views = s->image_views,
        .layouts = s->image_layouts,
        .foreign_owned = s->image_foreign_owned,
        .export_leases = s->image_export_leases,
        .epochs = s->image_epoch,
        .sync_exported = s->image_sync_exported,
        .render_finished = s->render_finished,
        .allocs = s->image_allocs,
        .bindless = s->image_bindless,
    };
    image_storage_free(s->device, &storage);
    s->image_count = 0;
    s->image_capacity = 0;
    s->images = nullptr;
    s->image_views = nullptr;
    s->image_layouts = nullptr;
    s->image_foreign_owned = nullptr;
    s->image_export_leases = nullptr;
    s->image_epoch = nullptr;
    s->image_sync_exported = nullptr;
    s->render_finished = nullptr;
    s->image_allocs = nullptr;
    s->image_bindless = nullptr;
}

/* ------------------------------------------------------------------ */
/*  Swapchain format / present-mode selection                          */
/* ------------------------------------------------------------------ */

/* ADR-0069: a requested optics_gfx_color_space is mapped to its Vulkan
 * (colorSpace, format) candidates; negotiation walks the caller's
 * preference list in order. Spaces with no VkColorSpaceKHR
 * representation (SDR BT.2020 gamma, custom primaries) are unmappable
 * and simply never match. */
typedef struct surface_space_mapping {
    VkColorSpaceKHR vk;
    VkFormat preferred[3]; /* tried first, VK_FORMAT_UNDEFINED-terminated;
                            * any format with `vk` is accepted as fallback */
} surface_space_mapping;

static bool color_space_to_vk(optics_gfx_color_space cs, surface_space_mapping *out) {
#define MAP(vk_, ...)                                                                              \
    do {                                                                                           \
        *out = (surface_space_mapping){(vk_), {__VA_ARGS__}};                                      \
        return true;                                                                               \
    } while (0)
    switch (cs.primaries) {
    case OPTICS_GFX_PRIMARIES_BT709:
        if (cs.transfer == OPTICS_GFX_TRANSFER_SRGB)
            MAP(VK_COLOR_SPACE_SRGB_NONLINEAR_KHR, VK_FORMAT_B8G8R8A8_UNORM,
                VK_FORMAT_R8G8B8A8_UNORM);
        if (cs.transfer == OPTICS_GFX_TRANSFER_LINEAR)
            /* sRGB-linear and scRGB are the same {primaries, transfer};
             * the extended space is the scRGB surface intent. */
            MAP(VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT, VK_FORMAT_R16G16B16A16_SFLOAT);
        return false;
    case OPTICS_GFX_PRIMARIES_DISPLAY_P3:
        if (cs.transfer == OPTICS_GFX_TRANSFER_SRGB)
            MAP(VK_COLOR_SPACE_DISPLAY_P3_NONLINEAR_EXT, VK_FORMAT_B8G8R8A8_UNORM,
                VK_FORMAT_R8G8B8A8_UNORM);
        if (cs.transfer == OPTICS_GFX_TRANSFER_LINEAR)
            MAP(VK_COLOR_SPACE_DISPLAY_P3_LINEAR_EXT, VK_FORMAT_R16G16B16A16_SFLOAT);
        return false;
    case OPTICS_GFX_PRIMARIES_BT2020:
        if (cs.transfer == OPTICS_GFX_TRANSFER_PQ)
            MAP(VK_COLOR_SPACE_HDR10_ST2084_EXT, VK_FORMAT_A2B10G10R10_UNORM_PACK32,
                VK_FORMAT_R16G16B16A16_SFLOAT);
        if (cs.transfer == OPTICS_GFX_TRANSFER_HLG)
            MAP(VK_COLOR_SPACE_HDR10_HLG_EXT, VK_FORMAT_A2B10G10R10_UNORM_PACK32,
                VK_FORMAT_R16G16B16A16_SFLOAT);
        if (cs.transfer == OPTICS_GFX_TRANSFER_LINEAR)
            MAP(VK_COLOR_SPACE_BT2020_LINEAR_EXT, VK_FORMAT_R16G16B16A16_SFLOAT);
        return false;
    case OPTICS_GFX_PRIMARIES_ADOBE_RGB:
        if (cs.transfer == OPTICS_GFX_TRANSFER_GAMMA)
            MAP(VK_COLOR_SPACE_ADOBERGB_NONLINEAR_EXT, VK_FORMAT_B8G8R8A8_UNORM);
        if (cs.transfer == OPTICS_GFX_TRANSFER_LINEAR)
            MAP(VK_COLOR_SPACE_ADOBERGB_LINEAR_EXT, VK_FORMAT_R16G16B16A16_SFLOAT);
        return false;
    default:
        return false;
    }
#undef MAP
}

/* Best-effort inverse for reporting when negotiation falls off the end
 * of the preference list. Unrepresentable spaces report as sRGB. */
static optics_gfx_color_space color_space_from_vk(VkColorSpaceKHR vk) {
    switch (vk) {
    case VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT:
        return (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_SCRGB;
    case VK_COLOR_SPACE_DISPLAY_P3_NONLINEAR_EXT:
        return (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_DISPLAY_P3;
    case VK_COLOR_SPACE_DISPLAY_P3_LINEAR_EXT:
        return (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_DISPLAY_P3_LINEAR;
    case VK_COLOR_SPACE_ADOBERGB_NONLINEAR_EXT:
        return (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_ADOBE_RGB;
    case VK_COLOR_SPACE_ADOBERGB_LINEAR_EXT:
        return (optics_gfx_color_space){
            OPTICS_GFX_PRIMARIES_ADOBE_RGB, OPTICS_GFX_TRANSFER_LINEAR, 0.0f, {}};
    case VK_COLOR_SPACE_HDR10_ST2084_EXT:
        return (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_BT2020_PQ;
    case VK_COLOR_SPACE_HDR10_HLG_EXT:
        return (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_BT2020_HLG;
    case VK_COLOR_SPACE_BT2020_LINEAR_EXT:
        return (optics_gfx_color_space){
            OPTICS_GFX_PRIMARIES_BT2020, OPTICS_GFX_TRANSFER_LINEAR, 0.0f, {}};
    default: /* SRGB_NONLINEAR, BT709_NONLINEAR, PASS_THROUGH, ... */
        return (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_SRGB;
    }
}

static VkSurfaceFormatKHR negotiate_format(VkPhysicalDevice pd, VkSurfaceKHR srf,
                                           const optics_gfx_color_space *spaces,
                                           uint32_t space_count,
                                           optics_gfx_color_space *out_actual) {
    VkSurfaceFormatKHR fallback = {VK_FORMAT_UNDEFINED, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    *out_actual = (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_SRGB;
    uint32_t count = 0;
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(pd, srf, &count, nullptr) != VK_SUCCESS)
        return fallback;
    if (count == 0)
        return fallback;
    VkSurfaceFormatKHR *fmts = calloc(count, sizeof(*fmts));
    if (!fmts)
        return fallback;
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(pd, srf, &count, fmts) != VK_SUCCESS) {
        free(fmts);
        return fallback;
    }

    for (uint32_t si = 0; si < space_count; ++si) {
        surface_space_mapping map;
        if (!color_space_to_vk(spaces[si], &map))
            continue;
        /* Pass 0: a preferred format; pass 1: any format with the
         * color space (e.g. an RGBA16F scRGB swapchain). */
        for (int pass = 0; pass < 2; ++pass) {
            for (uint32_t i = 0; i < count; ++i) {
                if (fmts[i].colorSpace != map.vk)
                    continue;
                if (pass == 0) {
                    bool pref = false;
                    for (int f = 0; f < 3 && map.preferred[f] != VK_FORMAT_UNDEFINED; ++f)
                        pref |= fmts[i].format == map.preferred[f];
                    if (!pref)
                        continue;
                }
                VkSurfaceFormatKHR r = fmts[i];
                *out_actual = spaces[si];
                free(fmts);
                return r;
            }
        }
    }
    /* Nothing matched: take whatever the compositor offered first. */
    VkSurfaceFormatKHR r = fmts[0];
    *out_actual = color_space_from_vk(fmts[0].colorSpace);
    free(fmts);
    return r;
}

/* The effective preference list: the caller's extension when present,
 * else the legacy hdr_preferred mapping whose observable pick order
 * (HDR10 A2B10, then scRGB, then BGRA8 sRGB) is preserved exactly. */
static void surface_color_preference(const optics_gfx_surface *s,
                                     const optics_gfx_color_space **out_spaces,
                                     uint32_t *out_count) {
    static const optics_gfx_color_space legacy_hdr[] = {
        OPTICS_GFX_COLOR_SPACE_BT2020_PQ,
        OPTICS_GFX_COLOR_SPACE_SCRGB,
        OPTICS_GFX_COLOR_SPACE_SRGB,
    };
    static const optics_gfx_color_space legacy_sdr[] = {
        OPTICS_GFX_COLOR_SPACE_SRGB,
    };
    if (s->requested_space_count > 0) {
        *out_spaces = s->requested_spaces;
        *out_count = s->requested_space_count;
        return;
    }
    *out_spaces = s->hdr_preferred ? legacy_hdr : legacy_sdr;
    *out_count = s->hdr_preferred ? 3u : 1u;
}

/* Pick the composite-alpha mode the swapchain will be presented with.
 *
 * For surfaces that want true per-pixel transparency (e.g. an IME popup
 * with rounded corners cleared to rgba(0,0,0,0)), OPAQUE forces the
 * compositor to treat the whole buffer as alpha=1 and the cleared
 * corners show up as solid black. Wayland's dmabuf / wl_shm contract is
 * premultiplied alpha, so PRE_MULTIPLIED is the right pick when the
 * compositor advertises it; INHERIT (defer to the wl_surface, which the
 * caller leaves without an opaque region) is the next best. OPAQUE is
 * only a last resort — it reproduces the "black corners" regression. */
static VkCompositeAlphaFlagBitsKHR pick_composite_alpha(VkCompositeAlphaFlagsKHR supported) {
    if (supported & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR)
        return VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
    if (supported & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR)
        return VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    if (supported & VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR)
        return VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR;
    return VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
}

static optics_gfx_present_mode present_mode_public(VkPresentModeKHR m) {
    switch (m) {
    case VK_PRESENT_MODE_FIFO_KHR:
        return OPTICS_GFX_PRESENT_MODE_FIFO;
    case VK_PRESENT_MODE_MAILBOX_KHR:
        return OPTICS_GFX_PRESENT_MODE_MAILBOX;
    case VK_PRESENT_MODE_IMMEDIATE_KHR:
        return OPTICS_GFX_PRESENT_MODE_IMMEDIATE;
    default:
        return OPTICS_GFX_PRESENT_MODE_NONE;
    }
}

static VkPresentModeKHR pick_present_mode(VkPhysicalDevice pd, VkSurfaceKHR srf, bool vsync) {
    if (vsync)
        return VK_PRESENT_MODE_FIFO_KHR; /* guaranteed to be supported */

    uint32_t count = 0;
    if (vkGetPhysicalDeviceSurfacePresentModesKHR(pd, srf, &count, nullptr) != VK_SUCCESS) {
        return VK_PRESENT_MODE_FIFO_KHR;
    }
    if (count == 0)
        return VK_PRESENT_MODE_FIFO_KHR;
    VkPresentModeKHR *modes = calloc(count, sizeof(*modes));
    if (!modes)
        return VK_PRESENT_MODE_FIFO_KHR;
    if (vkGetPhysicalDeviceSurfacePresentModesKHR(pd, srf, &count, modes) != VK_SUCCESS) {
        free(modes);
        return VK_PRESENT_MODE_FIFO_KHR;
    }

    VkPresentModeKHR pick = VK_PRESENT_MODE_FIFO_KHR;
    for (uint32_t i = 0; i < count; ++i) {
        if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR) {
            pick = modes[i];
            break;
        }
        if (modes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR)
            pick = modes[i]; /* keep, but prefer mailbox */
    }
    free(modes);
    return pick;
}

/* ------------------------------------------------------------------ */
/*  Per-frame binary semaphore reset                                  */
/* ------------------------------------------------------------------ */

/* Destroy + recreate acquire semaphores after swapchain failure. A binary
 * semaphore signalled by an acquire whose submit was discarded cannot be
 * reused. Caller must have already waited the device idle. Present-wait
 * semaphores are owned by swapchain image and recreated by swapchain setup. */
static bool reset_frame_semaphores(optics_gfx_surface *s) {
    VkDevice vkd = s->device->device;
    VkSemaphoreCreateInfo sem = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (uint32_t i = 0; i < s->frames_in_flight; ++i) {
        optics_gfx_per_frame *f = &s->frames[i];
        if (f->image_acquired)
            optics_gfx_vk_semaphore_object_destroyed(s->device, f->image_acquired);
        f->image_acquired = VK_NULL_HANDLE;

        VkResult vr = vkCreateSemaphore(vkd, &sem, nullptr, &f->image_acquired);
        if (vr == VK_SUCCESS)
            optics_gfx_vk_semaphore_object_created(s->device, f->image_acquired);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                               "vkCreateSemaphore (image_acquired) failed", vr);
            return false;
        }
    }
    return true;
}

/* ------------------------------------------------------------------ */
/*  Swapchain create / destroy                                        */
/* ------------------------------------------------------------------ */

optics_gfx_result optics_gfx_surface_create_swapchain(optics_gfx_surface *s, uint32_t want_w,
                                                      uint32_t want_h) {
    VkSurfaceCapabilitiesKHR caps;
    VkResult vr =
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR(s->device->physical_device, s->vk_surface, &caps);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                           "GetPhysicalDeviceSurfaceCapabilities failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }

    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_C(0xffffffff)) {
        extent.width = want_w;
        extent.height = want_h;
        if (extent.width < caps.minImageExtent.width)
            extent.width = caps.minImageExtent.width;
        if (extent.height < caps.minImageExtent.height)
            extent.height = caps.minImageExtent.height;
        if (extent.width > caps.maxImageExtent.width)
            extent.width = caps.maxImageExtent.width;
        if (extent.height > caps.maxImageExtent.height)
            extent.height = caps.maxImageExtent.height;
    }
    if (extent.width == 0 || extent.height == 0) {
        /* Minimised; defer swapchain creation until next resize. The
         * reported color space is the top preference — negotiation
         * resumes with the real swapchain. */
        const optics_gfx_color_space *spaces;
        uint32_t space_count;
        surface_color_preference(s, &spaces, &space_count);
        s->output_color_space = spaces[0];
        s->content_space = s->has_output_override ? s->output_override : spaces[0];
        s->extent = (VkExtent2D){0, 0};
        return OPTICS_GFX_OK;
    }

    const optics_gfx_color_space *spaces;
    uint32_t space_count;
    surface_color_preference(s, &spaces, &space_count);
    optics_gfx_color_space actual_space;
    VkSurfaceFormatKHR fmt = negotiate_format(s->device->physical_device, s->vk_surface, spaces,
                                              space_count, &actual_space);
    VkPresentModeKHR pmode = pick_present_mode(s->device->physical_device, s->vk_surface, s->vsync);

    uint32_t image_count = caps.minImageCount;
    if (image_count < UINT32_MAX)
        image_count++;
    if (image_count <= s->frames_in_flight)
        image_count = s->frames_in_flight + 1u;
    if (caps.maxImageCount > 0 && image_count > caps.maxImageCount)
        image_count = caps.maxImageCount;
    bool readback_supported = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
    /* ADR-0069: the canvas LOAD seed blit samples the previous swapchain
     * contents, so presentation must tolerate SAMPLED. Universal in
     * practice; refuse the surface rather than ship a silent fallback. */
    if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_SAMPLED_BIT)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "surface does not support sampling swapchain images");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }

    VkSwapchainCreateInfoKHR sci = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = s->vk_surface,
        .minImageCount = image_count,
        .imageFormat = fmt.format,
        .imageColorSpace = fmt.colorSpace,
        .imageExtent = extent,
        .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                      VK_IMAGE_USAGE_SAMPLED_BIT |
                      (readback_supported ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0),
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = caps.currentTransform,
        .compositeAlpha = pick_composite_alpha(caps.supportedCompositeAlpha),
        .presentMode = pmode,
        .clipped = VK_TRUE,
        .oldSwapchain = s->swapchain, /* may be VK_NULL_HANDLE on first create */
    };

    VkSwapchainKHR new_swapchain = VK_NULL_HANDLE;
    vr = vkCreateSwapchainKHR(s->device->device, &sci, nullptr, &new_swapchain);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreateSwapchainKHR failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    /* A swapchain is recreated on every reconfigure, which is exactly where a
     * leaked old one hides (ADR-0130). */
    optics_gfx_vk_swapchain_object_created(s->device, new_swapchain);
    /* ADR-0187: report what the swapchain actually uses, not what was asked. */
    s->present_mode = present_mode_public(pmode);

    uint32_t got = 0;
    vr = vkGetSwapchainImagesKHR(s->device->device, new_swapchain, &got, nullptr);
    if (vr != VK_SUCCESS || got == 0) {
        optics_gfx_vk_swapchain_object_destroyed(s->device, new_swapchain);
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkGetSwapchainImagesKHR failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    optics_gfx_surface_image_storage storage = {};
    uint32_t new_count = 0;
    for (uint32_t attempt = 0; attempt < 3; ++attempt) {
        if (!image_storage_alloc(s->device, got, &storage)) {
            optics_gfx_vk_swapchain_object_destroyed(s->device, new_swapchain);
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY,
                            "swapchain image metadata allocation failed");
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        }
        new_count = got;
        vr = vkGetSwapchainImagesKHR(s->device->device, new_swapchain, &new_count, storage.images);
        if (vr == VK_SUCCESS)
            break;
        image_storage_free(s->device, &storage);
        if (vr != VK_INCOMPLETE ||
            vkGetSwapchainImagesKHR(s->device->device, new_swapchain, &got, nullptr) !=
                VK_SUCCESS ||
            got == 0) {
            optics_gfx_vk_swapchain_object_destroyed(s->device, new_swapchain);
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkGetSwapchainImagesKHR failed",
                               vr);
            return OPTICS_GFX_ERROR_BACKEND_FAILURE;
        }
    }
    if (vr != VK_SUCCESS || !storage.images) {
        image_storage_free(s->device, &storage);
        optics_gfx_vk_swapchain_object_destroyed(s->device, new_swapchain);
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                           "swapchain image count did not stabilise", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }

    VkSemaphoreCreateInfo sem_ci = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (uint32_t i = 0; i < new_count; ++i) {
        VkImageViewCreateInfo ivci = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = storage.images[i],
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = fmt.format,
            .subresourceRange =
                {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .baseMipLevel = 0,
                    .levelCount = 1,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
        };
        vr = vkCreateImageView(s->device->device, &ivci, nullptr, &storage.views[i]);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreateImageView failed", vr);
            goto new_swapchain_fail;
        }
        vr = vkCreateSemaphore(s->device->device, &sem_ci, nullptr, &storage.render_finished[i]);
        if (vr == VK_SUCCESS)
            optics_gfx_vk_semaphore_object_created(s->device, storage.render_finished[i]);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                               "vkCreateSemaphore (render_finished) failed", vr);
            goto new_swapchain_fail;
        }
        if (optics_gfx_bindless_register_image(s->device, storage.views[i],
                                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                               &storage.bindless[i]) != OPTICS_GFX_OK) {
            goto new_swapchain_fail;
        }
    }

    /* Commit only after every image-side resource for the new swapchain exists. */
    optics_gfx_surface_destroy_swapchain(s);
    s->swapchain = new_swapchain;
    s->format = fmt.format;
    s->color_space = fmt.colorSpace;
    s->output_color_space = actual_space;
    s->content_space = s->has_output_override ? s->output_override : actual_space;
    s->extent = extent;
    /* "HDR" per optics_gfx_surface_info.hdr: PQ, HLG, or extended-linear.
     * Wide-gamut SDR spaces (Display P3, Adobe RGB) are not HDR. */
    s->hdr_actual = (fmt.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT ||
                     fmt.colorSpace == VK_COLOR_SPACE_HDR10_HLG_EXT ||
                     fmt.colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT);
    s->readback_supported = readback_supported;
    surface_take_image_storage(s, &storage, new_count);
    for (uint32_t i = 0; i < new_count; ++i) {
        s->image_layouts[i] = VK_IMAGE_LAYOUT_UNDEFINED;
        s->image_foreign_owned[i] = false;
        s->image_export_leases[i] = 0;
        /* A recreated swapchain hands back images the presentation engine may
         * have recycled with arbitrary contents, so no image is synchronised
         * with the content image (ADR-0149). The content image itself survives
         * the swapchain: a resize changes the extent, which recreates it below,
         * but a format-only change would not. */
        s->image_epoch[i] = OPTICS_GFX_CONTENT_EPOCH_NONE;
    }

    /* ADR-0149: (re)create the content image at the new extent. Its previous
     * contents are not preserved across a resize — the extent changed, so every
     * pixel moved — which is why the epoch history is reset with it. */
    {
        optics_gfx_result cr = content_image_create(s, extent.width, extent.height, fmt.format);
        if (cr != OPTICS_GFX_OK) {
            /* Non-fatal: the surface renders full-extent into the acquired
             * image instead (see optics_gfx_surface_render_image). */
            s->content = (typeof(s->content)){.bindless = OPTICS_GFX_BINDLESS_INVALID};
            s->content.layout = VK_IMAGE_LAYOUT_UNDEFINED;
        }
        optics_gfx_damage_history_reset(&s->damage_history);
        s->presented_epoch = OPTICS_GFX_DAMAGE_EPOCH_NONE;
    }

    /* HDR10 static metadata rides the swapchain; reapply on every
     * (re)creation (ADR-0069). */
    if (s->hdr_metadata_present && s->device->pfn_set_hdr_metadata && s->hdr_actual)
        s->device->pfn_set_hdr_metadata(s->device->device, 1, &s->swapchain, &s->hdr_metadata);

    return OPTICS_GFX_OK;

new_swapchain_fail:
    for (uint32_t i = 0; i < new_count; ++i) {
        if (storage.bindless[i] != OPTICS_GFX_BINDLESS_INVALID)
            optics_gfx_bindless_release(s->device, storage.bindless[i]);
        if (storage.render_finished[i])
            optics_gfx_vk_semaphore_object_destroyed(s->device, storage.render_finished[i]);
        if (storage.views[i])
            vkDestroyImageView(s->device->device, storage.views[i], nullptr);
    }
    image_storage_free(s->device, &storage);
    optics_gfx_vk_swapchain_object_destroyed(s->device, new_swapchain);
    return OPTICS_GFX_ERROR_BACKEND_FAILURE;
}

/* ------------------------------------------------------------------ */
/*  Persistent content image (ADR-0149)                               */
/* ------------------------------------------------------------------ */

static void content_image_destroy(optics_gfx_surface *s) {
    optics_gfx_device *d = s->device;
    if (s->content.bindless != OPTICS_GFX_BINDLESS_INVALID)
        optics_gfx_bindless_release(d, s->content.bindless);
    if (s->content.view)
        vkDestroyImageView(d->device, s->content.view, nullptr);
    if (s->content.image)
        vkDestroyImage(d->device, s->content.image, nullptr);
    if (s->content.alloc.memory)
        optics_gfx_vk_deallocate(d, &s->content.alloc);
    s->content = (typeof(s->content)){.bindless = OPTICS_GFX_BINDLESS_INVALID};
    s->content.layout = VK_IMAGE_LAYOUT_UNDEFINED;
}

/* Create the authoritative frame buffer a windowed surface renders into.
 *
 * Usage is exactly what the pipeline asks of it: written by the output
 * transform (COLOR_ATTACHMENT), read by the LOAD seed (SAMPLED), and read by
 * the present-time copy into a swapchain image (TRANSFER_SRC). No TRANSFER_DST:
 * nothing else writes it.
 *
 * On failure the surface keeps working — `optics_gfx_surface_render_image` falls back
 * to the per-slot image, which makes each frame a full-extent render. That is
 * the pre-ADR-0149 behaviour, and it is correct, just not localised. */
static optics_gfx_result content_image_create(optics_gfx_surface *s, uint32_t w, uint32_t h,
                                              VkFormat format) {
    content_image_destroy(s);
    if (s->offscreen || w == 0 || h == 0 || format == VK_FORMAT_UNDEFINED)
        return OPTICS_GFX_OK;

    optics_gfx_device *d = s->device;
    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = format,
        .extent = {w, h, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    if (optics_gfx_vk_alloc_image(d, &ici, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &s->content.image,
                                  &s->content.alloc) != OPTICS_GFX_OK) {
        s->content.image = VK_NULL_HANDLE;
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    VkImageViewCreateInfo ivci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = s->content.image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = format,
        .subresourceRange =
            {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .levelCount = 1,
                .layerCount = 1,
            },
    };
    VkResult vr = vkCreateImageView(d->device, &ivci, nullptr, &s->content.view);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "content vkCreateImageView failed",
                           vr);
        content_image_destroy(s);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    if (optics_gfx_bindless_register_image(d, s->content.view,
                                           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                           &s->content.bindless) != OPTICS_GFX_OK) {
        s->content.bindless = OPTICS_GFX_BINDLESS_INVALID;
        content_image_destroy(s);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    s->content.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    s->content.width = w;
    s->content.height = h;
    return OPTICS_GFX_OK;
}

/* Which buffer a windowed frame's default pass renders into. */
VkImage optics_gfx_surface_render_image(const optics_gfx_surface *s) {
    if (!s)
        return VK_NULL_HANDLE;
    if (!s->offscreen && s->content.image)
        return s->content.image;
    return s->images[s->current_image];
}

VkImageView optics_gfx_surface_render_view(const optics_gfx_surface *s) {
    if (!s)
        return VK_NULL_HANDLE;
    if (!s->offscreen && s->content.view)
        return s->content.view;
    return s->image_views[s->current_image];
}

optics_gfx_bindless_handle optics_gfx_surface_render_bindless(const optics_gfx_surface *s) {
    if (!s)
        return OPTICS_GFX_BINDLESS_INVALID;
    if (!s->offscreen && s->content.image)
        return s->content.bindless;
    return s->image_bindless[s->current_image];
}

VkImageLayout *optics_gfx_surface_render_layout_slot(optics_gfx_surface *s) {
    if (!s)
        return nullptr;
    if (!s->offscreen && s->content.image)
        return &s->content.layout;
    return &s->image_layouts[s->current_image];
}

/* ------------------------------------------------------------------ */
/*  Offscreen images (ADR-0013)                                       */
/* ------------------------------------------------------------------ */

static void offscreen_destroy_images(optics_gfx_surface *s) {
    if (s->readback_staging) {
        optics_gfx_vk_staging_release(s->device, s->readback_staging);
        s->readback_staging = nullptr;
    }
    s->last_readback_slot = UINT32_MAX;
    s->last_readback_completed = false;
    s->last_readback_region = (optics_gfx_readback_region){};
    for (uint32_t i = 0; i < s->image_count; ++i) {
#ifdef OPTICS_GFX_HAVE_DMABUF
        if (s->image_memory_fd[i] >= 0) {
            close(s->image_memory_fd[i]);
            s->image_memory_fd[i] = -1;
        }
#endif
        if (s->image_bindless[i] != OPTICS_GFX_BINDLESS_INVALID)
            optics_gfx_bindless_release(s->device, s->image_bindless[i]);
        if (s->image_views[i])
            vkDestroyImageView(s->device->device, s->image_views[i], nullptr);
        if (s->images[i])
            vkDestroyImage(s->device->device, s->images[i], nullptr);
        if (s->image_allocs[i].memory)
            optics_gfx_vk_deallocate(s->device, &s->image_allocs[i]);
        if (s->render_finished[i])
            optics_gfx_vk_semaphore_object_destroyed(s->device, s->render_finished[i]);
        s->image_views[i] = VK_NULL_HANDLE;
        s->images[i] = VK_NULL_HANDLE;
        s->image_layouts[i] = VK_IMAGE_LAYOUT_UNDEFINED;
        s->image_foreign_owned[i] = false;
        s->image_export_leases[i] = 0;
        s->image_sync_exported[i] = false;
        s->render_finished[i] = VK_NULL_HANDLE;
        s->image_allocs[i] = (optics_gfx_vk_alloc){};
        s->image_bindless[i] = OPTICS_GFX_BINDLESS_INVALID;
    }
    surface_free_image_storage(s);
}

static bool offscreen_modifier_exportable(optics_gfx_device *d, VkFormat format,
                                          uint64_t modifier) {
    VkPhysicalDeviceExternalImageFormatInfo eifi = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,
        .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
    };
    VkPhysicalDeviceImageDrmFormatModifierInfoEXT mfi = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_DRM_FORMAT_MODIFIER_INFO_EXT,
        .pNext = &eifi,
        .drmFormatModifier = modifier,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    VkPhysicalDeviceImageFormatInfo2 ifi = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,
        .pNext = &mfi,
        .format = format,
        .type = VK_IMAGE_TYPE_2D,
        .tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
    };
    VkExternalImageFormatProperties efp = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES,
    };
    VkImageFormatProperties2 ifp = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,
        .pNext = &efp,
    };
    VkResult vr = vkGetPhysicalDeviceImageFormatProperties2(d->physical_device, &ifi, &ifp);
    return vr == VK_SUCCESS && (efp.externalMemoryProperties.externalMemoryFeatures &
                                VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT) != 0;
}

/* Container suitability for the written space's transfer function (the
 * ADR-0013 format field): linear content needs a float container, PQ/HLG
 * need at least 10 bit, gamma encodings accept any colour container.
 * The *_SRGB storage formats are deliberately excluded: the canvas
 * output transform owns the transfer encoding, and hardware re-encoding
 * on store would apply it twice. */
static bool offscreen_format_suitable(optics_gfx_transfer_func tf, VkFormat f) {
    switch (tf) {
    case OPTICS_GFX_TRANSFER_LINEAR:
        return f == VK_FORMAT_R16G16B16A16_SFLOAT;
    case OPTICS_GFX_TRANSFER_PQ:
    case OPTICS_GFX_TRANSFER_HLG:
        return f == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || f == VK_FORMAT_R16G16B16A16_SFLOAT;
    default:
        return f == VK_FORMAT_B8G8R8A8_UNORM || f == VK_FORMAT_R8G8B8A8_UNORM ||
               f == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || f == VK_FORMAT_R16G16B16A16_SFLOAT;
    }
}

/* Default container preference per transfer function when no
 * optics_gfx_surface_offscreen_format_desc constrains it: the historic 8-bit
 * default for gamma encodings, 10-bit then float for HDR, float for
 * linear. */
static uint32_t offscreen_default_formats(optics_gfx_transfer_func tf, VkFormat out[2]) {
    switch (tf) {
    case OPTICS_GFX_TRANSFER_LINEAR:
        out[0] = VK_FORMAT_R16G16B16A16_SFLOAT;
        return 1;
    case OPTICS_GFX_TRANSFER_PQ:
    case OPTICS_GFX_TRANSFER_HLG:
        out[0] = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
        out[1] = VK_FORMAT_R16G16B16A16_SFLOAT;
        return 2;
    default:
        out[0] = VK_FORMAT_B8G8R8A8_UNORM;
        out[1] = VK_FORMAT_R8G8B8A8_UNORM;
        return 2;
    }
}

/* Feature check for the plain OPTIMAL-tiling (non-export) path; the
 * modifier path checks per-modifier tiling features instead. */
static bool offscreen_format_optimal_renderable(optics_gfx_device *d, VkFormat format) {
    VkFormatProperties props;
    vkGetPhysicalDeviceFormatProperties(d->physical_device, format, &props);
    const VkFormatFeatureFlags need =
        VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
        VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    return (props.optimalTilingFeatures & need) == need;
}

/* Query which modifiers support rendering + export for `format`.
 * `allowed_modifiers`, when present, is a producer preference order:
 * compositors put device-native tiled layouts first and LINEAR last.
 * Respecting that order is essential for high-resolution animated
 * scanout targets; unconditionally preferring LINEAR turns every
 * frame into an uncompressed full-image memory write. Without an
 * explicit order, prefer any native layout and keep LINEAR as the
 * compatibility fallback. */
static bool offscreen_pick_modifier(optics_gfx_surface *s, VkFormat format,
                                    const uint64_t *allowed_modifiers,
                                    uint32_t allowed_modifier_count, uint64_t *out) {
    optics_gfx_device *d = s->device;
    VkDrmFormatModifierPropertiesListEXT list = {
        .sType = VK_STRUCTURE_TYPE_DRM_FORMAT_MODIFIER_PROPERTIES_LIST_EXT,
    };
    VkFormatProperties2 fprops = {
        .sType = VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_2,
        .pNext = &list,
    };
    vkGetPhysicalDeviceFormatProperties2(d->physical_device, format, &fprops);
    if (list.drmFormatModifierCount == 0)
        return false;
    VkDrmFormatModifierPropertiesEXT *mods =
        optics_gfx_internal_alloc(d, sizeof(*mods) * list.drmFormatModifierCount);
    if (!mods)
        return false;
    list.pDrmFormatModifierProperties = mods;
    vkGetPhysicalDeviceFormatProperties2(d->physical_device, format, &fprops);
    const uint32_t need = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
                          VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    uint64_t chosen = 0;
    bool found = false;
    if (allowed_modifiers && allowed_modifier_count > 0) {
        for (uint32_t preferred = 0; preferred < allowed_modifier_count && !found; ++preferred) {
            for (uint32_t i = 0; i < list.drmFormatModifierCount; ++i) {
                if (mods[i].drmFormatModifier != allowed_modifiers[preferred])
                    continue;
                if ((mods[i].drmFormatModifierTilingFeatures & need) != need ||
                    mods[i].drmFormatModifierPlaneCount != 1)
                    continue;
                if (!offscreen_modifier_exportable(d, format, mods[i].drmFormatModifier))
                    continue;
                chosen = mods[i].drmFormatModifier;
                found = true;
                break;
            }
        }
    } else {
        /* Two passes: native/tiled first, LINEAR only if no native
         * exportable modifier is available. */
        for (uint32_t fallback = 0; fallback < 2 && !found; ++fallback) {
            for (uint32_t i = 0; i < list.drmFormatModifierCount; ++i) {
                bool linear = mods[i].drmFormatModifier == OPTICS_GFX_DRM_FORMAT_MOD_LINEAR;
                if (linear != (fallback == 1))
                    continue;
                if ((mods[i].drmFormatModifierTilingFeatures & need) != need ||
                    mods[i].drmFormatModifierPlaneCount != 1)
                    continue;
                if (!offscreen_modifier_exportable(d, format, mods[i].drmFormatModifier))
                    continue;
                chosen = mods[i].drmFormatModifier;
                found = true;
                break;
            }
        }
    }
    optics_gfx_internal_free(d, mods);
    if (found)
        *out = chosen;
    return found;
}

/* Bytes per pixel of the raw staging copy for a surface format. The
 * public readback contract stays tightly packed RGBA8; deep containers
 * are converted after the copy. */
static uint32_t surface_format_staging_bytes(VkFormat f) {
    return f == VK_FORMAT_R16G16B16A16_SFLOAT ? 8u : 4u;
}

static optics_gfx_result readback_staging_size(uint32_t width, uint32_t height, VkFormat format,
                                               size_t *out) {
    if (!width || !height)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    size_t needed;
    if (ckd_mul(&needed, (size_t)width, (size_t)height) ||
        ckd_mul(&needed, needed, surface_format_staging_bytes(format)))
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    *out = needed;
    return OPTICS_GFX_OK;
}

/* One color image per frame slot; image index == frame slot, so the
 * per-slot fence already serialises reuse. `allowed_modifiers == NULL` keeps
 * the general offscreen behaviour; a non-NULL list constrains zero-copy
 * export to modifiers accepted by the external consumer. */
static optics_gfx_result offscreen_create_images(optics_gfx_surface *s, uint32_t w, uint32_t h,
                                                 const uint64_t *allowed_modifiers,
                                                 uint32_t allowed_modifier_count) {
    if (w == 0 || h == 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "offscreen surface needs non-zero width and height");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }

    offscreen_destroy_images(s);

    optics_gfx_surface_image_storage storage = {};
    if (!image_storage_alloc(s->device, s->frames_in_flight, &storage)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY,
                        "offscreen image metadata allocation failed");
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    surface_take_image_storage(s, &storage, 0);
#ifdef OPTICS_GFX_HAVE_DMABUF
    for (uint32_t i = 0; i < s->frames_in_flight; ++i)
        s->image_memory_fd[i] = -1;
#endif

    s->extent = (VkExtent2D){w, h};

    /* Decide whether offscreen images should be exportable as dma-buf. This
     * requires the device's external-memory / DRM-modifier extensions and an
     * exportable modifier that supports colour-attachment + transfer. When
     * the host wants zero-copy presentation via linux-dmabuf, it enables the
     * extensions at optics_gfx_device_create and we pick the exportable path here.
     * Otherwise we fall back to the original OPTIMAL-tiling slab-allocated
     * image (read back via optics_gfx_surface_read_pixels). */
    optics_gfx_device *d = s->device;
    bool want_export = optics_gfx_dmabuf_supported(d) && !s->offscreen_require_readback;
    s->offscreen_exportable = false;
    s->offscreen_modifier = 0;
    s->offscreen_stride = 0;

    /* Negotiate the (space, container) pair. Spaces are walked in
     * caller-preference order (default sRGB); the container follows the
     * transfer function of what is actually written — an output override
     * pins it. A candidate format must suit the transfer, be renderable,
     * and — when dma-buf export is wanted — offer an exportable modifier.
     * The first workable pair wins. */
    static const optics_gfx_color_space default_spaces[] = {OPTICS_GFX_COLOR_SPACE_SRGB};
    const optics_gfx_color_space *spaces =
        s->requested_space_count > 0 ? s->requested_spaces : default_spaces;
    uint32_t space_count = s->requested_space_count > 0 ? s->requested_space_count : 1u;

    VkFormat picked_format = VK_FORMAT_UNDEFINED;
    optics_gfx_color_space picked_space = OPTICS_GFX_COLOR_SPACE_SRGB;
    uint64_t chosen_modifier = 0;
    bool use_modifier = false;
    for (uint32_t si = 0; si < space_count && picked_format == VK_FORMAT_UNDEFINED; ++si) {
        optics_gfx_color_space space = spaces[si];
        optics_gfx_transfer_func tf =
            s->has_output_override ? s->output_override.transfer : space.transfer;
        /* Container candidates: the caller's explicit list filtered by
         * transfer suitability, else the transfer defaults. */
        VkFormat candidates[8];
        uint32_t candidate_count = 0;
        if (s->offscreen_format_count > 0) {
            for (uint32_t i = 0; i < s->offscreen_format_count && candidate_count < 8; ++i) {
                VkFormat f = optics_gfx_format_to_vk(s->offscreen_formats[i]);
                if (f != VK_FORMAT_UNDEFINED && offscreen_format_suitable(tf, f))
                    candidates[candidate_count++] = f;
            }
        } else {
            candidate_count = offscreen_default_formats(tf, candidates);
        }
        if (want_export) {
            for (uint32_t fi = 0; fi < candidate_count; ++fi) {
                uint64_t mod;
                if (offscreen_pick_modifier(s, candidates[fi], allowed_modifiers,
                                            allowed_modifier_count, &mod)) {
                    picked_format = candidates[fi];
                    picked_space = space;
                    chosen_modifier = mod;
                    use_modifier = true;
                    break;
                }
            }
            /* With an explicit consumer modifier list exportability is a
             * hard requirement: try the next space instead of falling
             * back to a non-exportable image. */
            if (allowed_modifiers && allowed_modifier_count > 0)
                continue;
        }
        for (uint32_t fi = 0; fi < candidate_count && picked_format == VK_FORMAT_UNDEFINED; ++fi) {
            if (offscreen_format_optimal_renderable(d, candidates[fi])) {
                picked_format = candidates[fi];
                picked_space = space;
            }
        }
    }

    if (allowed_modifiers && !use_modifier) {
        offscreen_destroy_images(s);
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "no shared renderable/exportable dma-buf modifier");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    if (picked_format == VK_FORMAT_UNDEFINED) {
        offscreen_destroy_images(s);
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "no device-supported offscreen format suits the requested color space");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }

    s->format = picked_format;
    {
        surface_space_mapping map;
        s->color_space =
            color_space_to_vk(picked_space, &map) ? map.vk : VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    }
    s->output_color_space = picked_space;
    s->content_space = s->has_output_override ? s->output_override : picked_space;
    s->hdr_actual = s->content_space.transfer == OPTICS_GFX_TRANSFER_PQ ||
                    s->content_space.transfer == OPTICS_GFX_TRANSFER_HLG ||
                    s->content_space.transfer == OPTICS_GFX_TRANSFER_LINEAR;
    s->offscreen_exportable = use_modifier;
    if (use_modifier)
        s->offscreen_modifier = chosen_modifier;

    /* Image create-info. The modifier path chains an external-memory + DRM-
     * modifier pair; the fallback path uses plain OPTIMAL tiling. */
    VkExternalMemoryImageCreateInfo ext_mem = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
    };
    VkImageDrmFormatModifierListCreateInfoEXT mod_list = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_LIST_CREATE_INFO_EXT,
        .pNext = use_modifier ? &ext_mem : nullptr,
        .drmFormatModifierCount = 1,
        .pDrmFormatModifiers = &chosen_modifier,
    };

    VkImageCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .pNext = use_modifier ? &mod_list : nullptr,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = s->format,
        .extent = {w, h, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = use_modifier ? VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT : VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };

    for (uint32_t i = 0; i < s->frames_in_flight; ++i) {
        if (use_modifier) {
            /* Exportable path: create image, then dedicated-allocate memory
             * bound to it so the VkDeviceMemory can be exported as a dma-buf. */
            VkResult vr = vkCreateImage(d->device, &ici, nullptr, &s->images[i]);
            if (vr != VK_SUCCESS) {
                OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "exportable vkCreateImage",
                                   vr);
                offscreen_destroy_images(s);
                return OPTICS_GFX_ERROR_BACKEND_FAILURE;
            }
            s->image_count = i + 1;

            VkExportMemoryAllocateInfo export_info = {
                .sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,
                .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
            };
            VkMemoryDedicatedAllocateInfo dedicated = {
                .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
                .pNext = &export_info,
                .image = s->images[i],
            };
            VkMemoryRequirements2 mreq = {.sType = VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
            VkImageMemoryRequirementsInfo2 mri = {
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2,
                .image = s->images[i],
            };
            vkGetImageMemoryRequirements2(d->device, &mri, &mreq);
            uint32_t mt = optics_gfx_vk_find_memory_type(d, mreq.memoryRequirements.memoryTypeBits,
                                                         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            if (mt == UINT32_MAX)
                mt = optics_gfx_vk_find_memory_type(d, mreq.memoryRequirements.memoryTypeBits, 0);
            if (mt == UINT32_MAX) {
                offscreen_destroy_images(s);
                OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                                "no memory type for exportable image");
                return OPTICS_GFX_ERROR_UNSUPPORTED;
            }
            VkMemoryAllocateInfo mai = {
                .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                .pNext = &dedicated,
                .allocationSize = mreq.memoryRequirements.size,
                .memoryTypeIndex = mt,
            };
            VkDeviceMemory mem = VK_NULL_HANDLE;
            vr = vkAllocateMemory(d->device, &mai, nullptr, &mem);
            if (vr != VK_SUCCESS) {
                offscreen_destroy_images(s);
                OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "exportable vkAllocateMemory",
                                   vr);
                return OPTICS_GFX_ERROR_BACKEND_FAILURE;
            }
            vr = vkBindImageMemory(d->device, s->images[i], mem, 0);
            if (vr != VK_SUCCESS) {
                vkFreeMemory(d->device, mem, nullptr);
                offscreen_destroy_images(s);
                OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "exportable vkBindImageMemory",
                                   vr);
                return OPTICS_GFX_ERROR_BACKEND_FAILURE;
            }
            s->image_allocs[i].memory = mem;
            s->image_allocs[i].offset = 0;
            s->image_allocs[i].size = mreq.memoryRequirements.size;
            s->image_allocs[i].mapped = nullptr;
            s->image_allocs[i].block = nullptr;
            /* The export bypasses the slab; count it like an import. */
            optics_gfx_vk_allocator_note_external(d, mreq.memoryRequirements.size);

            /* Record the stride from memory-plane 0. For DRM-modifier images
             * the aspect must be VK_IMAGE_ASPECT_MEMORY_PLANE_i_BIT_EXT, not
             * COLOR — the memory-plane layout is what the dma-buf consumer
             * sees. BGRA8 is single-plane, so plane 0 is the only one. */
            VkImageSubresource plane0 = {
                .aspectMask = VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT,
            };
            VkSubresourceLayout layout;
            vkGetImageSubresourceLayout(d->device, s->images[i], &plane0, &layout);
            if (layout.offset != 0 || layout.rowPitch > UINT32_MAX ||
                (s->offscreen_stride != 0 && s->offscreen_stride != layout.rowPitch)) {
                /* The v1 public API can describe only one plane at offset 0
                 * with one common 32-bit stride. Keep the image usable but do
                 * not advertise an export contract it cannot express. */
                s->offscreen_exportable = false;
            } else {
                s->offscreen_stride = (uint32_t)layout.rowPitch;
            }
        } else {
            /* Non-exportable path: slab-allocated OPTIMAL-tiling image. */
            optics_gfx_result r = optics_gfx_vk_alloc_image(
                d, &ici, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &s->images[i], &s->image_allocs[i]);
            if (r != OPTICS_GFX_OK) {
                offscreen_destroy_images(s);
                return r;
            }
            s->image_count = i + 1;
        }

        VkImageViewCreateInfo ivci = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = s->images[i],
            .viewType = VK_IMAGE_VIEW_TYPE_2D,
            .format = s->format,
            .subresourceRange =
                {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .levelCount = 1,
                    .layerCount = 1,
                },
        };
        VkResult vr = vkCreateImageView(d->device, &ivci, nullptr, &s->image_views[i]);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                               "offscreen vkCreateImageView failed", vr);
            offscreen_destroy_images(s);
            return OPTICS_GFX_ERROR_BACKEND_FAILURE;
        }
        if (optics_gfx_bindless_register_image(d, s->image_views[i],
                                               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                               &s->image_bindless[i]) != OPTICS_GFX_OK) {
            offscreen_destroy_images(s);
            return OPTICS_GFX_ERROR_BACKEND_FAILURE;
        }
        if (use_modifier && d->has_external_semaphore_fd) {
            VkExportSemaphoreCreateInfo export_info = {
                .sType = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
                .handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
            };
            VkSemaphoreCreateInfo semaphore_info = {
                .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
                .pNext = &export_info,
            };
            vr = vkCreateSemaphore(d->device, &semaphore_info, nullptr, &s->render_finished[i]);
            if (vr == VK_SUCCESS)
                optics_gfx_vk_semaphore_object_created(d, s->render_finished[i]);
            if (vr != VK_SUCCESS) {
                OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                                   "offscreen export semaphore creation failed", vr);
                offscreen_destroy_images(s);
                return OPTICS_GFX_ERROR_BACKEND_FAILURE;
            }
        }
        s->image_layouts[i] = VK_IMAGE_LAYOUT_UNDEFINED;
        s->image_foreign_owned[i] = false;
        s->image_export_leases[i] = 0;
        s->image_sync_exported[i] = false;
    }
    /* A new image ring has no content to preserve: every acquired image is
     * unsynchronised, and the display is about to receive a fresh surface. */
    optics_gfx_surface_invalidate_damage(s);

    if (s->offscreen_require_readback) {
        size_t needed;
        if (readback_staging_size(w, h, s->format, &needed) != OPTICS_GFX_OK) {
            offscreen_destroy_images(s);
            return OPTICS_GFX_ERROR_OUT_OF_RANGE;
        }
        optics_gfx_result r = optics_gfx_vk_staging_acquire(
            d, needed, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &s->readback_staging);
        if (r != OPTICS_GFX_OK) {
            offscreen_destroy_images(s);
            return r;
        }
    }
    return OPTICS_GFX_OK;
}

void optics_gfx_surface_destroy_swapchain(optics_gfx_surface *s) {
    if (!s || !s->device || !s->device->device)
        return;
    if (s->readback_staging) {
        optics_gfx_vk_staging_release(s->device, s->readback_staging);
        s->readback_staging = nullptr;
    }
    s->last_readback_slot = UINT32_MAX;
    s->last_readback_completed = false;
    s->last_readback_region = (optics_gfx_readback_region){};
    for (uint32_t i = 0; i < s->image_count; ++i) {
        if (s->image_bindless[i] != OPTICS_GFX_BINDLESS_INVALID)
            optics_gfx_bindless_release(s->device, s->image_bindless[i]);
        if (s->image_views[i])
            vkDestroyImageView(s->device->device, s->image_views[i], nullptr);
        if (s->render_finished[i])
            optics_gfx_vk_semaphore_object_destroyed(s->device, s->render_finished[i]);
        s->image_views[i] = VK_NULL_HANDLE;
        s->images[i] = VK_NULL_HANDLE;
        s->image_layouts[i] = VK_IMAGE_LAYOUT_UNDEFINED;
        s->image_foreign_owned[i] = false;
        s->image_export_leases[i] = 0;
        s->render_finished[i] = VK_NULL_HANDLE;
        s->image_bindless[i] = OPTICS_GFX_BINDLESS_INVALID;
    }
    surface_free_image_storage(s);
    /* ADR-0149: the content image is scoped to one swapchain generation. It is
     * destroyed here — including from the create path's commit point — so a
     * resize cannot leave a stale-extent authority behind. */
    content_image_destroy(s);
    optics_gfx_damage_history_reset(&s->damage_history);
    s->presented_epoch = OPTICS_GFX_DAMAGE_EPOCH_NONE;
    if (s->swapchain) {
        optics_gfx_vk_swapchain_object_destroyed(s->device, s->swapchain);
        s->swapchain = VK_NULL_HANDLE;
    }
}

/* ------------------------------------------------------------------ */
/*  Per-frame state                                                   */
/* ------------------------------------------------------------------ */

static void destroy_per_frame(optics_gfx_surface *s, uint32_t slot);

static optics_gfx_result init_per_frame(optics_gfx_surface *s, uint32_t slot) {
    optics_gfx_per_frame *f = &s->frames[slot];
    *f = (optics_gfx_per_frame){};

    VkCommandPoolCreateInfo pci = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex = s->device->graphics_family,
        .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
    };
    VkResult vr = vkCreateCommandPool(s->device->device, &pci, nullptr, &f->pool);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreateCommandPool failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    optics_gfx_vk_cmd_object_created(s->device, f->pool);

    VkCommandBufferAllocateInfo cbai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = f->pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 2,
    };
    VkCommandBuffer command_buffers[2] = {};
    vr = vkAllocateCommandBuffers(s->device->device, &cbai, command_buffers);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkAllocateCommandBuffers failed", vr);
        goto fail;
    }
    f->cmd = command_buffers[0];
    f->foreign_acquire_cmd = command_buffers[1];

    VkSemaphoreCreateInfo sem = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    vr = vkCreateSemaphore(s->device->device, &sem, nullptr, &f->image_acquired);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreateSemaphore failed", vr);
        goto fail;
    }
    optics_gfx_vk_semaphore_object_created(s->device, f->image_acquired);
    VkFenceCreateInfo fci = {
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .flags = VK_FENCE_CREATE_SIGNALED_BIT,
    };
    vr = vkCreateFence(s->device->device, &fci, nullptr, &f->in_flight);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkCreateFence failed", vr);
        goto fail;
    }
    optics_gfx_vk_fence_object_created(s->device, f->in_flight);

    /* Per-frame timestamp query pool (only if the device reports a
     * non-zero timestamp period). */
    if (s->device->graphics_queue_timestamp_valid_bits &&
        s->device->props.limits.timestampPeriod > 0.0f) {
        VkQueryPoolCreateInfo qpci = {
            .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
            .queryType = VK_QUERY_TYPE_TIMESTAMP,
            .queryCount = OPTICS_GFX_MAX_TIMESTAMPS_PER_FRAME * 2, /* begin+end */
        };
        if (vkCreateQueryPool(s->device->device, &qpci, nullptr, &f->query_pool) == VK_SUCCESS)
            optics_gfx_vk_query_object_created(s->device, f->query_pool);
    }

    return OPTICS_GFX_OK;

fail:
    destroy_per_frame(s, slot);
    return OPTICS_GFX_ERROR_BACKEND_FAILURE;
}

static void destroy_per_frame(optics_gfx_surface *s, uint32_t slot) {
    optics_gfx_per_frame *f = &s->frames[slot];
    optics_gfx_frame_foreign_images_destroy(s, f);
    optics_gfx_upload_timer_release(s->device, f->upload_timer);
    if (f->query_pool)
        optics_gfx_vk_query_object_destroyed(s->device, f->query_pool);
    if (f->in_flight)
        optics_gfx_vk_fence_object_destroyed(s->device, f->in_flight);
    if (f->image_acquired)
        optics_gfx_vk_semaphore_object_destroyed(s->device, f->image_acquired);
    if (f->completion_export)
        optics_gfx_vk_semaphore_object_destroyed(s->device, f->completion_export);
    if (f->pool)
        optics_gfx_vk_cmd_object_destroyed(s->device, f->pool);
    *f = (optics_gfx_per_frame){};
}

/* ------------------------------------------------------------------ */
/*  Public surface API                                                */
/* ------------------------------------------------------------------ */

/* Create a VkSurfaceKHR from a platform-native handle extension (ADR-0212)
 * without pulling OS-specific Vulkan headers into core/surface.c. Each WSI
 * create-info struct has a fixed Vulkan spec ABI and is invoked through
 * vkGetInstanceProcAddr. */
static optics_gfx_result create_native_vk_surface(optics_gfx_device *device,
                                                  const optics_gfx_surface_native_desc *native,
                                                  VkSurfaceKHR *out) {
    typedef VkResult(VKAPI_PTR * pfn_create_surface)(VkInstance, const void *,
                                                     const VkAllocationCallbacks *, VkSurfaceKHR *);
    VkSurfaceKHR vk_surface = VK_NULL_HANDLE;
    VkResult vr = VK_ERROR_EXTENSION_NOT_PRESENT;

    switch (native->kind) {
    case OPTICS_GFX_NATIVE_SURFACE_WAYLAND: {
        if (!native->handle_a || !native->handle_b)
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        struct {
            VkStructureType sType;
            const void *pNext;
            VkFlags flags;
            void *display;
            void *surface;
        } ci = {
            .sType =
                (VkStructureType)1000006000, /* VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR */
            .display = native->handle_a,
            .surface = native->handle_b,
        };
        pfn_create_surface fn = (pfn_create_surface)vkGetInstanceProcAddr(
            device->instance, "vkCreateWaylandSurfaceKHR");
        if (!fn) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                            "vkCreateWaylandSurfaceKHR not available on instance");
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        }
        vr = fn(device->instance, &ci, nullptr, &vk_surface);
        break;
    }
    case OPTICS_GFX_NATIVE_SURFACE_WIN32: {
        if (!native->handle_a || !native->handle_b)
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        struct {
            VkStructureType sType;
            const void *pNext;
            VkFlags flags;
            void *hinstance;
            void *hwnd;
        } ci = {
            .sType =
                (VkStructureType)1000009000, /* VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR */
            .hinstance = native->handle_a,
            .hwnd = native->handle_b,
        };
        pfn_create_surface fn =
            (pfn_create_surface)vkGetInstanceProcAddr(device->instance, "vkCreateWin32SurfaceKHR");
        if (!fn) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                            "vkCreateWin32SurfaceKHR not available on instance");
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        }
        vr = fn(device->instance, &ci, nullptr, &vk_surface);
        break;
    }
    case OPTICS_GFX_NATIVE_SURFACE_COCOA: {
        if (!native->handle_a)
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        struct {
            VkStructureType sType;
            const void *pNext;
            VkFlags flags;
            const void *pLayer;
        } ci = {
            .sType =
                (VkStructureType)1000217000, /* VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT */
            .pLayer = native->handle_a,
        };
        pfn_create_surface fn =
            (pfn_create_surface)vkGetInstanceProcAddr(device->instance, "vkCreateMetalSurfaceEXT");
        if (!fn) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                            "vkCreateMetalSurfaceEXT not available on instance");
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        }
        vr = fn(device->instance, &ci, nullptr, &vk_surface);
        break;
    }
    default:
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "unknown native surface kind");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }

    if (vr != VK_SUCCESS || vk_surface == VK_NULL_HANDLE) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "native VkSurfaceKHR creation failed",
                           vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    OPTICS_GFX_OBSERVE_ACQUIRE(nullptr, OPTICS_GFX_SCOPE_PROCESS, OPTICS_GFX_LIFETIME_CONTEXT,
                               "vk_surface", "gfx/core", 0, OPTICS_GFX_SITE_NONE);
    *out = vk_surface;
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_surface_create(optics_gfx_device *device,
                                            const optics_gfx_surface_desc *desc,
                                            optics_gfx_surface **out) {
    if (!device || !desc || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (desc->type != OPTICS_GFX_TYPE_SURFACE_DESC) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "desc->type != OPTICS_GFX_TYPE_SURFACE_DESC");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    *out = nullptr;

    optics_gfx_surface *s = optics_gfx_internal_alloc(device, sizeof(*s));
    if (!s)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    /* content_image_destroy() runs before the first content image exists:
     * optics_gfx_surface_create_swapchain() commits by tearing the previous
     * generation down after registering the new swapchain images. Zeroed
     * storage would make content.bindless == 0 look like a live handle and
     * release the slot the new image 0 just allocated, aliasing the content
     * image and swapchain image 0 (ADR-0149). */
    s->content.bindless = OPTICS_GFX_BINDLESS_INVALID;
    s->transient.bindless_handle = OPTICS_GFX_BINDLESS_INVALID;
    atomic_init(&s->ref_count, 1u);
    s->device = optics_gfx_device_retain(device);
    s->vk_surface = (VkSurfaceKHR)desc->vk_surface_khr;
    s->owns_vk_surface = false;
    s->offscreen = (desc->vk_surface_khr == nullptr); /* ADR-0013 */
    s->present_mode = OPTICS_GFX_PRESENT_MODE_NONE;
    s->readback_supported = s->offscreen;
    s->offscreen_require_readback = false;
    s->vsync = desc->vsync;
    s->hdr_preferred = desc->hdr_preferred;
    s->last_submitted_slot = UINT32_MAX;
    s->last_readback_slot = UINT32_MAX;
    s->last_readback_completed = false;
    s->presented_epoch = OPTICS_GFX_DAMAGE_EPOCH_NONE;
    s->last_readback_region = (optics_gfx_readback_region){};
    s->frames_in_flight = device->frames_in_flight;
    if (s->frames_in_flight > OPTICS_GFX_MAX_FRAMES_IN_FLIGHT)
        s->frames_in_flight = OPTICS_GFX_MAX_FRAMES_IN_FLIGHT;

    /* Color-space preference list (ADR-0069) — honored on both windowed
     * and offscreen surfaces, so it is parsed before the branch. */
    optics_gfx_result r;
    {
        const struct {
            optics_gfx_struct_type type;
            const void *next;
        } *extension = desc->next;
        while (extension) {
            if (extension->type == OPTICS_GFX_TYPE_SURFACE_COLOR_SPACE_DESC) {
                const optics_gfx_surface_color_space_desc *color = (const void *)extension;
                if (!color->spaces || color->space_count == 0) {
                    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                    "surface color-space extension needs spaces");
                    r = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                    goto fail;
                }
                for (uint32_t i = 0; i < color->space_count; ++i) {
                    if (!optics_gfx_color_space_is_valid(color->spaces[i])) {
                        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                        "surface color-space extension holds an invalid space");
                        r = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                        goto fail;
                    }
                }
                size_t bytes;
                if (ckd_mul(&bytes, (size_t)color->space_count, sizeof(*s->requested_spaces))) {
                    r = OPTICS_GFX_ERROR_OUT_OF_RANGE;
                    goto fail;
                }
                s->requested_spaces = optics_gfx_internal_alloc(device, bytes);
                if (!s->requested_spaces) {
                    r = OPTICS_GFX_ERROR_OUT_OF_MEMORY;
                    goto fail;
                }
                memcpy(s->requested_spaces, color->spaces, bytes);
                s->requested_space_count = color->space_count;
            } else if (extension->type == OPTICS_GFX_TYPE_SURFACE_OUTPUT_COLOR_DESC) {
                const optics_gfx_surface_output_color_desc *outc = (const void *)extension;
                optics_gfx_color_space space = outc->content_space;
                if (outc->icc) {
                    if (!optics_gfx_icc_profile_color_space(outc->icc, &space)) {
                        OPTICS_GFX_FAIL(
                            OPTICS_GFX_ERROR_UNSUPPORTED,
                            "output override needs a parametric-extractable ICC profile");
                        r = OPTICS_GFX_ERROR_UNSUPPORTED;
                        goto fail;
                    }
                }
                if (!optics_gfx_color_space_is_valid(space)) {
                    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                    "output override space is invalid");
                    r = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                    goto fail;
                }
                s->output_override = space;
                s->has_output_override = true;
            } else if (extension->type == OPTICS_GFX_TYPE_SURFACE_NATIVE_DESC) {
                const optics_gfx_surface_native_desc *native = (const void *)extension;
                if (s->vk_surface != VK_NULL_HANDLE) {
                    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                    "surface native extension conflicts with vk_surface_khr");
                    r = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                    goto fail;
                }
                r = create_native_vk_surface(device, native, &s->vk_surface);
                if (r != OPTICS_GFX_OK)
                    goto fail;
                s->owns_vk_surface = true;
                s->offscreen = false;
                s->readback_supported = false;
            } else if (extension->type == OPTICS_GFX_TYPE_SURFACE_HDR_DESC) {
                const optics_gfx_surface_hdr_desc *hdr = (const void *)extension;
                if (!(hdr->sdr_white_nits >= 0.0f)) {
                    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                    "sdr_white_nits must be >= 0");
                    r = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                    goto fail;
                }
                s->sdr_white_nits = hdr->sdr_white_nits;
                s->hdr_metadata_present = hdr->has_metadata;
                if (hdr->has_metadata) {
                    s->hdr_metadata = (VkHdrMetadataEXT){
                        .sType = VK_STRUCTURE_TYPE_HDR_METADATA_EXT,
                        .displayPrimaryRed = {hdr->mastering.rx, hdr->mastering.ry},
                        .displayPrimaryGreen = {hdr->mastering.gx, hdr->mastering.gy},
                        .displayPrimaryBlue = {hdr->mastering.bx, hdr->mastering.by},
                        .whitePoint = {hdr->mastering.wx, hdr->mastering.wy},
                        .maxLuminance = hdr->max_luminance,
                        .minLuminance = hdr->min_luminance,
                        .maxContentLightLevel = hdr->max_cll,
                        .maxFrameAverageLightLevel = hdr->max_fall,
                    };
                }
            }
            extension = extension->next;
        }
    }

    if (s->offscreen) {
        const struct {
            optics_gfx_struct_type type;
            const void *next;
        } *extension = desc->next;
        while (extension) {
            if (extension->type == OPTICS_GFX_TYPE_SURFACE_DMABUF_DESC) {
                const optics_gfx_surface_dmabuf_desc *dmabuf = (const void *)extension;
                if (!dmabuf->modifiers || dmabuf->modifier_count == 0) {
                    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                    "surface dma-buf extension needs modifiers");
                    r = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                    goto fail;
                }
                size_t bytes;
                if (ckd_mul(&bytes, (size_t)dmabuf->modifier_count, sizeof(uint64_t))) {
                    r = OPTICS_GFX_ERROR_OUT_OF_RANGE;
                    goto fail;
                }
                s->offscreen_allowed_modifiers = optics_gfx_internal_alloc(device, bytes);
                if (!s->offscreen_allowed_modifiers) {
                    r = OPTICS_GFX_ERROR_OUT_OF_MEMORY;
                    goto fail;
                }
                memcpy(s->offscreen_allowed_modifiers, dmabuf->modifiers, bytes);
                s->offscreen_allowed_modifier_count = dmabuf->modifier_count;
            } else if (extension->type == OPTICS_GFX_TYPE_SURFACE_READBACK_DESC) {
                const optics_gfx_surface_readback_desc *readback = (const void *)extension;
                s->offscreen_require_readback = readback->require_readback;
            } else if (extension->type == OPTICS_GFX_TYPE_SURFACE_OFFSCREEN_FORMAT_DESC) {
                const optics_gfx_surface_offscreen_format_desc *fmt = (const void *)extension;
                if (!fmt->formats || fmt->format_count == 0) {
                    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                    "surface offscreen-format extension needs formats");
                    r = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                    goto fail;
                }
                for (uint32_t i = 0; i < fmt->format_count; ++i) {
                    switch (fmt->formats[i]) {
                    case OPTICS_GFX_FORMAT_RGBA8_UNORM:
                    case OPTICS_GFX_FORMAT_BGRA8_UNORM:
                    case OPTICS_GFX_FORMAT_RGB10A2_UNORM:
                    case OPTICS_GFX_FORMAT_RGBA16_SFLOAT:
                        break;
                    default:
                        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                        "offscreen-format extension holds an unsuitable format");
                        r = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                        goto fail;
                    }
                }
                size_t bytes;
                if (ckd_mul(&bytes, (size_t)fmt->format_count, sizeof(*s->offscreen_formats))) {
                    r = OPTICS_GFX_ERROR_OUT_OF_RANGE;
                    goto fail;
                }
                s->offscreen_formats = optics_gfx_internal_alloc(device, bytes);
                if (!s->offscreen_formats) {
                    r = OPTICS_GFX_ERROR_OUT_OF_MEMORY;
                    goto fail;
                }
                memcpy(s->offscreen_formats, fmt->formats, bytes);
                s->offscreen_format_count = fmt->format_count;
            }
            extension = extension->next;
        }
        if (s->offscreen_require_readback && s->offscreen_allowed_modifier_count > 0) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                            "surface readback and dma-buf extensions conflict");
            r = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
            goto fail;
        }
        r = offscreen_create_images(s, desc->width, desc->height, s->offscreen_allowed_modifiers,
                                    s->offscreen_allowed_modifier_count);
        if (r != OPTICS_GFX_OK)
            goto fail;
    } else {
        /* Reject offscreen-only extensions chained on a windowed/native surface. */
        const struct {
            optics_gfx_struct_type type;
            const void *next;
        } *extension = desc->next;
        while (extension) {
            if (extension->type == OPTICS_GFX_TYPE_SURFACE_DMABUF_DESC ||
                extension->type == OPTICS_GFX_TYPE_SURFACE_READBACK_DESC ||
                extension->type == OPTICS_GFX_TYPE_SURFACE_OFFSCREEN_FORMAT_DESC) {
                OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                                "offscreen surface extension conflicts with windowed surface");
                r = OPTICS_GFX_ERROR_INVALID_ARGUMENT;
                goto fail;
            }
            extension = extension->next;
        }
        /* Confirm the graphics queue can present to this surface. */
        VkBool32 supported = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(device->physical_device, device->graphics_family,
                                             s->vk_surface, &supported);
        if (!supported) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                            "graphics queue family does not support presentation to this surface");
            /* Same fail path as every other error below: the extension
             * loop may already have populated requested_spaces /
             * offscreen_allowed_modifiers / offscreen_formats before we
             * reached the queue check — an inline free here would skip
             * them and leak. */
            r = OPTICS_GFX_ERROR_UNSUPPORTED;
            goto fail;
        }

        r = optics_gfx_surface_create_swapchain(s, desc->width, desc->height);
        if (r != OPTICS_GFX_OK)
            goto fail;
    }

    for (uint32_t i = 0; i < s->frames_in_flight; ++i) {
        r = init_per_frame(s, i);
        if (r != OPTICS_GFX_OK)
            goto fail;
    }

    r = optics_gfx_transient_ring_init(&s->transient, device, 0); /* 0 = default size */
    if (r != OPTICS_GFX_OK)
        goto fail;

    *out = s;
    return OPTICS_GFX_OK;

fail:
    optics_gfx_transient_ring_destroy(&s->transient, device);
    for (uint32_t i = 0; i < s->frames_in_flight; ++i)
        destroy_per_frame(s, i);
    if (s->offscreen)
        offscreen_destroy_images(s);
    else
        optics_gfx_surface_destroy_swapchain(s);
    if (s->owns_vk_surface && s->vk_surface != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(device->instance, s->vk_surface, nullptr);
        OPTICS_GFX_OBSERVE_RELEASE(nullptr, OPTICS_GFX_SCOPE_PROCESS, "vk_surface", "gfx/core", 0);
        s->vk_surface = VK_NULL_HANDLE;
    }
    optics_gfx_internal_free(device, s->requested_spaces);
    optics_gfx_internal_free(device, s->offscreen_allowed_modifiers);
    optics_gfx_internal_free(device, s->offscreen_formats);
    optics_gfx_device_release(s->device);
    optics_gfx_internal_free(device, s);
    return r;
}

optics_gfx_surface *optics_gfx_surface_retain(optics_gfx_surface *s) {
    if (s)
        atomic_fetch_add_explicit(&s->ref_count, 1u, memory_order_relaxed);
    return s;
}

/* Wait until the GPU is provably done with every batch that could
 * still reference this surface, without stalling unrelated device work.
 *
 * Offscreen surfaces have no presentation engine: every batch that can
 * touch the surface's images and transient ring was submitted on the
 * graphics queue guarded by a per-slot in_flight fence, so waiting
 * those fences is sufficient (persistent readback copies share the frame
 * fence; legacy one-shot readbacks complete before they return).
 *
 * Windowed surfaces must also cover the presentation engine, which can
 * keep reading a presented image after the frame's fence signals; only
 * a queue wait proves that. It is still narrower than the device-wide
 * vkDeviceWaitIdle used previously: the transfer queue and unrelated
 * devices keep running. */
static void surface_wait_quiescent(optics_gfx_surface *s) {
    optics_gfx_device *d = s->device;
    if (!s->offscreen) {
        /* Host access to the queue: serialised against concurrent
         * submits, same rule as optics_gfx_vk_wait_idle. */
        optics_gfx_platform_mutex_lock(&d->queue_lock);
        vkQueueWaitIdle(d->graphics_queue);
        optics_gfx_platform_mutex_unlock(&d->queue_lock);
        optics_gfx_vk_note_graphics_completed(
            d, atomic_load_explicit(&d->submit_serial, memory_order_acquire));
        return;
    }
    uint64_t max_serial = 0;
    for (uint32_t i = 0; i < s->frames_in_flight; ++i) {
        optics_gfx_per_frame *pf = &s->frames[i];
        if (pf->in_flight)
            vkWaitForFences(d->device, 1, &pf->in_flight, VK_TRUE, UINT64_MAX);
        if (pf->submitted_serial > max_serial)
            max_serial = pf->submitted_serial;
    }
    if (max_serial)
        optics_gfx_vk_note_graphics_completed(d, max_serial);
}

void optics_gfx_surface_release(optics_gfx_surface *s) {
    if (!s)
        return;
    if (atomic_fetch_sub_explicit(&s->ref_count, 1u, memory_order_acq_rel) != 1u)
        return;

    surface_wait_quiescent(s);
    if (s->frame_slot.state == OPTICS_GFX_FRAME_STATE_RECORDING) {
        optics_gfx_frame_leave_recording(&s->frame_slot);
        s->frame_slot.state = OPTICS_GFX_FRAME_STATE_INVALID;
    }
    optics_gfx_transient_ring_destroy(&s->transient, s->device);
    for (uint32_t i = 0; i < s->frames_in_flight; ++i)
        destroy_per_frame(s, i);
    if (s->offscreen)
        offscreen_destroy_images(s);
    else
        optics_gfx_surface_destroy_swapchain(s);
    optics_gfx_device *dev = s->device;
    if (s->owns_vk_surface && s->vk_surface != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(dev->instance, s->vk_surface, nullptr);
        OPTICS_GFX_OBSERVE_RELEASE(nullptr, OPTICS_GFX_SCOPE_PROCESS, "vk_surface", "gfx/core", 0);
        s->vk_surface = VK_NULL_HANDLE;
    }
    optics_gfx_internal_free(dev, s->requested_spaces);
    optics_gfx_internal_free(dev, s->offscreen_allowed_modifiers);
    optics_gfx_internal_free(dev, s->offscreen_formats);
    optics_gfx_internal_free(dev, s);
    optics_gfx_device_release(dev);
}

optics_gfx_result optics_gfx_surface_resize(optics_gfx_surface *s, uint32_t w, uint32_t h) {
    if (!s)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;

    if (s->image_export_leases) {
        for (uint32_t i = 0; i < s->image_count; ++i) {
            if (s->image_export_leases[i] > 0) {
                OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BUSY,
                                "cannot resize a surface with an exported image lease outstanding");
                return OPTICS_GFX_ERROR_BUSY;
            }
        }
    }
    surface_wait_quiescent(s);
    if (s->frame_slot.state == OPTICS_GFX_FRAME_STATE_RECORDING) {
        optics_gfx_frame_leave_recording(&s->frame_slot);
    }
    s->frame_active = false;
    s->frame_slot.state = OPTICS_GFX_FRAME_STATE_INVALID;
    s->needs_recreate = false;
    if (s->offscreen) {
        s->current_frame = 0;
        s->last_submitted_slot = UINT32_MAX; /* old contents are gone */
        s->last_readback_slot = UINT32_MAX;
        s->last_readback_completed = false;
        s->last_readback_region = (optics_gfx_readback_region){};
        return offscreen_create_images(s, w, h, s->offscreen_allowed_modifiers,
                                       s->offscreen_allowed_modifier_count);
    }
    /* Discard any acquire-signal carried by per-frame semaphores; an
     * acquire that returned OUT_OF_DATE may have left one signalled. */
    if (!reset_frame_semaphores(s)) {
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    s->current_frame = 0;
    return optics_gfx_surface_create_swapchain(s, w, h);
}

void optics_gfx_surface_get_info(const optics_gfx_surface *s, optics_gfx_surface_info *out) {
    if (!out)
        return;
    if (!s) {
        *out = (optics_gfx_surface_info){};
        return;
    }
    out->width = s->extent.width;
    out->height = s->extent.height;
    out->image_count = s->image_count;
    out->hdr = s->hdr_actual;
    out->color_space = s->output_color_space;
    out->content_space = s->content_space;
    out->format = optics_gfx_format_from_vk(s->format);
    out->present_mode = s->present_mode;
}

/* ------------------------------------------------------------------ */
/*  Frame readback                                                    */
/* ------------------------------------------------------------------ */

/* IEEE 754 binary16 -> binary32, for 16F readback conversion. */
static float half_to_float(uint16_t h) {
    const uint32_t sign = (uint32_t)(h & 0x8000u) << 16;
    const uint32_t exp = (h >> 10) & 0x1Fu;
    uint32_t mant = h & 0x3FFu;
    uint32_t bits;
    if (exp == 0) {
        if (mant == 0) {
            bits = sign; /* ±0 */
        } else {
            /* Subnormal: normalize the mantissa, then rebase the
             * exponent (value = 2^(-14-shifts) x 1.frac). */
            int shifts = 0;
            while (!(mant & 0x400u)) {
                mant <<= 1;
                ++shifts;
            }
            bits = sign | ((uint32_t)(113 - shifts) << 23) | ((mant & 0x3FFu) << 13);
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (mant << 13); /* inf/NaN */
    } else {
        bits = sign | ((exp + 112) << 23) | (mant << 13);
    }
    float out;
    memcpy(&out, &bits, sizeof(out));
    return out;
}

/* Convert raw staging texels into the public RGBA8 readback contract.
 * 10-bit and half-float containers quantize with clamping — readback is
 * a capture/test path, not a precision channel. */
static void readback_convert_pixels(VkFormat format, const uint8_t *restrict src,
                                    uint8_t *restrict dst, size_t pixels) {
    switch (format) {
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_SRGB:
        for (size_t i = 0; i < pixels; ++i) {
            dst[i * 4u + 0u] = src[i * 4u + 2u];
            dst[i * 4u + 1u] = src[i * 4u + 1u];
            dst[i * 4u + 2u] = src[i * 4u + 0u];
            dst[i * 4u + 3u] = src[i * 4u + 3u];
        }
        break;
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
        for (size_t i = 0; i < pixels; ++i) {
            uint32_t px;
            memcpy(&px, src + i * 4u, sizeof(px));
            dst[i * 4u + 0u] = (uint8_t)(((px & 0x3FFu) * 255u + 511u) / 1023u);
            dst[i * 4u + 1u] = (uint8_t)((((px >> 10) & 0x3FFu) * 255u + 511u) / 1023u);
            dst[i * 4u + 2u] = (uint8_t)((((px >> 20) & 0x3FFu) * 255u + 511u) / 1023u);
            dst[i * 4u + 3u] = (uint8_t)((px >> 30) * 85u);
        }
        break;
    case VK_FORMAT_R16G16B16A16_SFLOAT:
        for (size_t i = 0; i < pixels; ++i) {
            for (size_t ch = 0; ch < 4; ++ch) {
                uint16_t h;
                memcpy(&h, src + i * 8u + ch * 2u, sizeof(h));
                float v = half_to_float(h);
                if (!(v > 0.0f))
                    v = 0.0f; /* also NaN */
                else if (v > 1.0f)
                    v = 1.0f;
                dst[i * 4u + ch] = (uint8_t)lrintf(v * 255.0f);
            }
        }
        break;
    default: /* RGBA8 and any other 4-byte layout: verbatim */
        memcpy(dst, src, pixels * 4u);
        break;
    }
}

static optics_gfx_result readback_byte_size(uint32_t width, uint32_t height, size_t *out) {
    if (!width || !height)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    size_t needed;
    if (ckd_mul(&needed, (size_t)width, (size_t)height) || ckd_mul(&needed, needed, 4u))
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    *out = needed;
    return OPTICS_GFX_OK;
}

static optics_gfx_result ensure_readback_staging(optics_gfx_surface *s, uint32_t width,
                                                 uint32_t height) {
    if (!s)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (!s->readback_supported) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "surface images do not support transfer-source readback");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    if (!width || !height)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (width > s->extent.width || height > s->extent.height) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_RANGE, "readback extent exceeds surface extent");
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    }
    size_t needed;
    optics_gfx_result r = readback_staging_size(width, height, s->format, &needed);
    if (r != OPTICS_GFX_OK)
        return r;
    if (s->readback_staging && s->readback_staging->capacity >= needed)
        return OPTICS_GFX_OK;

    /* Allocate first so allocation failure preserves the previous immutable
     * snapshot. A larger successful request replaces it only after its frame
     * fence proves the old staging is no longer referenced by the GPU. */
    optics_gfx_staging_buf *replacement = nullptr;
    r = optics_gfx_vk_staging_acquire(s->device, needed, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                      &replacement);
    if (r != OPTICS_GFX_OK)
        return r;
    if (s->readback_staging && s->last_readback_slot != UINT32_MAX && !s->last_readback_completed) {
        VkResult vr =
            vkWaitForFences(s->device->device, 1, &s->frames[s->last_readback_slot].in_flight,
                            VK_TRUE, OPTICS_GFX_DEFAULT_FRAME_TIMEOUT_NS);
        if (vr == VK_TIMEOUT) {
            optics_gfx_vk_staging_release(s->device, replacement);
            return OPTICS_GFX_ERROR_TIMEOUT;
        }
        if (vr != VK_SUCCESS) {
            optics_gfx_result wait_result = vr == VK_ERROR_DEVICE_LOST
                                                ? OPTICS_GFX_ERROR_DEVICE_LOST
                                                : OPTICS_GFX_ERROR_BACKEND_FAILURE;
            OPTICS_GFX_FAIL_VK(wait_result, "readback staging resize fence wait failed", vr);
            optics_gfx_vk_staging_release(s->device, replacement);
            return wait_result;
        }
    }
    optics_gfx_staging_buf *previous = s->readback_staging;
    s->readback_staging = replacement;
    if (previous) {
        optics_gfx_vk_staging_release(s->device, previous);
        s->last_readback_slot = UINT32_MAX;
        s->last_readback_completed = false;
        s->last_readback_region = (optics_gfx_readback_region){};
    }
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_surface_prepare_readback_region(optics_gfx_surface *s, uint32_t width,
                                                             uint32_t height) {
    if (s && s->offscreen_require_readback &&
        (width != s->extent.width || height != s->extent.height)) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "region staging is unsupported on require_readback surfaces");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    return ensure_readback_staging(s, width, height);
}

optics_gfx_result optics_gfx_surface_prepare_readback(optics_gfx_surface *s) {
    if (!s)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    return ensure_readback_staging(s, s->extent.width, s->extent.height);
}

optics_gfx_result optics_gfx_surface_read_pixels_ready(optics_gfx_surface *s, bool *out_ready) {
    if (!s || !out_ready)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_ready = false;
    if (!s->readback_staging) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "surface has no persistent readback staging");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    if (s->last_readback_slot == UINT32_MAX) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "no frame has been captured for readback");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    if (s->last_readback_completed) {
        *out_ready = true;
        return OPTICS_GFX_OK;
    }
    VkResult vr = vkGetFenceStatus(s->device->device, s->frames[s->last_readback_slot].in_flight);
    if (vr == VK_SUCCESS) {
        s->last_readback_completed = true;
        *out_ready = true;
        return OPTICS_GFX_OK;
    }
    if (vr == VK_NOT_READY)
        return OPTICS_GFX_OK;
    optics_gfx_result r = vr == VK_ERROR_DEVICE_LOST ? OPTICS_GFX_ERROR_DEVICE_LOST
                                                     : OPTICS_GFX_ERROR_BACKEND_FAILURE;
    OPTICS_GFX_FAIL_VK(r, "read_pixels_ready fence query failed", vr);
    return r;
}

optics_gfx_result optics_gfx_surface_take_readback(optics_gfx_surface *s,
                                                   optics_gfx_readback **out) {
    if (!s || !out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (s->offscreen_require_readback) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "require_readback staging remains owned by its surface");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    if (s->frame_active && s->frame_slot.readback_requested) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE,
                        "cannot detach readback staging before the requesting frame is submitted");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    if (!s->readback_staging || s->last_readback_slot == UINT32_MAX) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "no captured frame is available to detach");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    if (!s->last_readback_completed) {
        VkResult vr =
            vkGetFenceStatus(s->device->device, s->frames[s->last_readback_slot].in_flight);
        if (vr == VK_NOT_READY) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "captured frame is not ready");
            return OPTICS_GFX_ERROR_INVALID_STATE;
        }
        if (vr != VK_SUCCESS) {
            optics_gfx_result r = vr == VK_ERROR_DEVICE_LOST ? OPTICS_GFX_ERROR_DEVICE_LOST
                                                             : OPTICS_GFX_ERROR_BACKEND_FAILURE;
            OPTICS_GFX_FAIL_VK(r, "captured frame fence query failed", vr);
            return r;
        }
    }

    optics_gfx_readback *readback = optics_gfx_internal_alloc(s->device, sizeof(*readback));
    if (!readback)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    *readback = (optics_gfx_readback){
        .device = optics_gfx_device_retain(s->device),
        .staging = s->readback_staging,
        .format = s->format,
        .region = s->last_readback_region,
    };
    s->readback_staging = nullptr;
    s->last_readback_slot = UINT32_MAX;
    s->last_readback_completed = false;
    s->last_readback_region = (optics_gfx_readback_region){};
    *out = readback;
    return OPTICS_GFX_OK;
}

static optics_gfx_result invalidate_readback_staging(optics_gfx_device *d,
                                                     const optics_gfx_staging_buf *staging) {
    if (staging->alloc.host_coherent)
        return OPTICS_GFX_OK;
    VkMappedMemoryRange range = {
        .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
        .memory = staging->alloc.memory,
        .offset = staging->alloc.offset,
        .size = staging->alloc.block ? staging->alloc.size : VK_WHOLE_SIZE,
    };
    VkResult vr = vkInvalidateMappedMemoryRanges(d->device, 1, &range);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                           "vkInvalidateMappedMemoryRanges failed for readback staging", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    return OPTICS_GFX_OK;
}

optics_gfx_result optics_gfx_readback_read_pixels(const optics_gfx_readback *readback, void *dst,
                                                  size_t bytes) {
    if (!readback || !dst)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    size_t needed;
    if (ckd_mul(&needed, (size_t)readback->region.width, (size_t)readback->region.height) ||
        ckd_mul(&needed, needed, 4u))
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    if (bytes < needed) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT, "dst too small for readback pixels");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    const uint8_t *src = readback->staging->alloc.mapped;
    if (!src) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BACKEND_FAILURE, "readback staging is not mapped");
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    optics_gfx_result inv = invalidate_readback_staging(readback->device, readback->staging);
    if (inv != OPTICS_GFX_OK)
        return inv;
    readback_convert_pixels(readback->format, src, dst,
                            (size_t)readback->region.width * readback->region.height);
    return OPTICS_GFX_OK;
}

void optics_gfx_readback_get_region(const optics_gfx_readback *readback,
                                    optics_gfx_readback_region *out_region) {
    if (!out_region)
        return;
    *out_region = readback ? readback->region : (optics_gfx_readback_region){};
}

void optics_gfx_readback_release(optics_gfx_readback *readback) {
    if (!readback)
        return;
    optics_gfx_device *device = readback->device;
    optics_gfx_vk_staging_release(device, readback->staging);
    optics_gfx_internal_free(device, readback);
    optics_gfx_device_release(device);
}

optics_gfx_result optics_gfx_surface_read_pixels(optics_gfx_surface *s, void *dst, size_t bytes) {
    if (!s || !dst)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    bool persistent_staging = s->readback_staging != nullptr;
    uint32_t slot = persistent_staging ? s->last_readback_slot : s->last_submitted_slot;
    if (slot == UINT32_MAX) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "no frame is available for readback");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    if (!persistent_staging && !s->offscreen) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "windowed readback requires optics_gfx_frame_request_readback");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    uint32_t read_width = persistent_staging ? s->last_readback_region.width : s->extent.width;
    uint32_t read_height = persistent_staging ? s->last_readback_region.height : s->extent.height;
    size_t needed;
    optics_gfx_result size_result = readback_byte_size(read_width, read_height, &needed);
    if (size_result != OPTICS_GFX_OK)
        return size_result;
    if (bytes < needed) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_ARGUMENT,
                        "dst too small for captured readback extent");
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }

    optics_gfx_device *d = s->device;
    optics_gfx_per_frame *pf = &s->frames[slot];
    if (!persistent_staging && s->image_foreign_owned[slot]) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE,
                        "offscreen image is still owned by an external dma-buf consumer");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }

    /* optics_gfx_frame_submit's barrier left the image in TRANSFER_SRC_OPTIMAL;
     * the fence wait makes that write visible to this copy. When persistent
     * staging already retired on an earlier slot reuse, skip waiting on a
     * newer frame's fence. */
    VkResult vr = VK_SUCCESS;
    if (!persistent_staging || !s->last_readback_completed) {
        vr = vkWaitForFences(d->device, 1, &pf->in_flight, VK_TRUE,
                             OPTICS_GFX_DEFAULT_FRAME_TIMEOUT_NS);
        if (vr == VK_TIMEOUT)
            return OPTICS_GFX_ERROR_TIMEOUT;
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "read_pixels fence wait failed",
                               vr);
            return OPTICS_GFX_ERROR_BACKEND_FAILURE;
        }
        if (persistent_staging)
            s->last_readback_completed = true;
    }

    optics_gfx_staging_buf *staging = s->readback_staging;
    optics_gfx_result r = OPTICS_GFX_OK;
    if (!persistent_staging) {
        size_t staging_needed;
        optics_gfx_result staging_r =
            readback_staging_size(read_width, read_height, s->format, &staging_needed);
        if (staging_r != OPTICS_GFX_OK)
            return staging_r;
        r = optics_gfx_vk_staging_acquire(d, staging_needed, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                          &staging);
        if (r != OPTICS_GFX_OK)
            return r;
    }

    if (!staging->alloc.mapped) {
        OPTICS_GFX_FAIL(
            OPTICS_GFX_ERROR_BACKEND_FAILURE,
            "readback staging allocation came back un-mapped (allocator invariant violated)");
        r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
        goto out;
    }

    if (!persistent_staging) {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        vr = optics_gfx_vk_new_transient_cmd(d, d->graphics_family, &pool, &cmd);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "read_pixels cmd alloc failed",
                               vr);
            r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
            goto out;
        }

        VkBufferImageCopy region = {
            .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
            .imageExtent = {s->extent.width, s->extent.height, 1},
        };
        vkCmdCopyImageToBuffer(cmd, s->images[slot], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               staging->buffer, 1, &region);

        VkMemoryBarrier2 mb = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
            .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT,
        };
        VkDependencyInfo di = {
            .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
            .memoryBarrierCount = 1,
            .pMemoryBarriers = &mb,
        };
        vkCmdPipelineBarrier2(cmd, &di);

        vr = vkEndCommandBuffer(cmd);
        if (vr == VK_SUCCESS)
            vr = optics_gfx_vk_submit_one_shot_and_wait(d, cmd);
        optics_gfx_vk_cmd_object_destroyed(d, pool);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "read_pixels copy submit failed",
                               vr);
            r = (vr == VK_TIMEOUT) ? OPTICS_GFX_ERROR_TIMEOUT : OPTICS_GFX_ERROR_BACKEND_FAILURE;
            goto out;
        }
    }

    r = invalidate_readback_staging(d, staging);
    if (r != OPTICS_GFX_OK)
        goto out;
    readback_convert_pixels(s->format, staging->alloc.mapped, dst,
                            (size_t)read_width * read_height);
    r = OPTICS_GFX_OK;

out:
    if (!persistent_staging)
        optics_gfx_vk_staging_release(d, staging);
    return r;
}

/* ------------------------------------------------------------------ */
/*  Offscreen dma-buf export (see ADR-0013 offscreen surface)            */
/* ------------------------------------------------------------------ */

bool optics_gfx_surface_exportable(const optics_gfx_surface *s) {
    return s && s->offscreen && s->offscreen_exportable;
}

uint32_t optics_gfx_surface_last_slot(const optics_gfx_surface *s) {
    return s ? s->last_submitted_slot : UINT32_MAX;
}

uint64_t optics_gfx_surface_dmabuf_modifier(const optics_gfx_surface *s) {
    return s ? s->offscreen_modifier : 0;
}

uint32_t optics_gfx_surface_dmabuf_stride(const optics_gfx_surface *s) {
    return s ? s->offscreen_stride : 0;
}

/* The fd-based export machinery is Linux-only (dma-buf + sync_file). On
 * other platforms the public entry points remain, but report
 * OPTICS_GFX_ERROR_UNSUPPORTED; surfaces are simply never created exportable
 * there (optics_gfx_dmabuf_supported is false, see the dmabuf stub). */
#ifdef OPTICS_GFX_HAVE_DMABUF
static optics_gfx_result export_surface_memory_fd(optics_gfx_surface *s, uint32_t slot,
                                                  int *out_fd) {
    /* The allocation is stable until the ring is destroyed. Only the sync
     * payload changes per submission. Give each caller its own close-on-exec
     * descriptor without re-entering the Vulkan memory export path. */
    if (s->image_memory_fd[slot] >= 0) {
        *out_fd = fcntl(s->image_memory_fd[slot], F_DUPFD_CLOEXEC, 0);
        if (*out_fd < 0) {
            OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BACKEND_FAILURE, "dma-buf duplication failed");
            return OPTICS_GFX_ERROR_BACKEND_FAILURE;
        }
        return OPTICS_GFX_OK;
    }
    optics_gfx_device *d = s->device;
    PFN_vkGetMemoryFdKHR pGetMemoryFd =
        (PFN_vkGetMemoryFdKHR)vkGetDeviceProcAddr(d->device, "vkGetMemoryFdKHR");
    if (!pGetMemoryFd) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "vkGetMemoryFdKHR entry point missing");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    VkMemoryGetFdInfoKHR fd_info = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,
        .memory = s->image_allocs[slot].memory,
        .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
    };
    VkResult vr = pGetMemoryFd(d->device, &fd_info, out_fd);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkGetMemoryFdKHR failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    /* Caching is optional under descriptor pressure. The original export
     * remains valid and caller-owned even when duplication fails. */
    s->image_memory_fd[slot] = fcntl(*out_fd, F_DUPFD_CLOEXEC, 0);
    return OPTICS_GFX_OK;
}

static optics_gfx_result export_surface_sync_fd(optics_gfx_surface *s, uint32_t slot, int *out_fd) {
    optics_gfx_device *d = s->device;
    *out_fd = -1;
    if (!d->has_external_semaphore_fd || s->render_finished[slot] == VK_NULL_HANDLE) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "explicit dma-buf sync is unavailable");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    if (s->image_sync_exported[slot]) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "frame sync fd was already exported");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    PFN_vkGetSemaphoreFdKHR pGetSemaphoreFd =
        (PFN_vkGetSemaphoreFdKHR)vkGetDeviceProcAddr(d->device, "vkGetSemaphoreFdKHR");
    if (!pGetSemaphoreFd) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "vkGetSemaphoreFdKHR entry point missing");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    VkSemaphoreGetFdInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
        .semaphore = s->render_finished[slot],
        .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    VkResult vr = pGetSemaphoreFd(d->device, &info, out_fd);
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "vkGetSemaphoreFdKHR failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }
    s->image_sync_exported[slot] = true;
    return OPTICS_GFX_OK;
}

static optics_gfx_result export_lease_acquire(optics_gfx_surface *s, uint32_t slot,
                                              optics_gfx_surface_dmabuf_lease **out_lease) {
    *out_lease = nullptr;
    optics_gfx_surface_dmabuf_lease *lease = optics_gfx_internal_alloc(s->device, sizeof(*lease));
    if (!lease) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_OUT_OF_MEMORY, "dma-buf image lease allocation failed");
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    lease->surface = optics_gfx_surface_retain(s);
    lease->slot = slot;
    s->image_export_leases[slot] = 1;
    *out_lease = lease;
    return OPTICS_GFX_OK;
}

/* Export the most recently submitted frame's image memory as a dma-buf fd.
 * The caller owns the returned fd and must close() it. Waits for the frame's
 * GPU work to complete first (same fence as optics_gfx_surface_read_pixels), so the
 * written pixels are visible. No GPU->CPU pixel copy occurs — this is a zero-
 * copy handle export. Returns OPTICS_GFX_ERROR_UNSUPPORTED if the surface was not
 * created exportable. */
void optics_gfx_surface_dmabuf_lease_release(optics_gfx_surface_dmabuf_lease *lease) {
    if (!lease)
        return;
    optics_gfx_surface *s = lease->surface;
    optics_gfx_device *d = s->device;
    if (s->image_export_leases && lease->slot < s->image_count &&
        s->image_export_leases[lease->slot] > 0) {
        s->image_export_leases[lease->slot]--;
    }
    optics_gfx_internal_free(d, lease);
    optics_gfx_surface_release(s);
}

optics_gfx_result optics_gfx_surface_export_dmabuf(optics_gfx_surface *s, int *out_fd,
                                                   optics_gfx_surface_dmabuf_lease **out_lease) {
    if (!s || !out_fd || !out_lease)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_fd = -1;
    *out_lease = nullptr;
    if (!s->offscreen || !s->offscreen_exportable) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "optics_gfx_surface_export_dmabuf needs an exportable offscreen surface");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    if (s->last_submitted_slot == UINT32_MAX) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "no frame has been submitted to export");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }

    optics_gfx_device *d = s->device;
    uint32_t slot = s->last_submitted_slot;
    if (s->image_export_leases[slot] > 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BUSY, "frame image already has an export lease");
        return OPTICS_GFX_ERROR_BUSY;
    }
    optics_gfx_per_frame *pf = &s->frames[slot];

    /* Wait for the frame's GPU work to finish before handing the memory to a
     * foreign consumer. Same fence wait as optics_gfx_surface_read_pixels. */
    VkResult vr =
        vkWaitForFences(d->device, 1, &pf->in_flight, VK_TRUE, OPTICS_GFX_DEFAULT_FRAME_TIMEOUT_NS);
    if (vr == VK_TIMEOUT)
        return OPTICS_GFX_ERROR_TIMEOUT;
    if (vr != VK_SUCCESS) {
        OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE, "export_dmabuf fence wait failed", vr);
        return OPTICS_GFX_ERROR_BACKEND_FAILURE;
    }

    if (!s->image_foreign_owned[slot]) {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        vr = optics_gfx_vk_new_transient_cmd(d, d->graphics_family, &pool, &cmd);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                               "export_dmabuf command buffer failed", vr);
            return OPTICS_GFX_ERROR_BACKEND_FAILURE;
        }
        VkImageMemoryBarrier2 release = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            .srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_NONE,
            .dstAccessMask = 0,
            .oldLayout = s->image_layouts[slot],
            .newLayout = VK_IMAGE_LAYOUT_GENERAL,
            .srcQueueFamilyIndex = d->graphics_family,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT,
            .image = s->images[slot],
            .subresourceRange =
                {
                    .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                    .levelCount = 1,
                    .layerCount = 1,
                },
        };
        VkDependencyInfo di = {
            .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
            .imageMemoryBarrierCount = 1,
            .pImageMemoryBarriers = &release,
        };
        vkCmdPipelineBarrier2(cmd, &di);
        vr = vkEndCommandBuffer(cmd);
        if (vr == VK_SUCCESS)
            vr = optics_gfx_vk_submit_one_shot_and_wait(d, cmd);
        optics_gfx_vk_cmd_object_destroyed(d, pool);
        if (vr != VK_SUCCESS) {
            optics_gfx_result r = vr == VK_TIMEOUT             ? OPTICS_GFX_ERROR_TIMEOUT
                                  : vr == VK_ERROR_DEVICE_LOST ? OPTICS_GFX_ERROR_DEVICE_LOST
                                                               : OPTICS_GFX_ERROR_BACKEND_FAILURE;
            OPTICS_GFX_FAIL_VK(r, "export_dmabuf ownership release failed", vr);
            return r;
        }
        s->image_layouts[slot] = VK_IMAGE_LAYOUT_GENERAL;
        s->image_foreign_owned[slot] = true;
    }

    optics_gfx_result result = export_surface_memory_fd(s, slot, out_fd);
    if (result != OPTICS_GFX_OK)
        return result;

    /* A SYNC_FD export transfers the temporary semaphore payload. Legacy
     * callers already waited the fence, so consume and close that payload to
     * leave the binary semaphore reusable on this frame slot. */
    if (d->has_external_semaphore_fd && s->render_finished[slot] != VK_NULL_HANDLE &&
        !s->image_sync_exported[slot]) {
        int sync_fd = -1;
        result = export_surface_sync_fd(s, slot, &sync_fd);
        if (result != OPTICS_GFX_OK) {
            close(*out_fd);
            *out_fd = -1;
            return result;
        }
        close(sync_fd);
    }
    optics_gfx_result lease_result = export_lease_acquire(s, slot, out_lease);
    if (lease_result != OPTICS_GFX_OK) {
        close(*out_fd);
        *out_fd = -1;
        return lease_result;
    }
    return OPTICS_GFX_OK;
}

optics_gfx_result
optics_gfx_surface_export_dmabuf_explicit(optics_gfx_surface *s, int *out_fd, int *out_sync_fd,
                                          optics_gfx_surface_dmabuf_lease **out_lease) {
    if (!s || !out_fd || !out_sync_fd || !out_lease)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_fd = -1;
    *out_sync_fd = -1;
    *out_lease = nullptr;
    if (!s->offscreen || !s->offscreen_exportable) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED,
                        "explicit dma-buf export needs an exportable offscreen surface");
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    if (s->last_submitted_slot == UINT32_MAX) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE, "no frame has been submitted to export");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }
    uint32_t slot = s->last_submitted_slot;
    if (s->image_export_leases[slot] > 0) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_BUSY, "frame image already has an export lease");
        return OPTICS_GFX_ERROR_BUSY;
    }
    if (!s->image_foreign_owned[slot]) {
        OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_INVALID_STATE,
                        "submitted image was not released to FOREIGN");
        return OPTICS_GFX_ERROR_INVALID_STATE;
    }

    optics_gfx_result result = export_surface_sync_fd(s, slot, out_sync_fd);
    if (result != OPTICS_GFX_OK)
        return result;
    result = export_surface_memory_fd(s, slot, out_fd);
    if (result != OPTICS_GFX_OK) {
        close(*out_sync_fd);
        *out_sync_fd = -1;
        return result;
    }
    optics_gfx_result lease_result = export_lease_acquire(s, slot, out_lease);
    if (lease_result != OPTICS_GFX_OK) {
        close(*out_fd);
        close(*out_sync_fd);
        *out_fd = -1;
        *out_sync_fd = -1;
        return lease_result;
    }
    return OPTICS_GFX_OK;
}
optics_gfx_result optics_gfx_surface_export_dmabuf_pooled(optics_gfx_surface *s, int *out_fd) {
    if (!s || !out_fd)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_surface_dmabuf_lease *lease = nullptr;
    optics_gfx_result result = optics_gfx_surface_export_dmabuf(s, out_fd, &lease);
    if (result == OPTICS_GFX_OK)
        optics_gfx_surface_dmabuf_lease_release(lease);
    return result;
}

optics_gfx_result optics_gfx_surface_export_dmabuf_pooled_explicit(optics_gfx_surface *s,
                                                                   int *out_fd, int *out_sync_fd) {
    if (!s || !out_fd || !out_sync_fd)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_surface_dmabuf_lease *lease = nullptr;
    optics_gfx_result result =
        optics_gfx_surface_export_dmabuf_explicit(s, out_fd, out_sync_fd, &lease);
    if (result == OPTICS_GFX_OK)
        optics_gfx_surface_dmabuf_lease_release(lease);
    return result;
}

#else  /* !OPTICS_GFX_HAVE_DMABUF */
void optics_gfx_surface_dmabuf_lease_release(optics_gfx_surface_dmabuf_lease *lease) {
    if (!lease)
        return;
    optics_gfx_surface *s = lease->surface;
    optics_gfx_device *d = s->device;
    if (s->image_export_leases && lease->slot < s->image_count &&
        s->image_export_leases[lease->slot] > 0) {
        s->image_export_leases[lease->slot]--;
    }
    optics_gfx_internal_free(d, lease);
    optics_gfx_surface_release(s);
}

optics_gfx_result optics_gfx_surface_export_dmabuf(optics_gfx_surface *s, int *out_fd,
                                                   optics_gfx_surface_dmabuf_lease **out_lease) {
    if (!s || !out_fd || !out_lease)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_fd = -1;
    *out_lease = nullptr;
    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "dma-buf export is only available on Linux");
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}

optics_gfx_result
optics_gfx_surface_export_dmabuf_explicit(optics_gfx_surface *s, int *out_fd, int *out_sync_fd,
                                          optics_gfx_surface_dmabuf_lease **out_lease) {
    if (!s || !out_fd || !out_sync_fd || !out_lease)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_fd = -1;
    *out_sync_fd = -1;
    *out_lease = nullptr;
    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "dma-buf export is only available on Linux");
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}

optics_gfx_result optics_gfx_surface_export_dmabuf_pooled(optics_gfx_surface *s, int *out_fd) {
    if (!s || !out_fd)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_fd = -1;
    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "dma-buf export is only available on Linux");
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}

optics_gfx_result optics_gfx_surface_export_dmabuf_pooled_explicit(optics_gfx_surface *s,
                                                                   int *out_fd, int *out_sync_fd) {
    if (!s || !out_fd || !out_sync_fd)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_fd = -1;
    *out_sync_fd = -1;
    OPTICS_GFX_FAIL(OPTICS_GFX_ERROR_UNSUPPORTED, "dma-buf export is only available on Linux");
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}
#endif /* OPTICS_GFX_HAVE_DMABUF */

/* Damage history is platform-neutral state; keep it outside the dma-buf
 * branch so macOS/Windows export the symbols too. */
void optics_gfx_surface_invalidate_damage(optics_gfx_surface *s) {
    if (!s)
        return;
    optics_gfx_damage_history_reset(&s->damage_history);
    for (uint32_t i = 0; i < s->image_count; ++i)
        s->image_epoch[i] = OPTICS_GFX_DAMAGE_EPOCH_NONE;
    s->presented_epoch = OPTICS_GFX_DAMAGE_EPOCH_NONE;
    s->frame_slot.epoch = 0;
    s->frame_slot.repaint.count = 0;
    s->frame_slot.repaint_full = false;
}

optics_gfx_result
optics_gfx_surface_scanout_damage(const optics_gfx_surface *s,
                                  const optics_gfx_surface_scanout_damage_opts *opts) {
    if (!s || !opts)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_rect *out_rects = opts->out_rects;
    uint32_t capacity = opts->capacity;
    uint32_t *out_count = opts->out_count;
    bool *out_full = opts->out_full;
    if (!s || !out_count || !out_full || (capacity > 0 && !out_rects))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_count = 0;
    *out_full = true;
    if (s->presented_epoch == OPTICS_GFX_DAMAGE_EPOCH_NONE)
        return OPTICS_GFX_OK;

    bool full = false;
    const uint32_t count = optics_gfx_damage_history_since(&s->damage_history, s->presented_epoch,
                                                           out_rects, capacity, &full);
    if (full)
        return OPTICS_GFX_OK;
    *out_full = false;
    *out_count = count;
    return OPTICS_GFX_OK;
}

/* ------------------------------------------------------------------ */
/*  Raw VK accessors (vulkan.h)                                       */
/* ------------------------------------------------------------------ */

VkSurfaceKHR optics_gfx_surface_vk_handle(const optics_gfx_surface *s) {
    return s ? s->vk_surface : VK_NULL_HANDLE;
}
VkSwapchainKHR optics_gfx_surface_vk_swapchain(const optics_gfx_surface *s) {
    return s ? s->swapchain : VK_NULL_HANDLE;
}
VkFormat optics_gfx_surface_vk_format(const optics_gfx_surface *s) {
    return s ? s->format : VK_FORMAT_UNDEFINED;
}
