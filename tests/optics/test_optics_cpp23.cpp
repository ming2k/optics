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

    int major, minor, patch;
    optics_gfx_version(&major, &minor, &patch);
    if (major != OPTICS_GFX_VERSION_MAJOR || minor != OPTICS_GFX_VERSION_MINOR ||
        patch != OPTICS_GFX_VERSION_PATCH)
        return 1;
    (void)optics_gfx_site_label(OPTICS_GFX_SITE_NONE);
    const optics_gfx_rect rect = {0.0f, 0.0f, 100.0f, 40.0f};
    const auto geometry = optics_gfx_geom_rrect(rect, optics_gfx_corner_radii_uniform(8.0f), 0.6f);
    if (geometry.kind != OPTICS_GFX_GEOM_RRECT)
        return 1;

#if defined(OPTICS_HAVE_UI)
    optics_ui_version(&major, &minor, &patch);
    if (major != OPTICS_UI_VERSION_MAJOR || minor != OPTICS_UI_VERSION_MINOR ||
        patch != OPTICS_UI_VERSION_PATCH)
        return 1;
    auto spring = optics_ui_spring_at(0.0f);
    if (optics_ui_spring_advance(&spring, 1.0f, optics_ui_spring_snappy(), 1.0f / 60.0f, true) !=
        1.0f)
        return 1;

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
