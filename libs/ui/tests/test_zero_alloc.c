/* test_zero_alloc.c — the frame walk never touches the heap.
 *
 * Invariant (docs/dev/standards/architecture.md#steady-state-ui-allocation): a steady-state frame —
 * the same widgets as the frame before, whatever the input — runs optics_ui_begin
 * through optics_ui_end on the per-frame arena alone and never calls libc malloc /
 * calloc / realloc / free. A comment cannot hold that line; this test does,
 * by interposing the allocator for the whole process and counting every call
 * made while a frame is open.
 *
 * Structural change is outside the invariant and outside the measured window:
 * a node entering or leaving the tree, and the node store resizing, use the
 * persistent allocator. The warm-up therefore runs past font loading, cache
 * fill and the store's one-off shrink dwell before counting starts.
 *
 * glibc-only: the wrappers forward to __libc_*. Other libcs skip the test.
 */

#include "../src/internal.h"
#include "optics_test.h"
#include "ui_test.h"
#include <optics/ui.h>
#include <optics/ui/devtools.h>
#include <optics/ui/patterns.h>

#include <stdatomic.h>
#include <stddef.h>
#include <string.h>

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define OT_HAS_ASAN 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__)
#define OT_HAS_ASAN 1
#endif

#if defined(__GLIBC__) && !defined(OT_HAS_ASAN)

extern void *__libc_malloc(size_t);
extern void *__libc_calloc(size_t, size_t);
extern void *__libc_realloc(void *, size_t);
extern void __libc_free(void *);

static atomic_bool g_counting;
static atomic_uint g_allocs, g_frees;

void *malloc(size_t n) {
    if (atomic_load(&g_counting))
        atomic_fetch_add(&g_allocs, 1);
    return __libc_malloc(n);
}
void *calloc(size_t n, size_t m) {
    if (atomic_load(&g_counting))
        atomic_fetch_add(&g_allocs, 1);
    return __libc_calloc(n, m);
}
void *realloc(void *p, size_t n) {
    if (atomic_load(&g_counting))
        atomic_fetch_add(&g_allocs, 1);
    return __libc_realloc(p, n);
}
void free(void *p) {
    if (p && atomic_load(&g_counting))
        atomic_fetch_add(&g_frees, 1);
    __libc_free(p);
}

typedef struct state {
    bool check;
    float volume;
    int clicks;
    optics_gfx_rect ok_rect;         /* where the Apply button was laid out last frame */
    optics_gfx_display_list *canvas; /* host-recorded viewport content (ADR-0181) */
    uint32_t nav_route;              /* nav stack in-out route (ADR-0188) */
    uint32_t nav_frame;
    uint32_t nav_bad_reports; /* frames whose reachable set was not the history */
} state;

/* ADR-0195: DevTools (static Elements panel) is part of the measured scene.
 * Its widgets must be as allocation-free in steady state as the application's. */
static char g_note[256] =
    "A note long enough that a narrow field must wrap it across several visual "
    "lines, which exercises the paragraph cache on every measured frame.";

static optics_ui_devtools_state g_devtools = {
    .open = true,
    .panel = OPTICS_UI_DEVTOOLS_ELEMENTS,
};

static void build(optics_ui *ui, state *st) {
    optics_ui_column_begin(ui, &(optics_ui_layout_opts){.box = {.id = "root"},
                                                        .gap = 8,
                                                        .padding = optics_ui_insets_all(12)});
    (void)optics_ui_label(ui, &(optics_ui_label_opts){.box = {.id = "title"}, .text = "Settings"});
    /* Steady-state memoized subtree: proves cache-hit replay makes zero heap
     * allocations across all 600 measured frames. */
    if (optics_ui_memo_begin(ui, &(optics_ui_memo_opts){.id = "memo_panel", .version = 1})) {
        (void)optics_ui_label(
            ui, &(optics_ui_label_opts){.box = {.id = "memo_lbl"}, .text = "Cached Summary"});
        optics_ui_memo_end(ui);
    }
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.box = {.id = "row"}, .gap = 8});
    const optics_ui_response ok = optics_ui_button(
        ui, &(optics_ui_button_opts){.box = {.id = "ok", .tooltip = "Apply pending settings"},
                                     .label = "Apply"});
    st->ok_rect = ok.rect;
    if (ok.clicked)
        st->clicks++;
    (void)optics_ui_button(
        ui, &(optics_ui_button_opts){.box = {.id = "cancel", .tooltip = "Discard edits"},
                                     .label = "Cancel"});
    optics_ui_row_end(ui);
    (void)optics_ui_checkbox(
        ui,
        &(optics_ui_checkbox_opts){.box = {.id = "chk"}, .label = "Enabled", .value = &st->check});
    (void)optics_ui_slider(
        ui, &(optics_ui_slider_opts){
                .box = {.id = "vol"}, .label = "Volume", .value = &st->volume, .min = 0, .max = 1});
    /* ADR-0180/0181 paths: a shadowed, bottom-edged card holding a label a
     * flex parent shrinks (post-layout ellipsis fit, arena-only) and a
     * viewport whose display list enters the frame reference ledger
     * (a refcount, never a heap allocation). */
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){
                                .box = {.id = "card", .width = 220},
                                .padding = optics_ui_insets_xy(10, 6),
                                .bg = 0xff202020u,
                                .border = 0xff505050u,
                                .border_width = 1,
                                .border_edges = OPTICS_UI_EDGE_BOTTOM,
                                .shadow = {.offset_y = 2, .blur = 8, .color = 0x40000000u},
                            });
    (void)optics_ui_label(ui, &(optics_ui_label_opts){
                                  .box = {.id = "path", .flex = 1},
                                  .text = "/a/rather/deep/directory/structure/with/a/long/name.txt",
                                  .overflow = OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS,
                              });
    (void)optics_ui_viewport(
        ui, &(optics_ui_viewport_opts){.box = {.id = "preview", .width = 48, .height = 24},
                                       .list = st->canvas,
                                       .revision = 1});
    optics_ui_row_end(ui);
    /* ADR-0186 steady state: a justified, wrapped label and a soft-wrapped
     * multiline edit both hit the paragraph cache; neither may allocate. */
    (void)optics_ui_label(ui, &(optics_ui_label_opts){
                                  .box = {.id = "justified", .max_width = 180},
                                  .text = "alpha beta gamma delta epsilon zeta eta theta iota",
                                  .wrap = true,
                                  .justify = true,
                              });
    /* ADR-0204: a wrapped label with styled spans (bold, code chip, accent)
     * reaches the same paragraph cache; its steady state allocates nothing. */
    static const char rich_text[] = "Run cargo test before you ship the change";
    static const optics_ui_text_span rich_spans[] = {
        {.byte_end = 4},
        {.byte_end = 14, .family = OPTICS_UI_TEXT_FAMILY_MONO, .background = 0x20000000u},
        {.byte_end = 26, .strikethrough = true},
        {.byte_end = 30, .weight = 700.0f, .color = 0xFF3366FFu, .interactive = true},
        {.byte_end = sizeof rich_text - 1},
    };
    uint32_t rich_hovered = UINT32_MAX;
    uint32_t rich_clicked = UINT32_MAX;
    (void)optics_ui_label(ui, &(optics_ui_label_opts){.box = {.id = "rich", .max_width = 160},
                                                      .text = rich_text,
                                                      .wrap = true,
                                                      .spans = rich_spans,
                                                      .span_count = 5,
                                                      .line_gap = 6.0f,
                                                      .out_hovered_span = &rich_hovered,
                                                      .out_clicked_span = &rich_clicked});
    optics_ui_column_begin(ui,
                           &(optics_ui_layout_opts){.box = {.id = "narrow_reflow", .width = 120}});
    (void)optics_ui_label(ui,
                          &(optics_ui_label_opts){.box = {.id = "rich_reflow", .max_width = 300},
                                                  .text = rich_text,
                                                  .wrap = true,
                                                  .spans = rich_spans,
                                                  .span_count = 5,
                                                  .line_gap = 4.0f});
    (void)optics_ui_image(ui, &(optics_ui_image_opts){.box = {.id = "img_fit"},
                                                      .width = 48.0f,
                                                      .height = 32.0f,
                                                      .fit = OPTICS_UI_IMAGE_CONTAIN});
    optics_ui_column_end(ui);
    static const optics_ui_combobox_item combo_items[2] = {{.label = "One"}, {.label = "Two"}};
    static int32_t combo_choice = 0;
    /* Indented past the synthetic pointer's x=40 so the click walk never opens
     * the popup: this scene measures the steady state, and opening a popup is a
     * structural change (new nodes) by design. */
    optics_ui_row_begin(ui, &(optics_ui_layout_opts){.box = {.id = "combo_row"}, .gap = 8});
    (void)optics_ui_label(ui, &(optics_ui_label_opts){.text = "Density", .box = {.width = 96}});
    (void)optics_ui_combobox(ui, &(optics_ui_combobox_opts){
                                     .id = "combo",
                                     .items = combo_items,
                                     .item_count = 2,
                                     .selected = &combo_choice,
                                     .box = {.width = 120.0f},
                                 });
    optics_ui_row_end(ui);
    (void)optics_ui_progress(ui, &(optics_ui_progress_opts){
                                     .box = {.id = "bar", .width = 140.0f},
                                     .value = 0.5f,
                                 });
    (void)optics_ui_progress(ui, &(optics_ui_progress_opts){
                                     .box = {.id = "busy", .width = 140.0f},
                                     .indeterminate = true,
                                 });
    if (ui->input.preedit_utf8[0])
        optics_ui_set_focus(ui, optics_ui_current_id(ui, "note"));
    (void)optics_ui_textedit(ui, &(optics_ui_textedit_opts){
                                     .box = {.id = "note", .width = 180, .height = 88},
                                     .buf = g_note,
                                     .cap = sizeof g_note,
                                     .multiline = true,
                                 });
    /* ADR-0188/0198: the list is a nav page. Navigating is not a structural
     * change when every route builds the same widgets, so it must stay off
     * the heap: three pushes build a [0,1,2,3] history, then frames alternate
     * back() with a push that truncates the forward tail (3 <-> 4), so the
     * reachable set nav_end reports changes every other frame. */
    optics_ui_nav_reachable reachable = {};
    if (optics_ui_nav_begin(ui, &(optics_ui_nav_opts){.id = "pages",
                                                      .route_count = 5,
                                                      .route = &st->nav_route,
                                                      .out_reachable = &reachable})) {
        const uint32_t f = st->nav_frame++;
        if (f < 3)
            (void)optics_ui_nav_push(ui, f + 1);
        else if (f % 2)
            (void)optics_ui_nav_back(ui);
        else
            (void)optics_ui_nav_push(ui, f % 4 ? 3 : 4); /* from 2: drops the other */
        for (int i = 0; i < 24; i++) {
            optics_ui_push_id_int(ui, i);
            (void)optics_ui_label(
                ui, &(optics_ui_label_opts){.box = {.id = "item"}, .text = "List entry"});
            optics_ui_pop_id(ui);
        }
        optics_ui_nav_end(ui);
        /* Past warm-up the history is always [0,1,2,3] or [0,1,2,4]. */
        if (f >= 3 && !(reachable.count == 4 && reachable.routes[0] == 0 &&
                        reachable.routes[2] == 2 && reachable.routes[3] >= 3))
            st->nav_bad_reports++;
    }
    optics_ui_column_end(ui);

    (void)optics_ui_devtools(ui, &(optics_ui_devtools_opts){
                                     .state = &g_devtools,
                                 });
}

static optics_ui_input input_for(int frame, const state *st) {
    optics_ui_input in = {.display_size = {480, 800}, .dt_seconds = 1.0f / 60.0f};
    /* Step the pointer down the column, holding still for one six-frame click
     * cycle at each stop, so hover, press, release, focus and animation paths
     * all run under the counter. */
    in.cursor = (optics_gfx_point){40.0f, 16.0f + (float)((frame / 6) % 40) * 12.0f};
    /* Every other cycle lands on the Apply button, so a full click completes. */
    if ((frame / 6) % 2 == 0 && st->ok_rect.w > 0.0f)
        in.cursor = (optics_gfx_point){st->ok_rect.x + st->ok_rect.w * 0.5f,
                                       st->ok_rect.y + st->ok_rect.h * 0.5f};
    /* Exercise the delayed tooltip repeatedly during warmup and measurement. */
    if (frame % 120 < 40 && st->ok_rect.w > 0) {
        in.cursor = (optics_gfx_point){st->ok_rect.x + 4, st->ok_rect.y + 4};
        return in;
    }
    if (frame % 120 >= 108) {
        strcpy(in.preedit_utf8, "中abc文");
        in.preedit_cursor = 5;
        in.preedit_sel_lo = 3;
        in.preedit_sel_hi = 6;
        return in;
    }
    const int phase = frame % 6;
    in.mouse_down[OPTICS_UI_MOUSE_LEFT] = phase == 2 || phase == 3;
    in.mouse_pressed[OPTICS_UI_MOUSE_LEFT] = phase == 2;
    in.mouse_released[OPTICS_UI_MOUSE_LEFT] = phase == 4;
    return in;
}

int main(void) {
    optics_ui *ui = nullptr;
    OT_REQUIRE(optics_ui_create(&(optics_ui_desc){}, &ui) == OPTICS_GFX_OK);
    state st = {.volume = 0.5f};
    {
        optics_gfx_encoder *enc = nullptr;
        OT_REQUIRE(optics_gfx_encoder_create(&(optics_gfx_encoder_desc){}, &enc) == OPTICS_GFX_OK);
        optics_gfx_geometry g = optics_gfx_geom_rect((optics_gfx_rect){0, 0, 48, 24});
        optics_gfx_brush b = optics_gfx_brush_solid(0xff3080f0u);
        optics_gfx_encoder_draw_geometry(
            enc, &(optics_gfx_encoder_draw_geometry_opts){.geom = &g, .brush = &b});
        OT_REQUIRE(optics_gfx_encoder_finish(enc, &st.canvas) == OPTICS_GFX_OK);
        optics_gfx_encoder_destroy(enc);
    }

    bool saw_tooltip = false, saw_preedit = false;
    enum { WARMUP = 700, MEASURED = 600 };
    for (int f = 0; f < WARMUP + MEASURED; f++) {
        const optics_ui_input in = input_for(f, &st);
        const bool measured = f >= WARMUP;

        atomic_store(&g_counting, measured);
        optics_ui_begin(ui, &in);
        build(ui, &st);
        optics_ui_end(ui);
        atomic_store(&g_counting, false);
        saw_preedit |= measured && in.preedit_utf8[0] && ui->text_context.utf8 == g_note;
        saw_tooltip |= measured && ui->tooltip.node != nullptr;

        OT_EXPECT(optics_ui_test_overflow(ui) == 0);

        /* Publication is not the frame walk: a snapshot owns its captured
         * visuals and may allocate. It still has to happen, because input
         * hit-tests against the activated snapshot's geometry. */
        optics_ui_scene_snapshot *snapshot = nullptr;
        if (optics_ui_snapshot_create(ui, &snapshot) == OPTICS_GFX_OK)
            OT_EXPECT(optics_ui_snapshot_activate(ui, snapshot) == OPTICS_GFX_OK);
        optics_ui_snapshot_release(snapshot);
    }

    OT_EXPECT(saw_tooltip);
    OT_EXPECT(saw_preedit);
    OT_EXPECT(st.clicks > 0);                     /* the interaction paths really ran */
    OT_EXPECT(st.nav_frame == WARMUP + MEASURED); /* so did navigation, every frame */
    OT_EXPECT(st.nav_bad_reports == 0);
    OT_EXPECT(atomic_load(&g_allocs) == 0);
    OT_EXPECT(atomic_load(&g_frees) == 0);
    if (atomic_load(&g_allocs) || atomic_load(&g_frees))
        fprintf(stderr, "frame walk heap traffic over %d frames: %u allocations, %u frees\n",
                MEASURED, atomic_load(&g_allocs), atomic_load(&g_frees));

    optics_ui_release(ui);
    optics_gfx_display_list_release(st.canvas);
    return OT_REPORT();
}

#else

int main(void) {
#if defined(OT_HAS_ASAN)
    OT_SKIP("ASan owns the allocator hooks");
#else
    OT_SKIP("allocator interposition needs glibc");
#endif
}

#endif
