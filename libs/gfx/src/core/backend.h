#ifndef OPTICS_GFX_CORE_BACKEND_H
#define OPTICS_GFX_CORE_BACKEND_H

/* Only portable implementations that dereference backend objects need these layouts. */
#ifdef OPTICS_GFX_NATIVE
#include "../native/state.h"
#else
#include "../vulkan/frame.h"
#endif

#endif /* OPTICS_GFX_CORE_BACKEND_H */
