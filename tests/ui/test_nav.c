/* test_nav.c — navigation stack contract (ADR-0188).
 *
 * Covers: push/replace/back/forward, depth cap + forward-tail truncation,
 * focus save/restore across a route swap (including the dead-id fallback),
 * the edge-triggered change signal, and damage localized to the page rect.
 */

#include "optics_test.h"
#include "ui_test.h"
#include <optics/gfx/canvas_cpu.h>
#include <optics/ui/patterns.h>

#include <string.h>

static const optics_ui_input IN0 = {.display_size = {400, 300}, .dt_seconds = 0.016f};

/* One title per route; a route change announces it on the polite channel
 * (ADR-0191), which is what a screen reader hears after navigation. */
static const char *const ROUTE_TITLES[4] = {"Page 0", "Page 1", "Page 2", "Page 3"};

/* One scripted frame. `script` runs inside the open nav scope; it returns a
 * navigation verb result so the test can assert it. The page renders one
 * full-width selectable so focus has something real to restore. */
typedef struct nav_frame_result {
    bool began;
    bool pushed;
    bool replaced;
    bool back;
    bool forward;
    bool changed;
    bool can_back;
    bool can_forward;
    optics_ui_id focusable_id;
} nav_frame_result;

static nav_frame_result nav_frame(optics_ui *ui, uint32_t *route, const char *verb,
                                  uint32_t target) {
    nav_frame_result out = {};
    bool changed = false;
    bool can_back = false;
    bool can_forward = false;

    optics_ui_begin(ui, &IN0);
    out.began = optics_ui_nav_begin(ui, &(optics_ui_nav_opts){
                                            .id = "nav",
                                            .route_count = 4,
                                            .route = route,
                                            .out_back = &can_back,
                                            .out_forward = &can_forward,
                                            .out_changed = &changed,
                                            .route_titles = ROUTE_TITLES,
                                        });
    if (out.began) {
        if (verb && strcmp(verb, "push") == 0)
            out.pushed = optics_ui_nav_push(ui, target);
        else if (verb && strcmp(verb, "replace") == 0)
            out.replaced = optics_ui_nav_replace(ui, target);
        else if (verb && strcmp(verb, "back") == 0)
            out.back = optics_ui_nav_back(ui);
        else if (verb && strcmp(verb, "forward") == 0)
            out.forward = optics_ui_nav_forward(ui);

        const optics_ui_response r =
            optics_ui_selectable(ui, &(optics_ui_selectable_opts){
                                         .box = {.id = "page_row", .flex = 1.0f},
                                         .label = "page body",
                                         .selected = false,
                                     });
        out.focusable_id = r.id;
        optics_ui_nav_end(ui);
    }
    optics_ui_test_end(ui);

    out.changed = changed;
    out.can_back = can_back;
    out.can_forward = can_forward;
    return out;
}

/* ---- reachable-route report (ADR-0198) --------------------------------- */

/* One frame running up to two verbs, returning what nav_end reported. The
 * report is primed with garbage so a frame that forgot to write it fails. */
static optics_ui_nav_reachable reach_frame(optics_ui *ui, uint32_t *route, uint32_t route_count,
                                           const char *verb_a, uint32_t a, const char *verb_b,
                                           uint32_t b) {
    optics_ui_nav_reachable reach = {.count = 0xdead};
    optics_ui_begin(ui, &IN0);
    OT_REQUIRE(optics_ui_nav_begin(ui, &(optics_ui_nav_opts){
                                           .id = "reach",
                                           .route_count = route_count,
                                           .route = route,
                                           .out_reachable = &reach,
                                       }));
    const char *verbs[2] = {verb_a, verb_b};
    const uint32_t targets[2] = {a, b};
    for (int i = 0; i < 2; i++) {
        if (!verbs[i])
            continue;
        if (strcmp(verbs[i], "push") == 0)
            OT_EXPECT(optics_ui_nav_push(ui, targets[i]));
        else if (strcmp(verbs[i], "replace") == 0)
            OT_EXPECT(optics_ui_nav_replace(ui, targets[i]));
        else if (strcmp(verbs[i], "back") == 0)
            OT_EXPECT(optics_ui_nav_back(ui));
    }
    optics_ui_nav_end(ui);
    optics_ui_test_end(ui);
    return reach;
}

static bool reach_is(optics_ui_nav_reachable r, uint32_t n, const uint32_t *routes) {
    if (r.count != n)
        return false;
    for (uint32_t i = 0; i < n; i++)
        if (r.routes[i] != routes[i])
            return false;
    return true;
}

static void test_reachable_routes(void) {
    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    uint32_t route = 0;

    /* A fresh history reaches its one route. */
    OT_EXPECT(reach_is(reach_frame(ui, &route, 4, nullptr, 0, nullptr, 0), 1, (uint32_t[]){0}));

    /* Pushes add routes; back() removes none: forward is still reachable. */
    OT_EXPECT(reach_is(reach_frame(ui, &route, 4, "push", 1, nullptr, 0), 2, (uint32_t[]){0, 1}));
    OT_EXPECT(
        reach_is(reach_frame(ui, &route, 4, "push", 2, nullptr, 0), 3, (uint32_t[]){0, 1, 2}));
    OT_EXPECT(
        reach_is(reach_frame(ui, &route, 4, "back", 0, nullptr, 0), 3, (uint32_t[]){0, 1, 2}));

    /* A push after back() truncates the forward tail: 2 becomes unreachable. */
    OT_EXPECT(
        reach_is(reach_frame(ui, &route, 4, "push", 3, nullptr, 0), 3, (uint32_t[]){0, 1, 3}));

    /* replace() overwrites the current entry; a duplicate is listed once, at
     * its oldest position. [0,1,3] -> [0,1,0]. */
    OT_EXPECT(
        reach_is(reach_frame(ui, &route, 4, "replace", 0, nullptr, 0), 2, (uint32_t[]){0, 1}));

    /* A host write between frames is a replace. [0,1,0] -> [0,1,2]. */
    route = 2;
    OT_EXPECT(
        reach_is(reach_frame(ui, &route, 4, nullptr, 0, nullptr, 0), 3, (uint32_t[]){0, 1, 2}));

    /* The redirect an edge report would miss: the frame pushes 3 (the host
     * builds page 3 and may create its model), then page 3 redirects with
     * replace(1). Page 3 is not reachable, so its model is disposed. */
    OT_EXPECT(
        reach_is(reach_frame(ui, &route, 4, "push", 3, "replace", 1), 3, (uint32_t[]){0, 1, 2}));
    OT_EXPECT(route == 1);

    /* A changed route table restarts the history from the current route. */
    OT_EXPECT(reach_is(reach_frame(ui, &route, 5, nullptr, 0, nullptr, 0), 1, (uint32_t[]){1}));

    /* The depth cap drops the oldest entry. Restart under a 32-route table
     * at [1], push 2..16 to fill all 16 entries, then one more push drops 1. */
    OT_EXPECT(reach_is(reach_frame(ui, &route, 32, nullptr, 0, nullptr, 0), 1, (uint32_t[]){1}));
    for (uint32_t r = 2; r <= OPTICS_UI_NAV_MAX_DEPTH; r++)
        (void)reach_frame(ui, &route, 32, "push", r, nullptr, 0);
    optics_ui_nav_reachable full = reach_frame(ui, &route, 32, nullptr, 0, nullptr, 0);
    OT_EXPECT(full.count == OPTICS_UI_NAV_MAX_DEPTH);
    OT_EXPECT(full.routes[0] == 1 && full.routes[OPTICS_UI_NAV_MAX_DEPTH - 1] == 16);
    optics_ui_nav_reachable capped = reach_frame(ui, &route, 32, "push", 30, nullptr, 0);
    OT_EXPECT(capped.count == OPTICS_UI_NAV_MAX_DEPTH);
    OT_EXPECT(capped.routes[0] == 2 && capped.routes[OPTICS_UI_NAV_MAX_DEPTH - 1] == 30);

    optics_ui_release(ui);
}

int main(void) {
    test_reachable_routes();

    optics_ui *ui = nullptr;
    OT_EXPECT(optics_ui_create(nullptr, &ui) == OPTICS_GFX_OK);
    OT_EXPECT(ui != nullptr);

    uint32_t route = 0;

    /* Frame 1: initial entry, nothing to go back or forward to. */
    nav_frame_result f = nav_frame(ui, &route, nullptr, 0);
    OT_EXPECT(f.began);
    OT_EXPECT(route == 0);
    OT_EXPECT(!f.can_back && !f.can_forward);
    OT_EXPECT(!f.changed);

    const optics_ui_id page_row = f.focusable_id;
    OT_EXPECT(page_row != 0);

    /* Focus the page row, then push: the departing entry must remember it. */
    optics_ui_begin(ui, &IN0);
    OT_EXPECT(optics_ui_nav_begin(ui, &(optics_ui_nav_opts){
                                          .route_count = 4,
                                          .route = &route,
                                      }));
    optics_ui_set_focus(ui, page_row);
    OT_EXPECT(optics_ui_nav_push(ui, 1));
    optics_ui_nav_end(ui);
    optics_ui_test_end(ui);
    OT_EXPECT(route == 1);

    /* Back to 0: focus returns to the page row of route 0. */
    f = nav_frame(ui, &route, "back", 0);
    OT_EXPECT(f.back);
    OT_EXPECT(route == 0);
    OT_EXPECT(f.changed);
    OT_EXPECT(f.can_forward);
    OT_EXPECT(!f.can_back);
    OT_EXPECT(optics_ui_focused(ui, page_row));

    /* Forward to 1, then forward again must fail (end of history). */
    f = nav_frame(ui, &route, "forward", 0);
    OT_EXPECT(f.forward);
    OT_EXPECT(route == 1);
    f = nav_frame(ui, &route, "forward", 0);
    OT_EXPECT(!f.forward);
    OT_EXPECT(route == 1);

    /* Back, then push: the forward tail is truncated. */
    OT_EXPECT(nav_frame(ui, &route, "back", 0).back);
    OT_EXPECT(route == 0);
    f = nav_frame(ui, &route, "push", 2);
    OT_EXPECT(f.pushed);
    OT_EXPECT(route == 2);
    f = nav_frame(ui, &route, "forward", 0);
    OT_EXPECT(!f.forward);
    OT_EXPECT(!f.can_forward);

    /* Out-of-range routes are refused and change nothing. */
    f = nav_frame(ui, &route, "push", 99);
    OT_EXPECT(!f.pushed);
    OT_EXPECT(route == 2);

    /* Replace swaps the current entry without growing history. After
     * back-to-0 then push-2 the history is [0, 2]; replacing 2 with 3 leaves
     * [0, 3], so back returns to 0. */
    f = nav_frame(ui, &route, "replace", 3);
    OT_EXPECT(f.replaced);
    OT_EXPECT(route == 3);
    OT_EXPECT(f.can_back);
    f = nav_frame(ui, &route, "back", 0);
    OT_EXPECT(f.back);
    OT_EXPECT(route == 0);

    /* Depth cap: pushing OPTICS_UI_NAV_MAX_DEPTH + 4 times stays bounded and
     * keeps the newest route; oldest entries are dropped. */
    for (uint32_t i = 0; i < OPTICS_UI_NAV_MAX_DEPTH + 4; ++i) {
        const uint32_t target = i % 4;
        f = nav_frame(ui, &route, "push", target);
        OT_EXPECT(f.pushed);
    }
    for (uint32_t i = 0; i < OPTICS_UI_NAV_MAX_DEPTH; ++i)
        OT_EXPECT(nav_frame(ui, &route, "back", 0).back == (i + 1 < OPTICS_UI_NAV_MAX_DEPTH));

    /* A host-written route between frames is adopted as a replace. */
    f = nav_frame(ui, &route, nullptr, 0);
    OT_EXPECT(f.began);
    route = 3;
    f = nav_frame(ui, &route, nullptr, 0);
    OT_EXPECT(route == 3);
    OT_EXPECT(f.changed);

    /* Replace leaves nothing behind: the replaced page's focus is not carried
     * onto the new page. */
    f = nav_frame(ui, &route, nullptr, 0);
    optics_ui_set_focus(ui, f.focusable_id);
    f = nav_frame(ui, &route, "replace", 2);
    OT_EXPECT(f.replaced);
    OT_EXPECT(!optics_ui_focused(ui, f.focusable_id));

    /* Nested scopes: closing the inner scope hands commands back to the
     * outer one instead of disabling navigation for the rest of the build. */
    {
        uint32_t outer_route = 0;
        uint32_t inner_route = 0;
        optics_ui_begin(ui, &IN0);
        OT_EXPECT(optics_ui_nav_begin(
            ui, &(optics_ui_nav_opts){.id = "outer", .route_count = 4, .route = &outer_route}));
        OT_EXPECT(optics_ui_nav_begin(
            ui, &(optics_ui_nav_opts){.id = "inner", .route_count = 2, .route = &inner_route}));
        OT_EXPECT(optics_ui_nav_push(ui, 1));
        optics_ui_nav_end(ui);
        OT_EXPECT(optics_ui_nav_push(ui, 3));
        optics_ui_nav_end(ui);
        optics_ui_test_end(ui);
        OT_EXPECT(inner_route == 1);
        OT_EXPECT(outer_route == 3);
        /* Outside every scope the commands refuse. */
        OT_EXPECT(!optics_ui_nav_push(ui, 0));
    }

    /* Damage is the page rect, never the viewport: a route swap in a fixed
     * layout must not report the whole 400x300 surface. */
    route = 1;
    optics_ui_begin(ui, &IN0);
    OT_EXPECT(optics_ui_nav_begin(ui, &(optics_ui_nav_opts){
                                          .route_count = 4,
                                          .route = &route,
                                      }));
    optics_ui_selectable(ui, &(optics_ui_selectable_opts){.label = "page body"});
    optics_ui_nav_end(ui);
    optics_ui_end(ui);
    optics_gfx_rect rects[OPTICS_UI_DAMAGE_RECTS_CAPACITY];
    uint32_t count = optics_ui_damage_rects(
        ui, &(optics_ui_damage_opts){.rects = rects, .capacity = OPTICS_UI_DAMAGE_RECTS_CAPACITY});
    for (uint32_t i = 0; i < count; ++i) {
        OT_EXPECT(rects[i].w <= 400.0f && rects[i].h <= 300.0f);
        OT_EXPECT(!(rects[i].w == 400.0f && rects[i].h == 300.0f));
    }
    optics_ui_test_end(ui);

    /* A route change announces the new page title, politely. */
    {
        char text[64];
        optics_ui_announcement_priority prio = OPTICS_UI_ANNOUNCEMENT_ASSERTIVE;
        /* Drain everything the earlier navigation queued. */
        while (optics_ui_take_announcement(
            ui, &(optics_ui_take_announcement_opts){.out = text, .capacity = sizeof text}))
            ;
        /* Ensure the next push changes the route. */
        if (route == 1)
            OT_EXPECT(nav_frame(ui, &route, "push", 2).pushed);
        else
            OT_EXPECT(nav_frame(ui, &route, "push", 1).pushed);
        OT_EXPECT(optics_ui_take_announcement(
            ui, &(optics_ui_take_announcement_opts){
                    .out = text, .capacity = sizeof text, .out_priority = &prio}));
        OT_EXPECT(strcmp(text, route == 1 ? "Page 1" : "Page 2") == 0);
        OT_EXPECT(prio == OPTICS_UI_ANNOUNCEMENT_POLITE);
    }

    optics_ui_release(ui);
    return OT_REPORT();
}
