/* Private push constants shared by C and Slang. */
#ifndef OPTICS_GFX_CANVAS_IMAGE_FLAGS_H
#define OPTICS_GFX_CANVAS_IMAGE_FLAGS_H

/* optics_gfx_canvas_push.kind high bits: content decode hints (ADR-0069).
 * Set when the sampled 8-bit UNORM image holds sRGB-encoded content
 * that hardware views cannot decode for us. */
#define OPTICS_GFX_CANVAS_PUSH_DECODE_SRGB 0x100u
/* color_params_address holds a live buffer reference (ADR-0070). */
#define OPTICS_GFX_CANVAS_PUSH_HAS_COLOR_PARAMS 0x200u
/* 2-plane YCbCr image: luma in image_handle, CbCr in chroma_handle,
 * default to NV12 limited range and the BT.709 matrix. */
#define OPTICS_GFX_CANVAS_PUSH_YCBCR 0x400u
#define OPTICS_GFX_CANVAS_PUSH_YCBCR_BT2020 0x800u
#define OPTICS_GFX_CANVAS_PUSH_YCBCR_BT601 0x1000u
#define OPTICS_GFX_CANVAS_PUSH_YCBCR_FULL 0x2000u
#define OPTICS_GFX_CANVAS_PUSH_YCBCR_P010 0x4000u

#endif
