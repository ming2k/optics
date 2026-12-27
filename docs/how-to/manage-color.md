# How to manage color

Color management in gfx ([ADR-0069](../adr/0069-color-management.md),
[ADR-0070](../adr/0070-icc-in-tree-parser.md)) in one paragraph: every
canvas pass renders into an RGBA16F **working space** (extended linear
BT.709, "scRGB"; 1.0 = 80 cd/m²), content is decoded into it at the
edges, and an **output transform** converts to the surface's color
space at the end of the pass — with tone mapping and dither where
needed. Blending, gradients and lighting are always linear-light.

This guide is the practical tour: picking a surface space, drawing
wide-gamut and HDR content, tagging images, and ICC profiles.

## Prerequisites

Nothing to enable — the pipeline is always on. `optics_gfx_color` values are
straight (unpremultiplied) sRGB ([ADR-0211](../adr/0211-straight-srgb-color-contract-and-linear-premultiplication.md)),
decoded into linear light and premultiplied automatically at the entry edge.

## Pick the surface's color space

By default, gfx requests sRGB. On Vulkan, pass one nonempty list of
color spaces in preference order. The swapchain uses the first supported
space. If none match, it uses the compositor's first format. Check the
result after creation and after each resize.

```c
optics_gfx_color_space want[] = {
    OPTICS_GFX_COLOR_SPACE_DISPLAY_P3,   /* first choice */
    OPTICS_GFX_COLOR_SPACE_SRGB,         /* fallback */
};
optics_gfx_surface_color_space_desc csd = OPTICS_GFX_SURFACE_COLOR_SPACE_DESC_INIT;
csd.spaces = want;
csd.space_count = 2;

optics_gfx_surface_desc sd = OPTICS_GFX_SURFACE_DESC_INIT;
sd.next = &csd;
sd.vk_surface_khr = my_vk_surface;
optics_gfx_surface *s = nullptr;
if (optics_gfx_surface_create(d, &sd, &s) != OPTICS_GFX_OK) return;

optics_gfx_surface_info info;
optics_gfx_surface_get_info(s, &info);
/* info.color_space  — the negotiated swapchain space
 * info.content_space — the space pixels are written in */
/* info.hdr — true for PQ / HLG / extended-linear */
```

Vulkan offscreen surfaces use the first listed space with a suitable
pixel container. The transfer function determines the candidate formats.
gfx tries BGRA8 then RGBA8 for sRGB or gamma, RGB10A2 then RGBA16F for
PQ or HLG, and RGBA16F for linear. Constrain the container explicitly with
`optics_gfx_surface_offscreen_format_desc` — a compositor exporting the
images through DRM/KMS uses it to match its plane formats, and reads
the winner back as `optics_gfx_surface_info.format` alongside the spaces.

You never re-encode anything yourself: draw as usual and the output
transform targets `content_space`.

## HDR output

Request HDR10 first, then scRGB and finally sRGB. The optional HDR
descriptor tunes presentation when an HDR space wins.

```c
optics_gfx_color_space want[] = {
    OPTICS_GFX_COLOR_SPACE_BT2020_PQ,    /* HDR10 */
    OPTICS_GFX_COLOR_SPACE_SCRGB,        /* extended-linear fallback */
    OPTICS_GFX_COLOR_SPACE_SRGB,
};
optics_gfx_surface_color_space_desc csd = OPTICS_GFX_SURFACE_COLOR_SPACE_DESC_INIT;
csd.spaces = want;
csd.space_count = 3;

optics_gfx_surface_hdr_desc hdr = OPTICS_GFX_SURFACE_HDR_DESC_INIT;
hdr.sdr_white_nits = 250.0f;       /* 0 = 203 (BT.2408 graphics white) */
hdr.has_metadata = true;           /* optional HDR10 static metadata */
hdr.mastering = (typeof(hdr.mastering)){ .rx = 0.708f, .ry = 0.292f,
    .gx = 0.170f, .gy = 0.797f, .bx = 0.131f, .by = 0.046f,
    .wx = 0.3127f, .wy = 0.3290f };
hdr.max_luminance = 1000.0f;
hdr.min_luminance = 0.0001f;
hdr.max_cll = 1000.0f;
hdr.max_fall = 400.0f;
csd.next = &hdr;
sd.next = &csd;                    /* before optics_gfx_surface_create */
```

Rules of the road:

- SDR content (everything in the 0..1 working range) is placed at
  `sdr_white_nits`; values above 1.0 are HDR headroom (working 2.0 ≈
  160 nits × the SDR-white scale).
- HDR10 static metadata is applied via `vkSetHdrMetadataEXT` when the
  device advertises `VK_EXT_hdr_metadata` (gfx enables it
  automatically) — and reapplied on every swapchain recreation.
- HDR content drawn onto an SDR surface gets a hue-preserving shoulder
  rolloff; SDR-on-HDR is expanded as above.

## Tag image content

Untagged images keep the format default (8-bit = sRGB, 16F = linear).
Tag wide-gamut or otherwise non-default content:

```c
optics_gfx_color_space p3 = OPTICS_GFX_COLOR_SPACE_DISPLAY_P3;
optics_gfx_image_color_space_desc tag = OPTICS_GFX_IMAGE_COLOR_SPACE_DESC_INIT;
tag.space = &p3;

optics_gfx_image_desc idesc = OPTICS_GFX_IMAGE_DESC_INIT;
idesc.next = &tag;
idesc.width = w; idesc.height = h;
idesc.format = OPTICS_GFX_FORMAT_RGBA8_UNORM;
idesc.initial_data = pixels;
optics_gfx_image *img = nullptr;
optics_gfx_result result = optics_gfx_image_create(d, &idesc, &img);
```

Tagging changes how texels are *decoded* into the working space; the
stored pixels are never rewritten.

## ICC profiles

For ICC content, replace the image creation call above with the following
block. Declare `optics_gfx_result result` first. The image copies the
transform during creation. To query a matrix profile separately, use
`optics_gfx_icc_profile_color_space` before releasing the profile.

```c
optics_gfx_icc_profile *icc = nullptr;
result = optics_gfx_icc_profile_create(bytes, size, &icc);
if (result == OPTICS_GFX_OK) {
    tag.icc = icc;
    result = optics_gfx_image_create(d, &idesc, &img);
    tag.icc = nullptr;
    optics_gfx_icc_profile_release(icc);
}
```

Supported (ADR-0070): ICC v2/v4 display/scanner-class RGB profiles —
matrix+TRC (gamma or parametric 0–4 curves) and A2B0 LUTs
(mft1/mft2/mAB, tetrahedral CLUT, Lab PCS handled). Unsupported
profiles fail cleanly with `OPTICS_GFX_ERROR_UNSUPPORTED`.

## Display profiles on legacy platforms

On color-managed compositors (Wayland color-management protocol,
Windows ACM) negotiate the true surface space and let the compositor
do the final transform. Where the compositor does *not* color-manage,
pre-convert into the display's actual space with the output override:

```c
optics_gfx_surface_output_color_desc out = OPTICS_GFX_SURFACE_OUTPUT_COLOR_DESC_INIT;
out.icc = display_icc;            /* must be parametric-extractable */
/* or directly: out.content_space = (optics_gfx_color_space)OPTICS_GFX_COLOR_SPACE_DISPLAY_P3; */
```

The swapchain then stays a plain sRGB container while pixels are
written in the display's space (`optics_gfx_surface_info.content_space`
reports it). Do not use this on managed platforms — you would
double-convert.

## Custom pipeline content

A caller-defined graphics pipeline renders into whatever pass the caller
sets up. The color-managed pattern is render-to-texture then composite through the
canvas, which applies the output transform:

```c
/* once: a working-space target */
optics_gfx_image *content_rt = nullptr;
optics_gfx_image_desc idesc = OPTICS_GFX_IMAGE_DESC_INIT;
idesc.width  = w;
idesc.height = h;
idesc.format = OPTICS_GFX_FORMAT_RGBA16_SFLOAT;
idesc.usage  = OPTICS_GFX_IMAGE_USAGE_RENDER_TARGET | OPTICS_GFX_IMAGE_USAGE_SAMPLED;
optics_gfx_image_create(d, &idesc, &content_rt);

/* per frame: render into the 16F target via a custom pipeline, then composite */
optics_gfx_frame_prepare_image_target(frame, content_rt);
/* begin pass on content_rt->view and record custom draws */
optics_gfx_frame_finish_image_target(frame, content_rt);
optics_gfx_canvas_draw_image(canvas, content_rt, dst_rect, nullptr);
```

16F images are working-space linear, so the canvas treats them
correctly with no tag.

## Current boundaries

- The **effect** module (blur/backdrop/shadow) follows its input: 8-bit SDR content keeps the
  historic RGBA8 path; 16F working-space inputs run in 16F (linear
  light) when the device advertises rgba16f storage, and fail cleanly
  with `OPTICS_GFX_ERROR_UNSUPPORTED` where it does not.
- Planar YCbCr (`OPTICS_GFX_FORMAT_NV12`, `OPTICS_GFX_FORMAT_P010`) is supported
  via [multi-plane dma-buf import](../adr/0201-planar-ycbcr-and-multi-plane-dmabuf-import.md).
  For a full-range BT.601 producer, initialize an `optics_gfx_image_ycbcr_desc`
  with `OPTICS_GFX_IMAGE_YCBCR_DESC_INIT`, set `.matrix = OPTICS_GFX_YCBCR_BT601`
  and `.full_range = true`, then chain it ahead of any RGB colour tag in the
  import descriptor. Include both values in cached image keys
  ([ADR-0214](../adr/0214-video-sample-representation.md)).
