/* Compile in isolation so the test harness cannot supply a GPU header.
 * Linux must be able to build the shared Canvas vocabulary without Vulkan
 * even when the active device driver is Vulkan. */
#include "../../../libs/gfx/src/canvas/backend.h"
#include "../../../libs/gfx/src/canvas/damage.h"
#include "../../../libs/gfx/src/canvas/display_list.h"

#ifdef VK_VERSION_1_0
#error "Shared Canvas headers must keep Vulkan declarations inside the driver"
#endif
