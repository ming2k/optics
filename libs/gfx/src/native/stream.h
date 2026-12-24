/* Word offsets shared by C and Slang. The header is followed by a
 * (first, last) pair per tile. Each link holds (next, packet). */
#ifndef OPTICS_NATIVE_STREAM_H
#define OPTICS_NATIVE_STREAM_H
#define NATIVE_IMAGE_HEADER 12u
#define NATIVE_TILE 16u
#define NATIVE_HEADER 4u
#define NATIVE_CLEAR 6u
#define NATIVE_SAVE 7u
#define NATIVE_RESTORE 8u
#define NATIVE_PUSH 8u
#define NATIVE_VERTICES 48u
#define NATIVE_PACKET 60u
#define NATIVE_DEPTH 32
#endif
