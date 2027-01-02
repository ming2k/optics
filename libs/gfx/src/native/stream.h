/* Word offsets shared by C and Slang. The header is followed by a
 * (first, last) pair per tile. Each link holds (next, packet). */
#ifndef OPTICS_NATIVE_STREAM_H
#define OPTICS_NATIVE_STREAM_H
#define NATIVE_IMAGE_HEADER 12u
#define NATIVE_TILE 16u
/* Word 4 is zero for a dense grid. For sparse dispatch, the first
 * active_count last-link slots hold tile indices after recording. */
#define NATIVE_ACTIVE 4u
#define NATIVE_HEADER 5u
/* Header word 2 holds the pixel stride and presentation flags. */
#define NATIVE_RESET 0x80000000u
#define NATIVE_RGBA 0x40000000u
/* A WebGPU indexed pass follows the tile table. The regular tile links
 * point past it, directly at the first Canvas command for each tile. */
#define NATIVE_INDEXED 0x20000000u
#define NATIVE_STRIDE 0x1fffffffu
#define NATIVE_GRADIENT 1u
#define NATIVE_IMAGE 2u
#define NATIVE_GLYPH 3u
#define NATIVE_SDF 4u
/* A solid rectangle ends after the common bounds, opcode, blend and color. */
#define NATIVE_RECT 6u
#define NATIVE_SAVE 7u
#define NATIVE_RESTORE 8u
#define NATIVE_PUSH 8u
/* Word offsets in a quad packet following the common push block. */
#define NATIVE_QUAD 48u
#define NATIVE_EDGE_WORDS 4u
#define NATIVE_INV_AREA 64u
#define NATIVE_INCLUSIVE 65u
#define NATIVE_UV 66u
#define NATIVE_TINT 68u
#define NATIVE_PACKET 69u
#define NATIVE_DEPTH 32
#endif
