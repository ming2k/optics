/*
 * ui_driver.h — Playwright-style semantic automation driver over public
 * optics_app_headless + optics_window_headless APIs.
 *
 * Uses strictly public headers (<optics/optics.h>), so unit, integration, and
 * public-API E2E tests can drive real optics_app applications by semantic
 * role/name instead of hardcoded coordinates.
 */
#ifndef OPTICS_UI_DRIVER_H
#define OPTICS_UI_DRIVER_H

#include <optics/optics.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct optics_driver_node {
    optics_window_node_id id;
    optics_window_node_id parent;
    optics_window_role role;
    uint32_t flags;
    optics_gfx_rect bounds;
    char name[128];
    char value[256];
} optics_driver_node;

typedef struct optics_driver {
    optics_app_headless *app;
    optics_window_headless *win;
    float scale;
} optics_driver;

/* Open a headless optics_app session and render its initial layout frame. */
[[nodiscard]] optics_gfx_result optics_driver_open(optics_driver *d,
                                                   const optics_app_headless_opts *opts);

/* Stop and release the headless app session. */
void optics_driver_close(optics_driver *d);

/* Advance one frame (dt <= 0 uses 1/60 s). */
[[nodiscard]] optics_gfx_result optics_driver_step(optics_driver *d, float dt_seconds);

/* Locate a widget in the active semantic tree by role and optional exact name.
 * Passing role == OPTICS_WINDOW_ROLE_NONE matches any role; name == nullptr
 * matches the first node of that role. */
[[nodiscard]] bool optics_driver_find(const optics_driver *d, optics_window_role role,
                                      const char *name, optics_driver_node *out);

/* Count all semantic nodes currently exposed by the activated snapshot. */
[[nodiscard]] uint32_t optics_driver_a11y_count(const optics_driver *d);

/* Click at logical coordinates (press frame + release frame). */
[[nodiscard]] optics_gfx_result optics_driver_click_at(optics_driver *d, float x, float y);

/* Locate a widget by semantic role + name and click its centre. */
[[nodiscard]] optics_gfx_result optics_driver_click(optics_driver *d, optics_window_role role,
                                                    const char *name);

/* Locate a text widget by role + name, focus it with a click, and commit UTF-8 text. */
[[nodiscard]] optics_gfx_result optics_driver_type_into(optics_driver *d, optics_window_role role,
                                                        const char *name, const char *utf8);

/* Inject a key press + release edge with modifiers across two frames. */
[[nodiscard]] optics_gfx_result optics_driver_press_key(optics_driver *d, int key, uint32_t mods);

/* Activate a semantic node through the accessibility action verb and step one frame. */
[[nodiscard]] optics_gfx_result optics_driver_activate(optics_driver *d, optics_window_role role,
                                                       const char *name);

/* Resize the logical viewport and step one frame. */
[[nodiscard]] optics_gfx_result optics_driver_resize(optics_driver *d, uint32_t width,
                                                     uint32_t height);

/* Change device-pixel scale and step one frame. */
[[nodiscard]] optics_gfx_result optics_driver_set_scale(optics_driver *d, float scale);

/* Allocate and capture a fresh RGBA8 snapshot of the presented pixels. Caller frees *out_rgba. */
[[nodiscard]] optics_gfx_result optics_driver_capture_alloc(const optics_driver *d,
                                                            uint8_t **out_rgba, uint32_t *out_w,
                                                            uint32_t *out_h);

/* Count pixels inside logical `rect` whose RGB channel L1 diff exceeds `threshold`. */
[[nodiscard]] size_t optics_driver_diff_rect(const optics_driver *d, const uint8_t *a,
                                             const uint8_t *b, optics_gfx_rect logical_rect,
                                             int threshold);

#endif /* OPTICS_UI_DRIVER_H */
