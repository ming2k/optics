/*
 * gfx_test.h — Vulkan device fixtures shared by every test that needs a device.
 *
 * This header carries *fixtures only*, no assertions. Every test binary uses
 * the one assertion harness from <optics_test.h>; a device fixture is not a
 * second harness.
 *
 * Every function returns nullptr when the host cannot satisfy the request.
 * Tests turn that into OT_SKIP with a reason, never into a silent pass.
 */

#ifndef OPTICS_GFX_TEST_H
#define OPTICS_GFX_TEST_H

#include <optics/gfx.h>
#include <optics/gfx/vulkan.h>

#include <stdbool.h>
#include <stdint.h>

/* True if a headless device can be created on this host. Cached after the
 * first probe. */
bool optics_gfx_test_have_vulkan(void);

/* Headless device, validation off. Caller releases with optics_gfx_device_release.
 * nullptr when the host has no device, unless OPTICS_TEST_REQUIRE_GPU=1 is set:
 * then it aborts with the gfx diagnostic (GPU lanes must not pass by skipping). */
optics_gfx_device *optics_gfx_test_make_headless_device(void);
optics_gfx_device *optics_gfx_test_make_headless_device_in_flight(uint32_t frames_in_flight);

/* Device requiring the dma-buf external-memory feature set. */
optics_gfx_device *optics_gfx_test_make_dmabuf_device(void);

/* Validation-enabled device. nullptr when the Khronos validation layer is not
 * installed, so a "zero validation errors" assertion never passes vacuously. */
optics_gfx_device *optics_gfx_test_make_validation_device(optics_gfx_log_fn log);

/* Validation-enabled device that also requires dma-buf. */
optics_gfx_device *optics_gfx_test_make_validation_dmabuf_device(optics_gfx_log_fn log);

/* Create a shader module from a generated `<STEM>_MODULE_DESC`. Device-free: a
 * module is validated bytecode plus reflected facts, nothing GPU-side (ADR-0197).
 * Returns nullptr only when the contract rejects the artifact, which is a test
 * bug worth failing on rather than skipping. */
optics_gfx_shader_module *optics_gfx_test_make_module(const optics_gfx_shader_module_desc *desc);

/* First memory type index matching both the requirements bitmask and the
 * wanted property flags; UINT32_MAX when no type matches. */
uint32_t optics_gfx_test_find_memory_type(optics_gfx_device *device, uint32_t filter,
                                          VkMemoryPropertyFlags want);

#endif /* OPTICS_GFX_TEST_H */
