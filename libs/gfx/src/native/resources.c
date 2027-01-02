#include "state.h"

static uint32_t slot_alloc(uint64_t *bits, uint32_t cap) {
    for (uint32_t slot = 1; slot < cap; ++slot) {
        const uint64_t mask = 1ull << (slot & 63u);
        if (!(bits[slot >> 6] & mask)) {
            bits[slot >> 6] |= mask;
            return slot;
        }
    }
    return 0;
}

static void slot_free(uint64_t *bits, uint32_t cap, uint32_t slot) {
    if (slot >= 1 && slot < cap)
        bits[slot >> 6] &= ~(1ull << (slot & 63u));
}

static uint32_t native_bpp(optics_gfx_format fmt) {
    switch (fmt) {
    case OPTICS_GFX_FORMAT_R8_UNORM:
        return 1;
    case OPTICS_GFX_FORMAT_RGBA8_UNORM:
    case OPTICS_GFX_FORMAT_BGRA8_UNORM:
    case OPTICS_GFX_FORMAT_RGBA8_SRGB:
    case OPTICS_GFX_FORMAT_BGRA8_SRGB:
        return 4;
    case OPTICS_GFX_FORMAT_RGBA16_SFLOAT:
        return 8;
    case OPTICS_GFX_FORMAT_RGBA32_SFLOAT:
        return 16;
    default:
        return 0;
    }
}

bool optics_gfx_device_supports_image_usage(const optics_gfx_device *d, optics_gfx_format fmt,
                                            optics_gfx_image_usage usage) {
    if (!d)
        return false;
    if (usage == OPTICS_GFX_IMAGE_USAGE_SAMPLED) {
        if (fmt >= OPTICS_GFX_FORMAT_R8_UNORM && fmt <= OPTICS_GFX_FORMAT_BGRA8_SRGB)
            return true;
        return native_supports_bindless_compute &&
               (fmt == OPTICS_GFX_FORMAT_RGBA16_SFLOAT || fmt == OPTICS_GFX_FORMAT_RGBA32_SFLOAT);
    }
    if (usage == OPTICS_GFX_IMAGE_USAGE_APPEND_ONLY)
        return fmt >= OPTICS_GFX_FORMAT_R8_UNORM && fmt <= OPTICS_GFX_FORMAT_BGRA8_SRGB;
    if (usage == OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE && native_supports_bindless_compute)
        return fmt == OPTICS_GFX_FORMAT_RGBA8_UNORM || fmt == OPTICS_GFX_FORMAT_RGBA16_SFLOAT;
    return false;
}
optics_gfx_result optics_gfx_image_create(optics_gfx_device *d, const optics_gfx_image_desc *o,
                                          optics_gfx_image **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!d || !o || o->type != OPTICS_GFX_TYPE_IMAGE_DESC || !o->width || !o->height)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_mat3 transform = optics_gfx_mat3_identity();
    if (o->next) {
        const optics_gfx_image_color_space_desc *color = o->next;
        if (color->type != OPTICS_GFX_TYPE_IMAGE_COLOR_SPACE_DESC || color->next || color->icc)
            return OPTICS_GFX_ERROR_UNSUPPORTED;
        if (color->space &&
            (color->space->transfer != OPTICS_GFX_TRANSFER_SRGB ||
             !optics_gfx_color_space_transform_matrix(
                 *color->space, (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_SRGB, &transform)))
            return OPTICS_GFX_ERROR_UNSUPPORTED;
    }
    if (!optics_gfx_device_supports_image_usage(d, o->format, o->usage))
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    if (o->width > 16384 || o->height > 16384)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    const uint32_t bpp = native_bpp(o->format);
    const size_t bytes = (size_t)o->width * o->height * bpp;
    optics_gfx_image *im = optics_gfx_internal_alloc(d, sizeof *im + bytes);
    if (!im)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    memset(im, 0, sizeof *im);
    atomic_init(&im->refs, 1);
    im->storage_bindless = OPTICS_GFX_BINDLESS_INVALID;
    im->compute_writable = o->usage == OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE;
    if (native_supports_bindless_compute) {
        optics_gfx_platform_mutex_lock(&d->lock);
        const uint32_t sampled_slot = slot_alloc(d->sampled_bits, NATIVE_SAMPLED_CAP);
        const uint32_t storage_slot =
            im->compute_writable ? slot_alloc(d->storage_img_bits, NATIVE_STORAGE_IMG_CAP) : 0;
        if (!sampled_slot || (im->compute_writable && !storage_slot)) {
            slot_free(d->sampled_bits, NATIVE_SAMPLED_CAP, sampled_slot);
            slot_free(d->storage_img_bits, NATIVE_STORAGE_IMG_CAP, storage_slot);
            optics_gfx_platform_mutex_unlock(&d->lock);
            optics_gfx_internal_free(d, im);
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        }
        im->bindless = optics_gfx_bindless_handle_pack(OPTICS_GFX_BINDLESS_BINDING_SAMPLED_IMAGE,
                                                       sampled_slot);
        if (im->compute_writable) {
            im->storage_bindless = optics_gfx_bindless_handle_pack(
                OPTICS_GFX_BINDLESS_BINDING_STORAGE_IMAGE, storage_slot);
        }
        im->list_next = d->images_head;
        if (d->images_head)
            d->images_head->list_prev = im;
        d->images_head = im;
        optics_gfx_platform_mutex_unlock(&d->lock);
    } else {
        im->bindless = atomic_fetch_add(&d->next_image, 1);
        if (im->bindless > OPTICS_GFX_BINDLESS_SLOT_MASK) {
            optics_gfx_internal_free(d, im);
            return OPTICS_GFX_ERROR_OUT_OF_RANGE;
        }
    }
    im->to_srgb = transform;
    im->append_only = o->usage == OPTICS_GFX_IMAGE_USAGE_APPEND_ONLY;
    im->width = o->width;
    im->height = o->height;
    im->format = o->format;
    im->bpp = bpp;
    im->device = optics_gfx_device_retain(d);
    if (o->initial_data) {
        memcpy(im->pixels, o->initial_data, bytes);
        im->cpu_dirty = true;
    } else {
        memset(im->pixels, 0, bytes);
        im->cpu_dirty = !im->compute_writable;
    }
    *out = im;
    return OPTICS_GFX_OK;
}
optics_gfx_image *optics_gfx_image_retain(optics_gfx_image *i) {
    if (i)
        atomic_fetch_add(&i->refs, 1);
    return i;
}
void optics_gfx_image_release(optics_gfx_image *i) {
    if (!i || atomic_fetch_sub(&i->refs, 1) != 1)
        return;
    optics_gfx_device *d = i->device;
    if (!i->atlas && native_supports_bindless_compute) {
        optics_gfx_platform_mutex_lock(&d->lock);
        if (i->list_prev)
            i->list_prev->list_next = i->list_next;
        else if (d->images_head == i)
            d->images_head = i->list_next;
        if (i->list_next)
            i->list_next->list_prev = i->list_prev;
        slot_free(d->sampled_bits, NATIVE_SAMPLED_CAP,
                  optics_gfx_bindless_handle_slot(i->bindless));
        if (i->storage_bindless != OPTICS_GFX_BINDLESS_INVALID) {
            slot_free(d->storage_img_bits, NATIVE_STORAGE_IMG_CAP,
                      optics_gfx_bindless_handle_slot(i->storage_bindless));
        }
        native_bindless_texture_destroy(&i->gpu_tex);
        optics_gfx_platform_mutex_unlock(&d->lock);
    }
    optics_gfx_image_release(i->atlas);
    optics_gfx_internal_free(d, i);
    optics_gfx_device_release(d);
}
optics_gfx_bindless_handle optics_gfx_image_bindless_handle(const optics_gfx_image *im) {
    if (!im || !native_supports_bindless_compute)
        return OPTICS_GFX_BINDLESS_INVALID;
    return im->bindless;
}
optics_gfx_bindless_handle optics_gfx_image_bindless_storage_handle(const optics_gfx_image *im) {
    if (!im || !native_supports_bindless_compute)
        return OPTICS_GFX_BINDLESS_INVALID;
    return im->storage_bindless;
}
optics_gfx_result optics_gfx_image_snapshot(optics_gfx_image *i, optics_gfx_image **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!i)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (i->immutable) {
        *out = optics_gfx_image_retain(i);
        return OPTICS_GFX_OK;
    }
    /* Recorded glyph runs bind immutable atlas coordinates. Uploads for
     * newly allocated coordinates may arrive after the run is recorded. */
    if (i->append_only) {
        optics_gfx_image *view = optics_gfx_internal_alloc(i->device, sizeof *view);
        if (!view)
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        atomic_init(&view->refs, 1);
        view->device = optics_gfx_device_retain(i->device);
        view->atlas = optics_gfx_image_retain(i);
        view->bindless = i->bindless;
        view->format = i->format;
        view->width = i->width;
        view->height = i->height;
        view->bpp = i->bpp;
        view->immutable = true;
        *out = view;
        return OPTICS_GFX_OK;
    }
    optics_gfx_image_desc o = OPTICS_GFX_IMAGE_DESC_INIT;
    o.width = i->width;
    o.height = i->height;
    o.format = i->format;

    optics_gfx_result r = optics_gfx_image_create(i->device, &o, out);
    if (r == OPTICS_GFX_OK) {
        (*out)->immutable = true;
        (*out)->to_srgb = i->to_srgb;
        optics_gfx_platform_mutex_lock(&i->device->lock);
        memcpy((*out)->pixels, i->pixels, optics_gfx_image_size_bytes(i));
        (*out)->cpu_dirty = true;
        optics_gfx_platform_mutex_unlock(&i->device->lock);
    }
    return r;
}
size_t optics_gfx_image_size_bytes(const optics_gfx_image *i) {
    return i ? (size_t)i->width * i->height * i->bpp : 0;
}
uint32_t optics_gfx_image_width(const optics_gfx_image *i) {
    return i ? i->width : 0;
}
uint32_t optics_gfx_image_height(const optics_gfx_image *i) {
    return i ? i->height : 0;
}
optics_gfx_format optics_gfx_image_format(const optics_gfx_image *i) {
    return i ? i->format : OPTICS_GFX_FORMAT_UNDEFINED;
}
optics_gfx_device *optics_gfx_image_device(const optics_gfx_image *i) {
    return i ? i->device : nullptr;
}
optics_gfx_result optics_gfx_image_update_region(optics_gfx_image *i,
                                                 const optics_gfx_image_update_region_opts *o) {
    if (!i || !o || !o->data || !o->width || !o->height)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (i->immutable)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    if (o->width > i->width || o->height > i->height || o->x > i->width - o->width ||
        o->y > i->height - o->height)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    size_t n = o->width * i->bpp, stride = o->row_bytes ? o->row_bytes : n;
    if (stride < n || o->bytes < n || o->height - 1 > (o->bytes - n) / stride)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_platform_mutex_lock(&i->device->lock);
    for (uint32_t y = 0; y < o->height; y++) {
        uint8_t *row = i->pixels + ((o->y + y) * i->width + o->x) * i->bpp;
        memcpy(row, (const uint8_t *)o->data + y * stride, n);
        if (o->premultiply && i->bpp == 4)
            for (size_t x = 0; x < n; x += 4)
                for (unsigned ch = 0; ch < 3; ch++)
                    row[x + ch] = (row[x + ch] * row[x + 3] + 127) / 255;
    }
    i->cpu_dirty = true;
    i->gpu_dirty = false;
    optics_gfx_platform_mutex_unlock(&i->device->lock);
    return OPTICS_GFX_OK;
}
static optics_gfx_bindless_handle sampler_handle(bool linear, optics_gfx_address_mode u,
                                                 optics_gfx_address_mode v) {
    return optics_gfx_bindless_handle_pack(OPTICS_GFX_BINDLESS_BINDING_SAMPLER,
                                           linear | (u << 1) | (v << 3));
}
optics_gfx_bindless_handle optics_gfx_device_default_sampler_handle(optics_gfx_device *d) {
    return d ? sampler_handle(true, OPTICS_GFX_ADDRESS_CLAMP_TO_EDGE,
                              OPTICS_GFX_ADDRESS_CLAMP_TO_EDGE)
             : OPTICS_GFX_BINDLESS_INVALID;
}
optics_gfx_result optics_gfx_sampler_create(optics_gfx_device *d, const optics_gfx_sampler_desc *o,
                                            optics_gfx_sampler **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!d || !o || o->type != OPTICS_GFX_TYPE_SAMPLER_DESC || o->next || o->address_u > 3 ||
        o->address_v > 3 || o->mag_filter > 1 || o->min_filter > 1)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_sampler *s = optics_gfx_internal_alloc(d, sizeof *s);
    if (!s)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    atomic_init(&s->refs, 1);
    s->device = optics_gfx_device_retain(d);
    s->handle =
        sampler_handle(o->mag_filter == OPTICS_GFX_FILTER_LINEAR, o->address_u, o->address_v);
    *out = s;
    return OPTICS_GFX_OK;
}
optics_gfx_device *optics_gfx_sampler_owner(const optics_gfx_sampler *s) {
    return s ? s->device : nullptr;
}
optics_gfx_bindless_handle optics_gfx_sampler_bindless_handle(const optics_gfx_sampler *s) {
    return s ? s->handle : OPTICS_GFX_BINDLESS_INVALID;
}
optics_gfx_sampler *optics_gfx_sampler_retain(optics_gfx_sampler *s) {
    if (s)
        atomic_fetch_add(&s->refs, 1);
    return s;
}
void optics_gfx_sampler_release(optics_gfx_sampler *s) {
    if (!s || atomic_fetch_sub(&s->refs, 1) != 1)
        return;
    optics_gfx_device *d = s->device;
    optics_gfx_internal_free(d, s);
    optics_gfx_device_release(d);
}
void optics_gfx_target_release(optics_gfx_target *t) {
    if (!t || atomic_fetch_sub(&t->ref_count, 1) != 1)
        return;
    if (t->owns_cpu_buffer)
        free(t->cpu_buffer);
    free(t);
}

optics_gfx_result optics_gfx_buffer_create(optics_gfx_device *d, const optics_gfx_buffer_desc *o,
                                           optics_gfx_buffer **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!d || !o || o->type != OPTICS_GFX_TYPE_BUFFER_DESC || !o->size || !o->usage ||
        (o->usage & ~63u) || o->location > OPTICS_GFX_BUFFER_HOST_CACHED)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (!native_supports_buffers || o->next)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    optics_gfx_buffer *b = optics_gfx_internal_alloc(d, sizeof *b);
    if (!b)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    memset(b, 0, sizeof *b);
    optics_gfx_result r = native_allocate(d->gpu, o, &b->memory);
    if (r != OPTICS_GFX_OK) {
        optics_gfx_internal_free(d, b);
        return r;
    }
    atomic_init(&b->refs, 1);
    b->device = optics_gfx_device_retain(d);
    b->size = o->size;
    b->usage = o->usage;
    b->location = o->location;
    b->bindless_storage = OPTICS_GFX_BINDLESS_INVALID;
    *out = b;
    return OPTICS_GFX_OK;
}
optics_gfx_buffer *optics_gfx_buffer_retain(optics_gfx_buffer *b) {
    if (b)
        atomic_fetch_add(&b->refs, 1);
    return b;
}
void optics_gfx_buffer_release(optics_gfx_buffer *b) {
    if (!b || atomic_fetch_sub(&b->refs, 1) != 1)
        return;
    optics_gfx_device *d = b->device;
    if (native_supports_bindless_compute &&
        (b->gpu_mirror || b->bindless_storage != OPTICS_GFX_BINDLESS_INVALID)) {
        optics_gfx_platform_mutex_lock(&d->lock);
        if (b->upload_prev)
            b->upload_prev->upload_next = b->upload_next;
        else if (d->upload_bufs_head == b)
            d->upload_bufs_head = b->upload_next;
        if (b->upload_next)
            b->upload_next->upload_prev = b->upload_prev;
        if (b->bindless_storage != OPTICS_GFX_BINDLESS_INVALID) {
            slot_free(d->storage_buf_bits, NATIVE_STORAGE_BUF_CAP,
                      optics_gfx_bindless_handle_slot(b->bindless_storage));
            b->bindless_storage = OPTICS_GFX_BINDLESS_INVALID;
        }
        native_bindless_buffer_free_mirror(b->gpu_mirror);
        b->gpu_mirror = nullptr;
        optics_gfx_platform_mutex_unlock(&d->lock);
    }
    native_free(&b->memory);
    optics_gfx_internal_free(d, b);
    optics_gfx_device_release(d);
}
void *optics_gfx_buffer_mapped(const optics_gfx_buffer *b) {
    return b ? b->memory.mapped : nullptr;
}
size_t optics_gfx_buffer_size(const optics_gfx_buffer *b) {
    return b ? b->size : 0;
}
uint64_t optics_gfx_buffer_device_address(const optics_gfx_buffer *b) {
    return b ? b->memory.address : 0;
}
optics_gfx_result optics_gfx_buffer_copy_sync(optics_gfx_buffer *dst, const optics_gfx_buffer *src,
                                              size_t bytes) {
    if (!dst || !src || dst->device != src->device)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (bytes == 0)
        return OPTICS_GFX_OK;
    if (bytes > dst->size || bytes > src->size)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    if (!native_supports_bindless_compute)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    optics_gfx_device *d = dst->device;
    optics_gfx_platform_mutex_lock(&d->lock);
    void *src_res = src->gpu_mirror ? src->gpu_mirror : src->memory.resource;
    const optics_gfx_result r =
        native_bindless_buffer_copy_sync(d->gpu, dst->memory.resource, src_res, bytes);
    optics_gfx_platform_mutex_unlock(&d->lock);
    return r;
}

struct optics_gfx_upload_buffer {
    optics_gfx_device *device;
    size_t bytes;
    uint8_t data[];
};
optics_gfx_result optics_gfx_upload_buffer_acquire(optics_gfx_device *d,
                                                   const optics_gfx_upload_buffer_opts *o,
                                                   optics_gfx_upload_buffer **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!d || !o || !o->bytes || o->bytes > SIZE_MAX - sizeof **out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_upload_buffer *b = optics_gfx_internal_alloc(d, sizeof *b + o->bytes);
    if (!b)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    b->device = optics_gfx_device_retain(d);
    b->bytes = o->bytes;
    *out = b;
    return OPTICS_GFX_OK;
}
void optics_gfx_upload_buffer_release(optics_gfx_upload_buffer *b) {
    if (!b)
        return;
    optics_gfx_device *d = b->device;
    optics_gfx_internal_free(d, b);
    optics_gfx_device_release(d);
}
const void *optics_gfx_upload_buffer_data(const optics_gfx_upload_buffer *b) {
    return b ? b->data : nullptr;
}
void *optics_gfx_upload_buffer_try_write(optics_gfx_upload_buffer *b) {
    return b ? b->data : nullptr;
}
optics_gfx_result optics_gfx_image_upload(optics_gfx_image *i, optics_gfx_upload_buffer *b,
                                          const optics_gfx_image_upload_region *r) {
    if (!i || !b || b->device != i->device || b->bytes < optics_gfx_image_size_bytes(i))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_image_upload_region area =
        r ? *r : (optics_gfx_image_upload_region){0, 0, i->width, i->height};
    if (area.x >= i->width || area.y >= i->height)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    size_t offset = ((size_t)area.y * i->width + area.x) * i->bpp;
    return optics_gfx_image_update_region(
        i, &(optics_gfx_image_update_region_opts){.x = area.x,
                                                  .y = area.y,
                                                  .width = area.width,
                                                  .height = area.height,
                                                  .data = b->data + offset,
                                                  .bytes = b->bytes - offset,
                                                  .row_bytes = i->width * i->bpp});
}
/* Native uploads update command source bytes immediately. The frame submits
 * all referenced images together in a single stream. */
optics_gfx_result optics_gfx_uploads_begin(optics_gfx_device *d) {
    return d ? OPTICS_GFX_OK : OPTICS_GFX_ERROR_INVALID_ARGUMENT;
}
optics_gfx_result optics_gfx_uploads_flush(optics_gfx_device *d) {
    return d ? OPTICS_GFX_OK : OPTICS_GFX_ERROR_INVALID_ARGUMENT;
}

optics_gfx_result optics_gfx_frame_alloc_transient(optics_gfx_frame *f,
                                                   const optics_gfx_frame_alloc_transient_opts *o) {
    if (!f || !o || !o->out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *o->out = (optics_gfx_transient){};
    if (f->state != OPTICS_GFX_FRAME_STATE_RECORDING)
        return OPTICS_GFX_ERROR_INVALID_STATE;
    size_t a = o->alignment;
    if (!o->bytes || !a || a > 256 || (a & (a - 1)))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    optics_gfx_surface *s = f->surface;
    size_t offset = (s->cursor + a - 1) & ~(a - 1);
    constexpr size_t capacity = 4u * 1024 * 1024;
    if (o->bytes > capacity - offset)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    if (!s->transient) {
        optics_gfx_buffer_desc desc = OPTICS_GFX_BUFFER_DESC_INIT;
        desc.size = capacity;
        desc.usage = OPTICS_GFX_BUFFER_USAGE_STORAGE;
        desc.location = OPTICS_GFX_BUFFER_HOST_VISIBLE;
        desc.device_address = true;
        optics_gfx_result r = optics_gfx_buffer_create(s->device, &desc, &s->transient);
        if (r != OPTICS_GFX_OK)
            return r;
    }
    native_buffer *b = &s->transient->memory;
    *o->out = (optics_gfx_transient){.cpu = (uint8_t *)b->mapped + offset,
                                     .gpu_address = b->address + offset,
                                     .size = o->bytes,
                                     .alignment = a,
                                     .bindless_handle = OPTICS_GFX_BINDLESS_INVALID,
                                     .offset = (uint32_t)offset};
    s->cursor = offset + o->bytes;
    return OPTICS_GFX_OK;
}

/* Raw graphics passes and external descriptor slots are Vulkan extensions.
 * Never manufacture a resource that cannot be used by this compositor. */
optics_gfx_result optics_gfx_target_create(optics_gfx_device *d, const optics_gfx_target_desc *o,
                                           optics_gfx_target **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!d || !o || o->type != OPTICS_GFX_TYPE_TARGET_DESC || !o->width || !o->height)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    return OPTICS_GFX_ERROR_UNSUPPORTED;
}
void optics_gfx_frame_prepare_target(optics_gfx_frame *f, const optics_gfx_target *t) {
    if (f && f->state == OPTICS_GFX_FRAME_STATE_RECORDING)
        f->error = OPTICS_GFX_ERROR_UNSUPPORTED;
}
optics_gfx_result optics_gfx_frame_prepare_image_target(optics_gfx_frame *f, optics_gfx_image *i) {
    return f && i ? OPTICS_GFX_ERROR_UNSUPPORTED : OPTICS_GFX_ERROR_INVALID_ARGUMENT;
}
optics_gfx_result optics_gfx_frame_finish_image_target(optics_gfx_frame *f, optics_gfx_image *i) {
    return f && i ? OPTICS_GFX_ERROR_UNSUPPORTED : OPTICS_GFX_ERROR_INVALID_ARGUMENT;
}
void optics_gfx_bindless_release(optics_gfx_device *d, optics_gfx_bindless_handle h) {
    if (!d || h == OPTICS_GFX_BINDLESS_INVALID || !native_supports_bindless_compute)
        return;
    if (optics_gfx_bindless_handle_binding(h) != OPTICS_GFX_BINDLESS_BINDING_STORAGE_BUFFER)
        return;
    const uint32_t slot = optics_gfx_bindless_handle_slot(h);
    optics_gfx_platform_mutex_lock(&d->lock);
    for (optics_gfx_buffer *b = d->upload_bufs_head; b; b = b->upload_next) {
        if (b->bindless_storage == h)
            b->bindless_storage = OPTICS_GFX_BINDLESS_INVALID;
    }
    slot_free(d->storage_buf_bits, NATIVE_STORAGE_BUF_CAP, slot);
    optics_gfx_platform_mutex_unlock(&d->lock);
}

void optics_gfx_bindless_retire(optics_gfx_device *d, optics_gfx_bindless_handle h) {
    optics_gfx_bindless_release(d, h);
}

optics_gfx_result
optics_gfx_bindless_register_storage_buffer(optics_gfx_device *d,
                                            const optics_gfx_bindless_storage_buffer_desc *desc,
                                            optics_gfx_bindless_handle *out_handle) {
    if (!out_handle)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_handle = OPTICS_GFX_BINDLESS_INVALID;
    if (!d || !desc || desc->type != OPTICS_GFX_TYPE_BINDLESS_STORAGE_BUFFER_DESC || desc->next ||
        !desc->buffer || desc->buffer->device != d ||
        !(desc->buffer->usage & OPTICS_GFX_BUFFER_USAGE_STORAGE))
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (!native_supports_bindless_compute)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    optics_gfx_buffer *b = desc->buffer;
    if (desc->offset >= b->size || (desc->offset & 3u) != 0)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    const uint64_t avail = b->size - desc->offset;
    const uint64_t range = desc->range == UINT64_MAX ? avail : desc->range;
    if (!range || range > avail || (range & 3u) != 0)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;
    optics_gfx_platform_mutex_lock(&d->lock);
    const uint32_t slot = slot_alloc(d->storage_buf_bits, NATIVE_STORAGE_BUF_CAP);
    if (!slot) {
        optics_gfx_platform_mutex_unlock(&d->lock);
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    void *mirror = nullptr;
    const optics_gfx_result r = native_bindless_buffer_register(
        d->gpu, b->memory.resource, b->size, b->location, desc->offset, range, slot, &mirror);
    if (r != OPTICS_GFX_OK) {
        slot_free(d->storage_buf_bits, NATIVE_STORAGE_BUF_CAP, slot);
        optics_gfx_platform_mutex_unlock(&d->lock);
        return r;
    }
    const optics_gfx_bindless_handle h =
        optics_gfx_bindless_handle_pack(OPTICS_GFX_BINDLESS_BINDING_STORAGE_BUFFER, slot);
    if (mirror && !b->gpu_mirror) {
        b->gpu_mirror = mirror;
        b->upload_next = d->upload_bufs_head;
        if (d->upload_bufs_head)
            d->upload_bufs_head->upload_prev = b;
        d->upload_bufs_head = b;
    } else if (mirror) {
        native_bindless_buffer_free_mirror(mirror);
    }
    if (b->bindless_storage == OPTICS_GFX_BINDLESS_INVALID)
        b->bindless_storage = h;
    optics_gfx_platform_mutex_unlock(&d->lock);
    *out_handle = h;
    return OPTICS_GFX_OK;
}

struct optics_gfx_compute_pipeline {
    atomic_uint refs;
    optics_gfx_device *device;
    native_bindless_pipeline *gpu;
    uint32_t push_constant_bytes;
};

bool optics_gfx_compute_pipeline_supported(const optics_gfx_device *d,
                                           optics_gfx_compute_bytecode_format format) {
    return d && d->gpu && native_supports_bindless_compute &&
           native_bindless_supported(d->gpu, format);
}

optics_gfx_result optics_gfx_bindless_compute_create(optics_gfx_device *d,
                                                     const optics_gfx_bindless_compute_desc *desc,
                                                     optics_gfx_compute_pipeline **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!d || !desc || desc->type != OPTICS_GFX_TYPE_BINDLESS_COMPUTE_DESC || !desc->code ||
        !desc->code_bytes || (desc->push_constant_bytes & 3u) != 0 ||
        desc->push_constant_bytes > OPTICS_GFX_PUSH_CONSTANT_BYTES)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (desc->next || !optics_gfx_compute_pipeline_supported(d, desc->format))
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    optics_gfx_compute_pipeline *p = optics_gfx_internal_alloc(d, sizeof *p);
    if (!p)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    optics_gfx_platform_mutex_lock(&d->lock);
    const optics_gfx_result r =
        native_bindless_pipeline_create(d->gpu, desc->code, desc->code_bytes, &p->gpu);
    optics_gfx_platform_mutex_unlock(&d->lock);
    if (r != OPTICS_GFX_OK) {
        optics_gfx_internal_free(d, p);
        return r;
    }
    atomic_init(&p->refs, 1);
    p->device = optics_gfx_device_retain(d);
    p->push_constant_bytes = desc->push_constant_bytes;
    *out = p;
    return OPTICS_GFX_OK;
}

optics_gfx_compute_pipeline *optics_gfx_bindless_compute_retain(optics_gfx_compute_pipeline *p) {
    if (p)
        atomic_fetch_add(&p->refs, 1);
    return p;
}

void optics_gfx_bindless_compute_release(optics_gfx_compute_pipeline *p) {
    if (!p || atomic_fetch_sub(&p->refs, 1) != 1)
        return;
    optics_gfx_device *d = p->device;
    optics_gfx_platform_mutex_lock(&d->lock);
    native_bindless_pipeline_destroy(p->gpu);
    optics_gfx_platform_mutex_unlock(&d->lock);
    optics_gfx_internal_free(d, p);
    optics_gfx_device_release(d);
}

optics_gfx_result
optics_gfx_bindless_compute_submit(const optics_gfx_bindless_dispatch_opts *dispatches,
                                   size_t count) {
    if (!count || !dispatches || !dispatches[0].pipeline)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    if (!native_supports_bindless_compute)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    optics_gfx_device *d = dispatches[0].pipeline->device;
    for (size_t i = 0; i < count; ++i) {
        const optics_gfx_bindless_dispatch_opts *o = &dispatches[i];
        if (!o->pipeline || o->pipeline->device != d || !o->group_x || !o->group_y || !o->group_z ||
            o->group_x > UINT16_MAX || o->group_y > UINT16_MAX || o->group_z > UINT16_MAX ||
            (o->push_bytes & 3u) != 0 || o->push_bytes > o->pipeline->push_constant_bytes ||
            (o->push_bytes && !o->push_constants))
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }
    optics_gfx_platform_mutex_lock(&d->lock);
    size_t img_count = 0;
    for (optics_gfx_image *im = d->images_head; im; im = im->list_next) {
        if (im->cpu_dirty || (im->compute_writable && !im->gpu_tex.resource))
            ++img_count;
    }
    size_t up_count = 0;
    for (optics_gfx_buffer *b = d->upload_bufs_head; b; b = b->upload_next) {
        if (b->gpu_mirror)
            ++up_count;
    }
    native_bindless_image_desc *imgs =
        img_count ? optics_gfx_internal_alloc(d, img_count * sizeof(*imgs)) : nullptr;
    native_bindless_upload_buf *ups =
        up_count ? optics_gfx_internal_alloc(d, up_count * sizeof(*ups)) : nullptr;
    native_bindless_dispatch *ds = optics_gfx_internal_alloc(d, count * sizeof(*ds));
    if ((img_count && !imgs) || (up_count && !ups) || !ds) {
        optics_gfx_internal_free(d, imgs);
        optics_gfx_internal_free(d, ups);
        optics_gfx_internal_free(d, ds);
        optics_gfx_platform_mutex_unlock(&d->lock);
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    }
    size_t ii = 0;
    for (optics_gfx_image *im = d->images_head; im; im = im->list_next) {
        if (im->cpu_dirty || (im->compute_writable && !im->gpu_tex.resource)) {
            imgs[ii++] = (native_bindless_image_desc){
                .tex = &im->gpu_tex,
                .width = im->width,
                .height = im->height,
                .bpp = im->bpp,
                .format = im->format,
                .sampled_slot = optics_gfx_bindless_handle_slot(im->bindless),
                .storage_slot = im->storage_bindless != OPTICS_GFX_BINDLESS_INVALID
                                    ? optics_gfx_bindless_handle_slot(im->storage_bindless)
                                    : 0,
                .compute_writable = im->compute_writable,
                .cpu_dirty = im->cpu_dirty,
                .pixels = im->pixels,
            };
        }
    }
    size_t ui = 0;
    for (optics_gfx_buffer *b = d->upload_bufs_head; b; b = b->upload_next) {
        if (b->gpu_mirror) {
            ups[ui++] = (native_bindless_upload_buf){
                .upload_resource = b->memory.resource,
                .gpu_mirror = b->gpu_mirror,
                .size = b->size,
            };
        }
    }
    for (size_t i = 0; i < count; ++i) {
        ds[i] = (native_bindless_dispatch){
            .pipeline = dispatches[i].pipeline->gpu,
            .push_constants = dispatches[i].push_constants,
            .push_bytes = dispatches[i].push_bytes,
            .group_x = dispatches[i].group_x,
            .group_y = dispatches[i].group_y,
            .group_z = dispatches[i].group_z,
        };
    }
    const optics_gfx_result r =
        native_bindless_submit(d->gpu, imgs, img_count, ups, up_count, ds, count);
    if (r == OPTICS_GFX_OK) {
        for (optics_gfx_image *im = d->images_head; im; im = im->list_next) {
            im->cpu_dirty = false;
            if (im->compute_writable)
                im->gpu_dirty = true;
        }
    }
    optics_gfx_internal_free(d, imgs);
    optics_gfx_internal_free(d, ups);
    optics_gfx_internal_free(d, ds);
    optics_gfx_platform_mutex_unlock(&d->lock);
    return r;
}
