/* C++23 strict umbrella header gate (-std=c++23 -Wall -Wextra -Werror).
 *
 * Verifies that the entire public umbrella header `<optics/optics.h>` and its
 * inline helpers compile cleanly as C++23 with strict warnings enabled, and
 * that the gfx version accessor links through `extern "C"`. */

#include <optics/optics.h>

#include <cstdio>

int main() {
    const char *ver = optics_gfx_version_string();
    if (!ver || ver[0] == '\0') {
        std::fprintf(stderr, "optics_gfx_version_string returned empty\n");
        return 1;
    }

#if defined(OPTICS_HAVE_UI)
    const optics_ui_style empty_style = optics_ui_style_init();
    if (empty_style.fields != 0) {
        std::fprintf(stderr, "optics_ui_style_init did not zero fields\n");
        return 1;
    }
    const optics_ui_insets ins = optics_ui_insets_all(4.0f);
    if (ins.top != 4.0f || ins.left != 4.0f) {
        std::fprintf(stderr, "optics_ui_insets_all mismatch\n");
        return 1;
    }
#endif

    const optics_gfx_bindless_handle h =
        optics_gfx_bindless_handle_pack(OPTICS_GFX_BINDLESS_BINDING_STORAGE_BUFFER, 7u);
    if (optics_gfx_bindless_handle_binding(h) != OPTICS_GFX_BINDLESS_BINDING_STORAGE_BUFFER ||
        optics_gfx_bindless_handle_slot(h) != 7u) {
        std::fprintf(stderr, "bindless handle pack/unpack mismatch\n");
        return 1;
    }

    return 0;
}
