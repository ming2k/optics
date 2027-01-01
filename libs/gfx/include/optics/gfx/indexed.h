/* Portable indexed triangle lists with optional alpha/additive blending,
 * depth-cleared overlay draws and texture sampling control. Clear colors are
 * opaque linear sRGB in [0,1]; vertex colors and tints allow alpha in [0,1].
 * The default surface stores sRGB. Coordinates after the column-major
 * transform use x right, y up and z in [0,w]. Both windings are visible.
 * The depth test is strict less than. */
#pragma once

#include <optics/gfx/core.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct optics_gfx_indexed_geometry optics_gfx_indexed_geometry;
typedef struct optics_gfx_indexed_pipeline optics_gfx_indexed_pipeline;

typedef struct optics_gfx_indexed_texture optics_gfx_indexed_texture;

typedef enum optics_gfx_indexed_filter : uint32_t {
    OPTICS_GFX_INDEXED_FILTER_NEAREST = 0u,
    OPTICS_GFX_INDEXED_FILTER_LINEAR = 1u,
} optics_gfx_indexed_filter;

typedef enum optics_gfx_indexed_address : uint32_t {
    OPTICS_GFX_INDEXED_ADDRESS_CLAMP = 0u,
    OPTICS_GFX_INDEXED_ADDRESS_REPEAT = 1u,
} optics_gfx_indexed_address;

/* Tightly packed straight-alpha sRGB RGBA8. UV (0,0) is the top left.
 * Zero-initialized sampling selects nearest clamp-to-edge. The opaque
 * default shader discards samples with alpha below 0.5, including depth. */
typedef struct optics_gfx_indexed_texture_desc {
    optics_gfx_struct_type type;
    const void *next;
    uint32_t width, height;
    const uint8_t *rgba;
    size_t byte_count;
    optics_gfx_indexed_filter filter;
    optics_gfx_indexed_address address;
} optics_gfx_indexed_texture_desc;
#define OPTICS_GFX_INDEXED_TEXTURE_DESC_INIT {.type = OPTICS_GFX_TYPE_INDEXED_TEXTURE_DESC}

/* Trusted, offline-validated fragment program. Supply the selected backend's
 * code. Entry shade consumes linear float4 color and float2 UV at locations
 * 0 and 1, with group 0 bindings 0 (2D float texture) and 1 (sampler).
 * Additional inputs at 2..6 are a float3 normal, float4 tangent with
 * handedness, two float4 parameters, and the homogeneous secondary clip
 * position. With depth_size > 0, set 1 binding 0 is a sampled depth image.
 * Output is opaque float4 at location 0. Only the UNORM variant must encode
 * linear RGB to sRGB. Code is borrowed during pipeline creation. */
typedef struct optics_gfx_indexed_fragment {
    const uint32_t *srgb_spirv;
    size_t srgb_words;
    const uint32_t *unorm_spirv;
    size_t unorm_words;
    const char *wgsl;
    size_t wgsl_bytes;
} optics_gfx_indexed_fragment;

#define OPTICS_GFX_INDEXED_MAX_FRAGMENTS 32u
#define OPTICS_GFX_INDEXED_MAX_DEPTH_SIZE 4096u

typedef struct optics_gfx_indexed_pipeline_desc {
    optics_gfx_struct_type type;
    const void *next;
    optics_gfx_frame_target_info target;
    const optics_gfx_indexed_fragment *fragments;
    uint32_t fragment_count;
    uint32_t depth_size; /* optional square projection in pixels, 0 disables */
} optics_gfx_indexed_pipeline_desc;
#define OPTICS_GFX_INDEXED_PIPELINE_DESC_INIT {.type = OPTICS_GFX_TYPE_INDEXED_PIPELINE_DESC}

typedef struct optics_gfx_color_vertex {
    float position[4];
    float color[4];
    float uv[2];
    float normal[3];
    float tangent[4]; /* xyz direction plus handedness */
} optics_gfx_color_vertex;

typedef struct optics_gfx_indexed_geometry_desc {
    optics_gfx_struct_type type;
    const void *next;
    const optics_gfx_color_vertex *vertices;
    uint32_t vertex_count;
    const uint32_t *indices;
    uint32_t index_count;
} optics_gfx_indexed_geometry_desc;
#define OPTICS_GFX_INDEXED_GEOMETRY_DESC_INIT {.type = OPTICS_GFX_TYPE_INDEXED_GEOMETRY_DESC}

typedef enum optics_gfx_indexed_flags : uint32_t {
    OPTICS_GFX_INDEXED_CAST_DEPTH = 1u,
    OPTICS_GFX_INDEXED_DEPTH_ONLY = 2u,     /* requires CAST_DEPTH */
    OPTICS_GFX_INDEXED_BLEND_ALPHA = 4u,    /* premul src-over, depth test read-only */
    OPTICS_GFX_INDEXED_BLEND_ADDITIVE = 8u, /* additive (1, 1), depth test read-only */
    OPTICS_GFX_INDEXED_OVERLAY = 16u,       /* second pass: load color, clear depth */
} optics_gfx_indexed_flags;

typedef struct optics_gfx_indexed_draw {
    optics_gfx_indexed_geometry *geometry;
    float transform[16];
    float tint[4];
    /* Normalized [u, v, width, height]. Positive extent, or all zero to
     * preserve the original vertex UV. Adjacent draws may share one mesh. */
    float uv_rect[4];
    optics_gfx_indexed_texture *texture; /* nullptr selects opaque white */
    float normal_transform[12];          /* inverse transpose, three padded columns */
    float parameters[8];                 /* two caller-defined float4 values */
    uint32_t fragment_index;             /* 0 built-in, 1..fragment_count caller-supplied */
    uint32_t flags;                      /* optics_gfx_indexed_flags */
} optics_gfx_indexed_draw;

typedef struct optics_gfx_indexed_pass {
    optics_gfx_indexed_pipeline *pipeline;
    const optics_gfx_indexed_draw *draws;
    uint32_t draw_count;
    float clear[4];
    /* Column-major primary clip to secondary clip, both Y up and 0 <= z <= w.
     * The optional secondary pass stores nearest depth before the color pass.
     * It applies the default alpha cutout, irrespective of fragment_index. */
    float depth_from_clip[16];
} optics_gfx_indexed_pass;

/* Creation copies immutable input. Indices must address the vertex array,
 * fit in 24 bits and form complete triangles. Unsupported drivers return
 * OPTICS_GFX_ERROR_UNSUPPORTED. Creation gives the caller one owned reference. */
OPTICS_GFX_NODISCARD OPTICS_GFX_API optics_gfx_result optics_gfx_indexed_geometry_create(
    optics_gfx_device *device, const optics_gfx_indexed_geometry_desc *desc,
    optics_gfx_indexed_geometry **out);
OPTICS_GFX_API void optics_gfx_indexed_geometry_release(optics_gfx_indexed_geometry *geometry);

/* Textures own an immutable copy. Creation returns one reference. */
OPTICS_GFX_NODISCARD OPTICS_GFX_API optics_gfx_result optics_gfx_indexed_texture_create(
    optics_gfx_device *device, const optics_gfx_indexed_texture_desc *desc,
    optics_gfx_indexed_texture **out);
OPTICS_GFX_API void optics_gfx_indexed_texture_release(optics_gfx_indexed_texture *texture);

/* Reuse for frames on the same device with the same SDR extent and format.
 * Recreate on resize. The pipeline owns the depth attachment. */
OPTICS_GFX_NODISCARD OPTICS_GFX_API optics_gfx_result optics_gfx_indexed_pipeline_create(
    optics_gfx_device *device, const optics_gfx_indexed_pipeline_desc *desc,
    optics_gfx_indexed_pipeline **out);
OPTICS_GFX_API void optics_gfx_indexed_pipeline_release(optics_gfx_indexed_pipeline *pipeline);

/* Record once at the start of a full-damage frame. Clear color and depth
 * (1.0) even for zero draws. A Canvas pass without clear may follow.
 * The draw list is borrowed during the call. The frame retains resources. */
OPTICS_GFX_NODISCARD OPTICS_GFX_API optics_gfx_result
optics_gfx_frame_draw_indexed(optics_gfx_frame *frame, const optics_gfx_indexed_pass *pass);

#ifdef __cplusplus
}
#endif
