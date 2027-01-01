/* Synchronous, one-buffer compute. No native graphics headers required. */
#pragma once
#include <optics/gfx/core.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct optics_gfx_storage_kernel optics_gfx_storage_kernel;
typedef enum optics_gfx_kernel_format : uint32_t {
    /* Compute shader. The only binding is RWByteAddressBuffer at u0, space0. */
    OPTICS_GFX_KERNEL_DXIL = 1,
} optics_gfx_kernel_format;

/* Check that the device supports this binary format and binding model.
 * Independent of Vulkan's bindless compute interface. */
OPTICS_GFX_NODISCARD OPTICS_GFX_API bool
optics_gfx_storage_kernel_supported(const optics_gfx_device *device,
                                    optics_gfx_kernel_format format);

/* The application supplies trusted offline-compiled code. No shader compiler
 * is loaded at runtime. The bytecode is borrowed only during creation.
 * word_count fixes the capacity and must fit the 32-bit byte address space. */
typedef struct optics_gfx_storage_kernel_desc {
    optics_gfx_struct_type type;
    const void *next;
    optics_gfx_kernel_format format;
    const uint8_t *code;
    size_t code_bytes;
    size_t word_count;
} optics_gfx_storage_kernel_desc;
#define OPTICS_GFX_STORAGE_KERNEL_DESC_INIT {.type = OPTICS_GFX_TYPE_STORAGE_KERNEL_DESC}
#define OPTICS_GFX_TYPE_storage_kernel_desc OPTICS_GFX_TYPE_STORAGE_KERNEL_DESC

/* Create a reusable pipeline, storage and staging buffers. The kernel owns
 * a device reference. On failure *out is cleared. */
OPTICS_GFX_NODISCARD OPTICS_GFX_API optics_gfx_result optics_gfx_storage_kernel_create(
    optics_gfx_device *device, const optics_gfx_storage_kernel_desc *desc,
    optics_gfx_storage_kernel **out);

typedef struct optics_gfx_storage_dispatch_opts {
    optics_gfx_struct_type type;
    const void *next;
    uint32_t *words;
    size_t word_count;
    uint32_t groups[3];
} optics_gfx_storage_dispatch_opts;
#define OPTICS_GFX_STORAGE_DISPATCH_OPTS_INIT {.type = OPTICS_GFX_TYPE_STORAGE_DISPATCH_OPTS}
#define OPTICS_GFX_TYPE_storage_dispatch_opts OPTICS_GFX_TYPE_STORAGE_DISPATCH_OPTS

/* Upload the exact creation word count, dispatch 1..65535 groups per axis
 * and replace the caller's words after completion. On failure words remain
 * unchanged. Use and release each kernel from a single thread. Direct3D
 * waits for completion or device removal with no wall-clock deadline. */
OPTICS_GFX_NODISCARD OPTICS_GFX_API optics_gfx_result optics_gfx_storage_kernel_dispatch(
    optics_gfx_storage_kernel *kernel, const optics_gfx_storage_dispatch_opts *opts);

OPTICS_GFX_API void optics_gfx_storage_kernel_release(optics_gfx_storage_kernel *kernel);

#ifdef __cplusplus
}
#endif
