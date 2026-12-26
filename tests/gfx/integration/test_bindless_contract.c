/*
 * Bindless contract conformance (ADR-0182).
 *
 * The bindless heap's *shader-visible* half used to be private: the four
 * binding numbers, the packed-handle layout, and the storage-image format
 * lived in `libs/gfx/src/core/internal.h` and in each shader's own
 * `[[vk::binding(n, 0)]]` attributes. A caller writing a custom effect had to
 * read gfx's source to learn what to write in its own shader.
 *
 * It is public ABI now, and this test dispatches a shader compiled against ONLY
 * the installed `<optics/gfx/shader_abi.h>` against the published host half:
 *
 *   1. the handle accessors agree with the documented pack/unpack rule;
 *   2. `OPTICS_GFX_PUSH_CONSTANT_BYTES` is a figure a pipeline may declare,
 *      and one byte more is refused;
 *   3. a kernel that includes only the installed header reads binding 0
 *      through binding 2 and writes binding 1 — the pixels land where the
 *      contract says;
 *   4. binding 3 (storage buffer) is reachable from the public API, which it
 *      was not before `optics_gfx_bindless_register_storage_buffer` existed;
 *   5. that registration validates its descriptor window instead of writing
 *      an unchecked descriptor.
 */
#include "gfx_test.h"
#include "optics_test.h"

#include <optics/gfx.h>
#include <optics/gfx/compute.h>
#include <optics/gfx/vulkan.h>

#include <stdalign.h>
#include <stdlib.h>
#include <string.h>

alignas(uint32_t) static const unsigned char bindless_contract_comp_spv[] = {
#embed "bindless_contract.comp.spv"
};

/* The kernel includes <optics/gfx/shader_abi.h> and nothing else: every binding
 * number and mask it uses comes from the installed ABI header. */
#define W 8u
#define H 8u
#define BYTES (W * H * 4u)
#define TABLE_COUNT 4u
/* Source texel (0,0) is 0x10 in red; table[0] is 0x20; the kernel writes
 * their sum, so a correct dispatch leaves 0x30 at output (0,0) and zero
 * everywhere else. Both numbers stay well inside 8-bit unorm. */
#define SRC_R 0x10u
#define TABLE_0 0x20u
#define EXPECT_R (SRC_R + TABLE_0)

typedef struct contract_push {
    uint32_t sampled_handle;
    uint32_t sampler_handle;
    uint32_t storage_handle;
    uint32_t table_handle;
    uint32_t width;
    uint32_t height;
} contract_push;

static_assert(sizeof(contract_push) <= OPTICS_GFX_PUSH_CONSTANT_BYTES,
              "the contract kernel exceeds the published push-constant budget");

/* ---- 1. Host-side handle layout -------------------------------------- */

static void test_handle_layout(void) {
    /* Pin the published packing against literals, not against the accessors
     * under test: binding in the top 4 bits, slot in the low 28. */
    OT_EXPECT(OPTICS_GFX_BINDLESS_SLOT_MASK == UINT32_C(0x0fffffff));
    OT_EXPECT(OPTICS_GFX_BINDLESS_SLOT_LIMIT == UINT32_C(0x10000000));
    OT_EXPECT(OPTICS_GFX_BINDLESS_BINDING_SHIFT == 28u);
    OT_EXPECT(OPTICS_GFX_BINDLESS_BINDING_SAMPLED_IMAGE == 0u);
    OT_EXPECT(OPTICS_GFX_BINDLESS_BINDING_STORAGE_IMAGE == 1u);
    OT_EXPECT(OPTICS_GFX_BINDLESS_BINDING_SAMPLER == 2u);
    OT_EXPECT(OPTICS_GFX_BINDLESS_BINDING_STORAGE_BUFFER == 3u);
    OT_EXPECT(OPTICS_GFX_BINDLESS_BINDING_COUNT == 4u);

    const optics_gfx_bindless_handle sampled =
        optics_gfx_bindless_handle_pack(OPTICS_GFX_BINDLESS_BINDING_SAMPLED_IMAGE, 7u);
    OT_EXPECT(sampled == UINT32_C(0x00000007));
    OT_EXPECT(optics_gfx_bindless_handle_binding(sampled) ==
              OPTICS_GFX_BINDLESS_BINDING_SAMPLED_IMAGE);
    OT_EXPECT(optics_gfx_bindless_handle_slot(sampled) == 7u);

    const optics_gfx_bindless_handle storage =
        optics_gfx_bindless_handle_pack(OPTICS_GFX_BINDLESS_BINDING_STORAGE_IMAGE, 0x1234u);
    OT_EXPECT(storage == UINT32_C(0x10001234));
    OT_EXPECT(optics_gfx_bindless_handle_binding(storage) ==
              OPTICS_GFX_BINDLESS_BINDING_STORAGE_IMAGE);
    OT_EXPECT(optics_gfx_bindless_handle_slot(storage) == 0x1234u);

    const optics_gfx_bindless_handle buffered =
        optics_gfx_bindless_handle_pack(OPTICS_GFX_BINDLESS_BINDING_STORAGE_BUFFER, 1u);
    OT_EXPECT(buffered == UINT32_C(0x30000001));
    OT_EXPECT(optics_gfx_bindless_handle_binding(buffered) ==
              OPTICS_GFX_BINDLESS_BINDING_STORAGE_BUFFER);

    /* Refusals: an out-of-range binding, an out-of-range slot, and the
     * sentinel. The high slot is legal and must round-trip. */
    OT_EXPECT(optics_gfx_bindless_handle_pack(OPTICS_GFX_BINDLESS_BINDING_COUNT, 0u) ==
              OPTICS_GFX_BINDLESS_INVALID);
    OT_EXPECT(optics_gfx_bindless_handle_pack(OPTICS_GFX_BINDLESS_BINDING_NONE, 0u) ==
              OPTICS_GFX_BINDLESS_INVALID);
    OT_EXPECT(optics_gfx_bindless_handle_pack(OPTICS_GFX_BINDLESS_BINDING_SAMPLED_IMAGE,
                                              OPTICS_GFX_BINDLESS_SLOT_LIMIT) ==
              OPTICS_GFX_BINDLESS_INVALID);
    OT_EXPECT(optics_gfx_bindless_handle_binding(OPTICS_GFX_BINDLESS_INVALID) ==
              OPTICS_GFX_BINDLESS_BINDING_NONE);
    OT_EXPECT(optics_gfx_bindless_handle_binding(UINT32_C(0xf0000000)) ==
              OPTICS_GFX_BINDLESS_BINDING_NONE);

    const optics_gfx_bindless_handle top = optics_gfx_bindless_handle_pack(
        OPTICS_GFX_BINDLESS_BINDING_SAMPLER, OPTICS_GFX_BINDLESS_SLOT_MASK);
    OT_EXPECT(top != OPTICS_GFX_BINDLESS_INVALID);
    OT_EXPECT(optics_gfx_bindless_handle_binding(top) == OPTICS_GFX_BINDLESS_BINDING_SAMPLER);
    OT_EXPECT(optics_gfx_bindless_handle_slot(top) == OPTICS_GFX_BINDLESS_SLOT_MASK);
}

/* ---- 2. The published push-constant budget is real ------------------- */

static void test_push_budget(optics_gfx_device *d) {
    /* The published figure is what device creation guarantees, so a shader may
     * size itself to it without querying anything. */
    optics_gfx_compute_pipeline *exact = nullptr;
    OT_EXPECT(optics_gfx_compute_pipeline_create(
                  d,
                  &(optics_gfx_compute_pipeline_desc){
                      .type = OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC,
                      .spirv = (const uint32_t *)bindless_contract_comp_spv,
                      .spirv_word_count = sizeof(bindless_contract_comp_spv) / sizeof(uint32_t),
                      .push_constant_bytes = OPTICS_GFX_PUSH_CONSTANT_BYTES,
                  },
                  &exact) == OPTICS_GFX_OK);
    OT_EXPECT(exact != nullptr);
    if (exact)
        optics_gfx_compute_pipeline_release(exact);

    /* One byte past the published budget is refused at pipeline creation. */
    optics_gfx_compute_pipeline *over = nullptr;
    OT_EXPECT(optics_gfx_compute_pipeline_create(
                  d,
                  &(optics_gfx_compute_pipeline_desc){
                      .type = OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC,
                      .spirv = (const uint32_t *)bindless_contract_comp_spv,
                      .spirv_word_count = sizeof(bindless_contract_comp_spv) / sizeof(uint32_t),
                      .push_constant_bytes = OPTICS_GFX_PUSH_CONSTANT_BYTES + 1u,
                  },
                  &over) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    OT_EXPECT(over == nullptr);

    /* The device's own limit can only be equal or larger than the published
     * floor; assert that, so a host below the guarantee is a device-creation
     * failure rather than a surprise here. */
    VkPhysicalDeviceProperties local = {};
    vkGetPhysicalDeviceProperties(optics_gfx_device_vk_physical_device(d), &local);
    OT_EXPECT(local.limits.maxPushConstantsSize >= OPTICS_GFX_PUSH_CONSTANT_BYTES);
}

/* ---- helpers --------------------------------------------------------- */

static optics_gfx_image *make_compute_target(optics_gfx_device *d, uint32_t w, uint32_t h) {
    optics_gfx_image *img = nullptr;
    optics_gfx_result r = optics_gfx_image_create(
        d,
        &(optics_gfx_image_desc){.type = OPTICS_GFX_TYPE_IMAGE_DESC,
                                 .width = w,
                                 .height = h,
                                 .format = OPTICS_GFX_FORMAT_RGBA8_UNORM,
                                 .usage = OPTICS_GFX_IMAGE_USAGE_COMPUTE_WRITE},
        &img);
    return r == OPTICS_GFX_OK ? img : nullptr;
}

static optics_gfx_buffer *make_table(optics_gfx_device *d, const uint32_t *table, uint32_t count) {
    optics_gfx_buffer *buf = nullptr;
    optics_gfx_result r = optics_gfx_buffer_create(
        d,
        &(optics_gfx_buffer_desc){.type = OPTICS_GFX_TYPE_BUFFER_DESC,
                                  .size = (size_t)count * sizeof(uint32_t),
                                  .usage = OPTICS_GFX_BUFFER_USAGE_STORAGE,
                                  .location = OPTICS_GFX_BUFFER_HOST_VISIBLE,
                                  .initial_data = table},
        &buf);
    return r == OPTICS_GFX_OK ? buf : nullptr;
}

/* Copy a compute-written image into a host-visible buffer inside the same
 * submission, then wait. Completes the round trip without a second frame. */
static optics_gfx_buffer *make_readback(optics_gfx_device *d, size_t bytes) {
    optics_gfx_buffer *buf = nullptr;
    optics_gfx_result r = optics_gfx_buffer_create(
        d,
        &(optics_gfx_buffer_desc){.type = OPTICS_GFX_TYPE_BUFFER_DESC,
                                  .size = bytes,
                                  .usage = OPTICS_GFX_BUFFER_USAGE_TRANSFER_DST,
                                  .location = OPTICS_GFX_BUFFER_HOST_VISIBLE},
        &buf);
    return r == OPTICS_GFX_OK ? buf : nullptr;
}

typedef struct copy_ctx {
    optics_gfx_image *image;
    optics_gfx_buffer *dst;
} copy_ctx;

static void record_copy_and_join(VkCommandBuffer cmd, void *user) {
    copy_ctx *ctx = user;
    VkImageMemoryBarrier2 b = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        .srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
        .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT,
        .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
        .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .image = optics_gfx_image_vk_image(ctx->image),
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
        .pImageMemoryBarriers = &b,
    };
    vkCmdPipelineBarrier2(cmd, &di);

    VkBufferImageCopy region = {
        .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
        .imageExtent = {W, H, 1},
    };
    vkCmdCopyImageToBuffer(cmd, optics_gfx_image_vk_image(ctx->image),
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           optics_gfx_buffer_vk_buffer(ctx->dst), 1, &region);

    VkMemoryBarrier2 mb = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
        .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
        .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT,
    };
    VkDependencyInfo di2 = {
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1,
        .pMemoryBarriers = &mb,
    };
    vkCmdPipelineBarrier2(cmd, &di2);
}

/* ---- 3 + 4. Dispatch the published Slang contract -------------------- */

static void test_dispatch_through_published_contract(optics_gfx_device *d, bool deferred) {
    /* Source: every texel zero except (0,0), whose red channel is SRC_R and
     * which is fully opaque so filtering cannot change it. */
    uint8_t *pixels = calloc(1, BYTES);
    OT_REQUIRE(pixels != nullptr);
    pixels[0] = SRC_R;
    pixels[3] = 0xffu;
    optics_gfx_image *source = nullptr;
    OT_REQUIRE(
        optics_gfx_image_create(d,
                                &(optics_gfx_image_desc){.type = OPTICS_GFX_TYPE_IMAGE_DESC,
                                                         .width = W,
                                                         .height = H,
                                                         .format = OPTICS_GFX_FORMAT_RGBA8_UNORM,
                                                         .initial_data = pixels},
                                &source) == OPTICS_GFX_OK);
    free(pixels);

    optics_gfx_image *out = make_compute_target(d, W, H);
    OT_REQUIRE(out != nullptr);
    optics_gfx_buffer *readback = make_readback(d, BYTES);
    OT_REQUIRE(readback != nullptr);
    memset(optics_gfx_buffer_mapped(readback), 0xCD, BYTES);

    const uint32_t table[TABLE_COUNT] = {TABLE_0, 0x21u, 0x22u, 0x23u};
    optics_gfx_buffer *table_buf = make_table(d, table, TABLE_COUNT);
    OT_REQUIRE(table_buf != nullptr);

    optics_gfx_bindless_handle sampled = OPTICS_GFX_BINDLESS_INVALID;
    optics_gfx_bindless_handle storage = OPTICS_GFX_BINDLESS_INVALID;
    optics_gfx_bindless_handle table_handle = OPTICS_GFX_BINDLESS_INVALID;
    OT_REQUIRE(optics_gfx_bindless_register_image(d, optics_gfx_image_vk_image_view(source),
                                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                                  &sampled) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_bindless_register_storage_image(d, optics_gfx_image_vk_image_view(out),
                                                          VK_IMAGE_LAYOUT_GENERAL,
                                                          &storage) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_bindless_register_storage_buffer(
                   d,
                   &(optics_gfx_bindless_storage_buffer_desc){
                       .type = OPTICS_GFX_TYPE_BINDLESS_STORAGE_BUFFER_DESC,
                       .buffer = table_buf,
                       .offset = 0,
                       .range = VK_WHOLE_SIZE,
                   },
                   &table_handle) == OPTICS_GFX_OK);

    /* Each handle names the binding the contract says it does. */
    OT_EXPECT(optics_gfx_bindless_handle_binding(sampled) ==
              OPTICS_GFX_BINDLESS_BINDING_SAMPLED_IMAGE);
    OT_EXPECT(optics_gfx_bindless_handle_binding(storage) ==
              OPTICS_GFX_BINDLESS_BINDING_STORAGE_IMAGE);
    OT_EXPECT(optics_gfx_bindless_handle_binding(table_handle) ==
              OPTICS_GFX_BINDLESS_BINDING_STORAGE_BUFFER);

    optics_gfx_compute_pipeline *pipeline = nullptr;
    OT_REQUIRE(optics_gfx_compute_pipeline_create(
                   d,
                   &(optics_gfx_compute_pipeline_desc){
                       .type = OPTICS_GFX_TYPE_COMPUTE_PIPELINE_DESC,
                       .spirv = (const uint32_t *)bindless_contract_comp_spv,
                       .spirv_word_count = sizeof(bindless_contract_comp_spv) / sizeof(uint32_t),
                       .push_constant_bytes = sizeof(contract_push),
                   },
                   &pipeline) == OPTICS_GFX_OK);

    const contract_push pc = {
        .sampled_handle = sampled,
        .sampler_handle = (uint32_t)optics_gfx_device_default_sampler_handle(d),
        .storage_handle = storage,
        .table_handle = table_handle,
        .width = W,
        .height = H,
    };
    optics_gfx_compute_dispatch_opts dispatch = {.pipeline = pipeline,
                                                 .push_constants = &pc,
                                                 .push_bytes = sizeof(pc),
                                                 .group_x = 1u,
                                                 .group_y = 1u,
                                                 .group_z = 1u};
    if (deferred) {
        optics_gfx_image *intermediate = make_compute_target(d, W, H);
        OT_REQUIRE(intermediate != nullptr);
        contract_push first = pc, second = pc;
        first.storage_handle = optics_gfx_image_bindless_storage_handle(intermediate);
        second.sampled_handle = optics_gfx_image_bindless_handle(intermediate);
        optics_gfx_compute_dispatch_opts batch[] = {dispatch, dispatch};
        batch[0].push_constants = &first;
        batch[1].push_constants = &second;
        OT_EXPECT(optics_gfx_compute_submit(nullptr, 1) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        OT_EXPECT(optics_gfx_compute_submit(batch, 0) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        batch[1].push_bytes--;
        OT_EXPECT(optics_gfx_compute_submit(batch, 2) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        batch[1].push_bytes++;
        OT_REQUIRE(optics_gfx_compute_submit(batch, 2) == OPTICS_GFX_OK);

        /* Overwrite a sampled texture while the first batch can still be
         * reading it. Only the outermost flush publishes the upload. */
        const uint8_t pixel[] = {SRC_R + 1, 0, 0, 255};
        optics_gfx_image_update_region_opts update = {
            .width = 1, .height = 1, .data = pixel, .bytes = sizeof(pixel)};
        OT_REQUIRE(optics_gfx_uploads_begin(d) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_uploads_begin(d) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_image_update_region(source, &update) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_uploads_flush(d) == OPTICS_GFX_OK);
        OT_EXPECT(optics_gfx_compute_submit(batch, 2) == OPTICS_GFX_ERROR_BUSY);
        OT_REQUIRE(optics_gfx_uploads_flush(d) == OPTICS_GFX_OK);
        OT_REQUIRE(optics_gfx_compute_submit(batch, 2) == OPTICS_GFX_OK);
        optics_gfx_bindless_retire(d, table_handle);
        optics_gfx_bindless_retire(d, storage);
        optics_gfx_bindless_retire(d, sampled);
        optics_gfx_buffer_release(table_buf);
        optics_gfx_image_release(source);
        optics_gfx_image_release(intermediate);
        optics_gfx_compute_pipeline_release(pipeline);
    }
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    OT_REQUIRE(optics_gfx_oneshot_begin(d, &cmd) == OPTICS_GFX_OK);
    if (!deferred) {
        dispatch.cmd = cmd;
        OT_EXPECT(optics_gfx_compute_submit(&dispatch, 1) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
        optics_gfx_compute_dispatch(&dispatch);
    }
    copy_ctx ctx = {.image = out, .dst = readback};
    record_copy_and_join(cmd, &ctx);
    OT_REQUIRE(optics_gfx_oneshot_submit_and_end(d, cmd) == OPTICS_GFX_OK);

    /* One assertion pins both halves: SRC_R proves the sampled binding and
     * the sampler binding are what the header declares, TABLE_0 proves the
     * storage-buffer binding is reachable. */
    const uint8_t *px = optics_gfx_buffer_mapped(readback);
    OT_REQUIRE(px != nullptr);
    OT_EXPECT(px[0] == (deferred ? EXPECT_R + 1 + TABLE_0 : EXPECT_R));
    OT_EXPECT(px[1] == 0u);
    OT_EXPECT(px[2] == 0u);
    /* Texels the kernel did not write stay cleared, not 0xCD. */
    OT_EXPECT(px[4] == 0u);
    OT_EXPECT(px[BYTES - 1] == 0u);

    if (!deferred) {
        optics_gfx_compute_pipeline_release(pipeline);
        optics_gfx_bindless_release(d, table_handle);
        optics_gfx_bindless_release(d, storage);
        optics_gfx_bindless_release(d, sampled);
        optics_gfx_buffer_release(table_buf);
        optics_gfx_image_release(source);
    }
    optics_gfx_buffer_release(readback);
    optics_gfx_image_release(out);
}

/* ---- 5. Storage-buffer registration validates its window ------------- */

static void test_storage_buffer_window_validation(optics_gfx_device *d) {
    optics_gfx_device_limits limits = {};
    OT_REQUIRE(optics_gfx_device_get_limits(d, &limits) == OPTICS_GFX_OK);
    const VkDeviceSize alignment = limits.min_storage_buffer_offset_alignment;
    const uint32_t words = (uint32_t)(alignment / sizeof(uint32_t)) + 2u;
    const size_t bytes = words * sizeof(uint32_t);
    optics_gfx_buffer *buf = make_table(d, nullptr, words);
    OT_REQUIRE(buf != nullptr);

    optics_gfx_bindless_handle h = OPTICS_GFX_BINDLESS_INVALID;

    /* Null buffer. */
    OT_EXPECT(
        optics_gfx_bindless_register_storage_buffer(
            d,
            &(optics_gfx_bindless_storage_buffer_desc)OPTICS_GFX_BINDLESS_STORAGE_BUFFER_DESC_INIT,
            &h) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    OT_EXPECT(h == OPTICS_GFX_BINDLESS_INVALID);

    /* Wrong sType, and an illegal extension chain. */
    OT_EXPECT(
        optics_gfx_bindless_register_storage_buffer(d,
                                                    &(optics_gfx_bindless_storage_buffer_desc){
                                                        .type = OPTICS_GFX_TYPE_BUFFER_DESC,
                                                        .buffer = buf,
                                                        .range = VK_WHOLE_SIZE,
                                                    },
                                                    &h) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    OT_EXPECT(optics_gfx_bindless_register_storage_buffer(
                  d,
                  &(optics_gfx_bindless_storage_buffer_desc){
                      .type = OPTICS_GFX_TYPE_BINDLESS_STORAGE_BUFFER_DESC,
                      .next = &limits,
                      .buffer = buf,
                      .range = VK_WHOLE_SIZE,
                  },
                  &h) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);

    optics_gfx_bindless_storage_buffer_desc window = OPTICS_GFX_BINDLESS_STORAGE_BUFFER_DESC_INIT;
    window.buffer = make_readback(d, bytes);
    OT_REQUIRE(window.buffer != nullptr);
    OT_EXPECT(optics_gfx_bindless_register_storage_buffer(d, &window, &h) ==
              OPTICS_GFX_ERROR_INVALID_ARGUMENT);
    optics_gfx_buffer_release(window.buffer);
    window.buffer = buf;
    window.offset = bytes;
    OT_EXPECT(optics_gfx_bindless_register_storage_buffer(d, &window, &h) ==
              OPTICS_GFX_ERROR_OUT_OF_RANGE);
    if (alignment > 1) {
        window.offset = 1;
        OT_EXPECT(optics_gfx_bindless_register_storage_buffer(d, &window, &h) ==
                  OPTICS_GFX_ERROR_OUT_OF_RANGE);
        OT_EXPECT(h == OPTICS_GFX_BINDLESS_INVALID);
    }

    /* Offset past the end. */
    OT_EXPECT(optics_gfx_bindless_register_storage_buffer(
                  d,
                  &(optics_gfx_bindless_storage_buffer_desc){
                      .type = OPTICS_GFX_TYPE_BINDLESS_STORAGE_BUFFER_DESC,
                      .buffer = buf,
                      .offset = bytes + 1u,
                      .range = VK_WHOLE_SIZE,
                  },
                  &h) == OPTICS_GFX_ERROR_OUT_OF_RANGE);
    OT_EXPECT(h == OPTICS_GFX_BINDLESS_INVALID);
    /* Range past the end. */
    OT_EXPECT(optics_gfx_bindless_register_storage_buffer(
                  d,
                  &(optics_gfx_bindless_storage_buffer_desc){
                      .type = OPTICS_GFX_TYPE_BINDLESS_STORAGE_BUFFER_DESC,
                      .buffer = buf,
                      .offset = 0,
                      .range = bytes + 4u,
                  },
                  &h) == OPTICS_GFX_ERROR_OUT_OF_RANGE);
    /* Zero range is not "the whole buffer" — VK_WHOLE_SIZE is. */
    OT_EXPECT(optics_gfx_bindless_register_storage_buffer(
                  d,
                  &(optics_gfx_bindless_storage_buffer_desc){
                      .type = OPTICS_GFX_TYPE_BINDLESS_STORAGE_BUFFER_DESC,
                      .buffer = buf,
                      .offset = 0,
                      .range = 0,
                  },
                  &h) == OPTICS_GFX_ERROR_OUT_OF_RANGE);
    /* Null out-pointer. */
    OT_EXPECT(optics_gfx_bindless_register_storage_buffer(
                  d,
                  &(optics_gfx_bindless_storage_buffer_desc){
                      .type = OPTICS_GFX_TYPE_BINDLESS_STORAGE_BUFFER_DESC,
                      .buffer = buf,
                      .range = VK_WHOLE_SIZE,
                  },
                  nullptr) == OPTICS_GFX_ERROR_INVALID_ARGUMENT);

    /* A valid sub-window is accepted, and its handle round-trips. */
    OT_EXPECT(optics_gfx_bindless_register_storage_buffer(
                  d,
                  &(optics_gfx_bindless_storage_buffer_desc){
                      .type = OPTICS_GFX_TYPE_BINDLESS_STORAGE_BUFFER_DESC,
                      .buffer = buf,
                      .offset = alignment,
                      .range = sizeof(uint32_t),
                  },
                  &h) == OPTICS_GFX_OK);
    OT_EXPECT(h != OPTICS_GFX_BINDLESS_INVALID);
    OT_EXPECT(optics_gfx_bindless_handle_binding(h) == OPTICS_GFX_BINDLESS_BINDING_STORAGE_BUFFER);
    /* Even duplicate drops cannot return the slot before its retirement.
     * No device polling occurs between retirement and the next registration. */
    optics_gfx_bindless_retire(d, h);
    optics_gfx_bindless_retire(d, h);
    optics_gfx_bindless_release(d, h);
    window.buffer = buf;
    window.offset = alignment;
    window.range = sizeof(uint32_t);
    optics_gfx_bindless_handle fresh, recycled;
    OT_REQUIRE(optics_gfx_bindless_register_storage_buffer(d, &window, &fresh) == OPTICS_GFX_OK);
    OT_EXPECT(fresh != h);
    OT_REQUIRE(optics_gfx_device_wait_idle(d) == OPTICS_GFX_OK);
    OT_REQUIRE(optics_gfx_bindless_register_storage_buffer(d, &window, &recycled) == OPTICS_GFX_OK);
    OT_EXPECT(recycled == h);
    optics_gfx_bindless_release(d, recycled);
    optics_gfx_bindless_release(d, fresh);

    /* A handle naming no binding is refused with a named error, not ignored. */
    optics_gfx_bindless_release(d, UINT32_C(0xf0000000));
    optics_gfx_error_info info = {};
    optics_gfx_get_last_error(&info);
    OT_EXPECT(info.code == OPTICS_GFX_ERROR_INVALID_ARGUMENT);

    optics_gfx_buffer_release(buf);
}

int main(void) {
    /* Host-only assertions run even without a device. */
    test_handle_layout();

    optics_gfx_device *d = optics_gfx_test_make_headless_device();
    if (!d)
        OT_SKIP("no Vulkan device");

    test_push_budget(d);
    test_dispatch_through_published_contract(d, false);
    test_dispatch_through_published_contract(d, true);
    test_storage_buffer_window_validation(d);

    optics_gfx_device_release(d);
    return OT_REPORT();
}
