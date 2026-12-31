/* Graphics infrastructure for interactive software. The optics.pc flags
 * select installed components without probing stale system headers. */
#ifndef OPTICS_H
#define OPTICS_H

#include <stdint.h>

/* ================================================================== */
/*  Optics Stack Versioning                                           */
/* ================================================================== */

#define OPTICS_VERSION_MAJOR 0
#define OPTICS_VERSION_MINOR 0
#define OPTICS_VERSION_PATCH 138

#define OPTICS_VERSION_NUMBER                                                                      \
    (((uint32_t)OPTICS_VERSION_MAJOR << 16) | ((uint32_t)OPTICS_VERSION_MINOR << 8) |              \
     (uint32_t)OPTICS_VERSION_PATCH)

/* Rendering foundation: native GPU backend, 2D canvas, compute, image effects */
#include <optics/gfx.h>

/* Typography & text shaping */
#if defined(OPTICS_HAVE_TEXT)
#include <optics/text.h>
#endif

#endif /* OPTICS_H */
