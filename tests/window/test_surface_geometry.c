/* test_surface_geometry.c — surface geometry always describes its buffer (ADR-0178).
 *
 * The Wayland backend stages buffer scale / viewport destination / opaque
 * region only with the present of the buffer they describe. These cases pin
 * the value rules that make every such commit legal:
 *   - integer scaling: the buffer is exactly logical * scale, so it is always a
 *     multiple of the buffer scale (wl_surface v6 `invalid_size` otherwise);
 *   - fractional scaling: round(logical * scale) mapped through a viewport;
 *   - a swapchain at an unexpected extent is reconciled to legal geometry
 *     rather than committed under state it contradicts.
 */

#include "frame/surface_geometry.h"
#include "optics_test.h"

static void test_integer_scale_is_an_exact_multiple(void) {
    const optics_window_surface_geometry g =
        optics_window_surface_geometry_for(1001, 701, 2.0f, false);
    OT_EXPECT(g.buffer_scale == 2);
    OT_EXPECT(!g.viewport);
    OT_EXPECT(g.buffer_w == 2002u && g.buffer_h == 1402u);
    OT_EXPECT(g.logical_w == 1001 && g.logical_h == 701);
    OT_EXPECT(optics_window_surface_geometry_describes(&g, 2002u, 1402u));

    /* A non-integer scale without a viewport rounds to an integer buffer
     * scale and stays an exact multiple. */
    const optics_window_surface_geometry r =
        optics_window_surface_geometry_for(1001, 701, 1.5f, false);
    OT_EXPECT(r.buffer_scale == 2);
    OT_EXPECT(r.buffer_w % 2u == 0 && r.buffer_h % 2u == 0);
}

static void test_fractional_scale_maps_through_viewport(void) {
    const optics_window_surface_geometry g =
        optics_window_surface_geometry_for(1001, 701, 1.25f, true);
    OT_EXPECT(g.viewport);
    OT_EXPECT(g.buffer_scale == 1);
    OT_EXPECT(g.buffer_w == 1251u); /* round(1251.25) */
    OT_EXPECT(g.buffer_h == 876u);  /* round(876.25)  */
    OT_EXPECT(g.logical_w == 1001 && g.logical_h == 701);
    OT_EXPECT(optics_window_surface_geometry_describes(&g, 1251u, 876u));
}

static void test_degenerate_inputs_clamp(void) {
    const optics_window_surface_geometry z = optics_window_surface_geometry_for(0, -5, 0.0f, false);
    OT_EXPECT(z.logical_w == 1 && z.logical_h == 1);
    OT_EXPECT(z.buffer_scale == 1 && z.buffer_w == 1u && z.buffer_h == 1u);
    const optics_window_surface_geometry n =
        optics_window_surface_geometry_for(100, 100, __builtin_nanf(""), true);
    OT_EXPECT(n.buffer_w == 100u && n.buffer_h == 100u);
}

/* The bug class: an old-scale buffer committed under the new scale. A 1x
 * buffer of 1001x701 is NOT a legal 2x buffer. */
static void test_old_buffer_is_not_described_by_new_scale(void) {
    const optics_window_surface_geometry at2 =
        optics_window_surface_geometry_for(1001, 701, 2.0f, false);
    OT_EXPECT(!optics_window_surface_geometry_describes(&at2, 1001u, 701u));
    const optics_window_surface_geometry at1 =
        optics_window_surface_geometry_for(1001, 701, 1.0f, false);
    OT_EXPECT(optics_window_surface_geometry_describes(&at1, 1001u, 701u));
    /* A resize: the old-size buffer is not the new geometry's buffer. */
    const optics_window_surface_geometry big =
        optics_window_surface_geometry_for(1200, 800, 1.25f, true);
    OT_EXPECT(!optics_window_surface_geometry_describes(&big, 1251u, 876u));
}

static void test_reconcile_against_actual_extent(void) {
    const optics_window_surface_geometry want =
        optics_window_surface_geometry_for(1001, 701, 2.0f, false);

    /* Expected extent: unchanged. */
    optics_window_surface_geometry g = optics_window_surface_geometry_reconcile(want, 2002u, 1402u);
    OT_EXPECT(optics_window_surface_geometry_equal(&g, &want));

    /* A multiple of the scale: keep the scale, the surface follows the buffer. */
    g = optics_window_surface_geometry_reconcile(want, 1800u, 1200u);
    OT_EXPECT(g.buffer_scale == 2 && g.logical_w == 900 && g.logical_h == 600);
    OT_EXPECT(optics_window_surface_geometry_describes(&g, 1800u, 1200u));

    /* Not a multiple (recreation stuck at the old 1x extent): fall back to
     * scale 1 instead of committing an illegal buffer. */
    g = optics_window_surface_geometry_reconcile(want, 1001u, 701u);
    OT_EXPECT(g.buffer_scale == 1 && g.logical_w == 1001 && g.logical_h == 701);
    OT_EXPECT(optics_window_surface_geometry_describes(&g, 1001u, 701u));

    /* Viewport mode maps any buffer onto the wanted logical size. */
    const optics_window_surface_geometry frac =
        optics_window_surface_geometry_for(1001, 701, 1.25f, true);
    g = optics_window_surface_geometry_reconcile(frac, 1001u, 701u);
    OT_EXPECT(g.viewport && g.buffer_scale == 1);
    OT_EXPECT(g.logical_w == 1001 && g.logical_h == 701);
    OT_EXPECT(g.buffer_w == 1001u && g.buffer_h == 701u);
    OT_EXPECT(optics_window_surface_geometry_describes(&g, 1001u, 701u));

    /* An unknown (zero) extent keeps the wanted geometry. */
    g = optics_window_surface_geometry_reconcile(want, 0u, 0u);
    OT_EXPECT(optics_window_surface_geometry_equal(&g, &want));
}

/* Exhaustive sweep: whatever the wanted size/scale and the extent actually
 * acquired, the reconciled geometry legally describes that extent. */
static void test_reconcile_is_always_legal(void) {
    static const float scales[] = {1.0f, 1.25f, 1.5f, 1.75f, 2.0f, 2.5f, 3.0f};
    uint32_t checked = 0, illegal = 0;
    for (int fractional = 0; fractional < 2; fractional++)
        for (size_t si = 0; si < sizeof scales / sizeof scales[0]; si++)
            for (int32_t w = 1; w <= 37; w += 3)
                for (uint32_t ew = 1; ew <= 61; ew += 2)
                    for (uint32_t eh = 1; eh <= 61; eh += 5) {
                        const optics_window_surface_geometry want =
                            optics_window_surface_geometry_for(w, w + 1, scales[si], fractional);
                        const optics_window_surface_geometry g =
                            optics_window_surface_geometry_reconcile(want, ew, eh);
                        checked++;
                        if (!optics_window_surface_geometry_describes(&g, ew, eh) ||
                            g.logical_w < 1 || g.logical_h < 1)
                            illegal++;
                    }
    OT_EXPECT(checked > 10000u);
    OT_EXPECT(illegal == 0u);
}

int main(void) {
    test_integer_scale_is_an_exact_multiple();
    test_fractional_scale_maps_through_viewport();
    test_degenerate_inputs_clamp();
    test_old_buffer_is_not_described_by_new_scale();
    test_reconcile_against_actual_extent();
    test_reconcile_is_always_legal();
    return OT_REPORT();
}
