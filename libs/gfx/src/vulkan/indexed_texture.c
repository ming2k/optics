/* Portable shaders use a single image and sampler, separate from the
 * Vulkan bindless ABI. Allocate descriptor sets in pages and reuse them
 * only after the frame's last reference to the texture has retired. */
#include "indexed_texture.h"
#include "device.h"

static constexpr uint32_t page_size = 64;

typedef struct indexed_texture {
    struct optics_gfx_vk_texture_page *page;
    struct indexed_texture *next_free;
    VkDescriptorSet set;
    optics_gfx_image *image;
} indexed_texture;

typedef struct optics_gfx_vk_texture_page {
    struct optics_gfx_vk_texture_page *next;
    VkDescriptorSetLayout layout;
    VkDescriptorPool pool;
    optics_gfx_sampler *samplers[2][2];
    uint32_t used;
    indexed_texture *free;
    indexed_texture slots[page_size];
} texture_page;

static void destroy_page(optics_gfx_device *d, texture_page *page) {
    if (page->pool)
        vkDestroyDescriptorPool(d->device, page->pool, nullptr);
    if (page->layout) {
        vkDestroyDescriptorSetLayout(d->device, page->layout, nullptr);
        OPTICS_GFX_OBSERVE_RELEASE(d, OPTICS_GFX_SCOPE_DEVICE, "vk_layout", "gfx/core", 0);
    }
    for (uint32_t f = 0; f < 2; ++f)
        for (uint32_t a = 0; a < 2; ++a)
            optics_gfx_sampler_release(page->samplers[f][a]);
    optics_gfx_internal_free(d, page);
}

static VkResult allocate_sets(optics_gfx_device *d, texture_page *page) {
    /* Identically defined layouts are compatible across pages. Keep the
     * sampler in the set since each page owns a separate sampler. */
    const VkDescriptorSetLayoutBinding bindings[] = {
        {0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    };
    const VkDescriptorSetLayoutCreateInfo layout_desc = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 2,
        .pBindings = bindings,
    };
    VkDescriptorSetLayout layout;
    VkResult vr = vkCreateDescriptorSetLayout(d->device, &layout_desc, nullptr, &layout);
    if (vr != VK_SUCCESS)
        return vr;
    page->layout = layout;
    OPTICS_GFX_OBSERVE_ACQUIRE(d, OPTICS_GFX_SCOPE_DEVICE, OPTICS_GFX_LIFETIME_CONTEXT, "vk_layout",
                               "gfx/core", 0, OPTICS_GFX_SITE_VK_PIPELINE);
    const VkDescriptorPoolSize sizes[] = {
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, page_size},
        {VK_DESCRIPTOR_TYPE_SAMPLER, page_size},
    };
    const VkDescriptorPoolCreateInfo pool_desc = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = page_size,
        .poolSizeCount = 2,
        .pPoolSizes = sizes,
    };
    VkDescriptorPool pool;
    vr = vkCreateDescriptorPool(d->device, &pool_desc, nullptr, &pool);
    if (vr != VK_SUCCESS)
        return vr;
    page->pool = pool;
    VkDescriptorSetLayout layouts[page_size];
    for (uint32_t i = 0; i < page_size; ++i)
        layouts[i] = layout;
    const VkDescriptorSetAllocateInfo allocation = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = pool,
        .descriptorSetCount = page_size,
        .pSetLayouts = layouts,
    };
    VkDescriptorSet sets[page_size];
    vr = vkAllocateDescriptorSets(d->device, &allocation, sets);
    if (vr != VK_SUCCESS)
        return vr;
    for (uint32_t i = 0; i < page_size; ++i) {
        page->slots[i] = (indexed_texture){.page = page, .next_free = page->free, .set = sets[i]};
        page->free = &page->slots[i];
    }
    return VK_SUCCESS;
}

static optics_gfx_result create_page(optics_gfx_device *d, texture_page **out) {
    texture_page *page = optics_gfx_internal_alloc(d, sizeof *page);
    if (!page)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    optics_gfx_result r = OPTICS_GFX_OK;
    for (uint32_t f = 0; r == OPTICS_GFX_OK && f < 2; ++f) {
        const optics_gfx_filter filter = f == OPTICS_GFX_INDEXED_FILTER_LINEAR
                                             ? OPTICS_GFX_FILTER_LINEAR
                                             : OPTICS_GFX_FILTER_NEAREST;
        for (uint32_t a = 0; r == OPTICS_GFX_OK && a < 2; ++a) {
            const optics_gfx_address_mode address = a == OPTICS_GFX_INDEXED_ADDRESS_REPEAT
                                                        ? OPTICS_GFX_ADDRESS_REPEAT
                                                        : OPTICS_GFX_ADDRESS_CLAMP_TO_EDGE;
            const optics_gfx_sampler_desc sampler = {
                .type = OPTICS_GFX_TYPE_SAMPLER_DESC,
                .min_filter = filter,
                .mag_filter = filter,
                .mipmap_mode = OPTICS_GFX_FILTER_NEAREST,
                .address_u = address,
                .address_v = address,
                .address_w = address,
            };
            r = optics_gfx_sampler_create(d, &sampler, &page->samplers[f][a]);
        }
    }
    if (r == OPTICS_GFX_OK) {
        VkResult vr = allocate_sets(d, page);
        if (vr != VK_SUCCESS) {
            OPTICS_GFX_FAIL_VK(OPTICS_GFX_ERROR_BACKEND_FAILURE,
                               "indexed texture descriptor allocation failed", vr);
            r = OPTICS_GFX_ERROR_BACKEND_FAILURE;
        }
    }
    if (r != OPTICS_GFX_OK) {
        destroy_page(d, page);
        return r;
    }
    *out = page;
    return OPTICS_GFX_OK;
}

static optics_gfx_result acquire_slot(optics_gfx_device *d, indexed_texture **out) {
    optics_gfx_platform_mutex_lock(&d->module_state_lock);
    texture_page *page = d->indexed_pages;
    while (page && !page->free)
        page = page->next;
    if (!page) {
        optics_gfx_platform_mutex_unlock(&d->module_state_lock);
        optics_gfx_result r = create_page(d, &page);
        if (r != OPTICS_GFX_OK)
            return r;
        optics_gfx_platform_mutex_lock(&d->module_state_lock);
        page->next = d->indexed_pages;
        d->indexed_pages = page;
    }
    *out = page->free;
    page->free = page->free->next_free;
    ++page->used;
    optics_gfx_platform_mutex_unlock(&d->module_state_lock);
    return OPTICS_GFX_OK;
}

static void release_slot(optics_gfx_device *d, indexed_texture *slot) {
    texture_page *page = slot->page;
    optics_gfx_platform_mutex_lock(&d->module_state_lock);
    slot->next_free = page->free;
    page->free = slot;
    bool empty = --page->used == 0;
    if (empty) {
        texture_page **link = &d->indexed_pages;
        while (*link != page)
            link = &(*link)->next;
        *link = page->next;
    }
    optics_gfx_platform_mutex_unlock(&d->module_state_lock);
    if (empty)
        destroy_page(d, page);
}

optics_gfx_result optics_gfx_backend_texture_init(optics_gfx_indexed_texture *t, uint32_t width,
                                                  uint32_t height, const uint8_t *rgba,
                                                  optics_gfx_indexed_filter filter,
                                                  optics_gfx_indexed_address address) {
    optics_gfx_device *d = t->device;
    if (width > d->props.limits.maxImageDimension2D || height > d->props.limits.maxImageDimension2D)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    indexed_texture *slot;
    optics_gfx_result r = acquire_slot(d, &slot);
    if (r != OPTICS_GFX_OK)
        return r;
    const optics_gfx_image_desc image = {
        .type = OPTICS_GFX_TYPE_IMAGE_DESC,
        .width = width,
        .height = height,
        .format = OPTICS_GFX_FORMAT_RGBA8_SRGB,
        .initial_data = rgba,
        .usage = OPTICS_GFX_IMAGE_USAGE_SAMPLED,
    };
    r = optics_gfx_image_create(d, &image, &slot->image);
    if (r != OPTICS_GFX_OK) {
        release_slot(d, slot);
        return r;
    }
    const VkDescriptorImageInfo view = {
        .imageView = optics_gfx_image_vk_image_view(slot->image),
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    const VkDescriptorImageInfo sampler = {
        .sampler = optics_gfx_sampler_vk_sampler(slot->page->samplers[filter][address]),
    };
    const VkWriteDescriptorSet writes[] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
         .dstSet = slot->set,
         .dstBinding = 0,
         .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
         .pImageInfo = &view},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
         .dstSet = slot->set,
         .dstBinding = 1,
         .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER,
         .pImageInfo = &sampler},
    };
    vkUpdateDescriptorSets(d->device, 2, writes, 0, nullptr);
    t->backend = slot;
    return OPTICS_GFX_OK;
}

void optics_gfx_backend_texture_deinit(optics_gfx_indexed_texture *t) {
    indexed_texture *slot = t->backend;
    optics_gfx_image_release(slot->image);
    release_slot(t->device, slot);
}

VkDescriptorSetLayout optics_gfx_vk_indexed_texture_layout(const optics_gfx_indexed_texture *t) {
    const indexed_texture *slot = t->backend;
    return slot->page->layout;
}

VkDescriptorSet optics_gfx_vk_indexed_texture_set(const optics_gfx_indexed_texture *t) {
    const indexed_texture *slot = t->backend;
    return slot->set;
}
