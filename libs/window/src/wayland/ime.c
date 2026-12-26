/* Wayland text-input-v3 session, compositor batches and per-frame caret updates. */
#include "wayland/internal.h"

/* Clamp a text-input-v3 byte offset (-1 = none) into [0, len]. */
static uint32_t clamp_preedit_off(int32_t off, uint32_t len) {
    if (off < 0)
        return 0;
    return (uint32_t)off > len ? len : (uint32_t)off;
}

static void wp_emit_preedit(wp_platform *pl, const char *utf8, int32_t cursor_begin,
                            int32_t cursor_end) {
    char clipped[OPTICS_WINDOW_PREEDIT_MAX];
    optics_window_utf8_copy(clipped, sizeof clipped, utf8);
    uint32_t plen = (uint32_t)strlen(clipped);
    uint32_t lo = clamp_preedit_off(cursor_begin, plen);
    uint32_t hi = cursor_end >= 0 ? clamp_preedit_off(cursor_end, plen) : lo;
    if (hi < lo)
        hi = lo;
    optics_window_emit_preedit(&pl->acc, (optics_window_event_preedit){
                                             .utf8 = clipped,
                                             .cursor = lo,
                                             .sel_lo = lo,
                                             .sel_hi = hi,
                                         });
}

static bool wp_emit_ime_delete(wp_platform *pl, uint32_t before, uint32_t after) {
    optics_window_event ev = {.type = OPTICS_WINDOW_EVENT_IME_DELETE,
                              .ime_delete = {.before = before, .after = after}};
    if (!optics_window__event_seam_emit(&ev)) {
        pl->ime.pending.delete_before = pl->ime.pending.delete_after = 0;
        return false;
    }
    pl->ime.pending.delete_before = ev.ime_delete.before;
    pl->ime.pending.delete_after = ev.ime_delete.after;
    pl->ime.pending.has_delete = true;
    return true;
}

/* -- IM session state ----------------------------------------------
 * The text-input-v3 object is enabled exactly while the window has
 * keyboard focus AND a ui text widget is focused, re-evaluated once per
 * frame after optics_ui_end (wp_ime_update). kb_enter/kb_leave only track the
 * window-level focus; the per-frame evaluation owns enable/disable. */

/* Drop every piece of pending composition state: the double-buffered IME
 * batch and the accumulator's preedit. Called when the IM session ends
 * (kb_leave, ti_leave, per-widget blur) so an abandoned composition never
 * renders after focus loss. */
static void im_clear_pending(wp_platform *pl) {
    memset(&pl->ime.pending, 0, sizeof pl->ime.pending);
    pl->acc.preedit[0] = '\0';
    pl->acc.preedit_cursor = 0;
    pl->acc.preedit_sel_lo = pl->acc.preedit_sel_hi = 0;
}

/* End the IM session: disable + commit, drop pending composition state,
 * and reset the surrounding-text memento (the compositor forgets it on
 * disable, so the next enable must re-report even for identical text). */
static void im_deactivate(wp_platform *pl) {
    if (pl->ime.input) {
        zwp_text_input_v3_disable(pl->ime.input);
        zwp_text_input_v3_commit(pl->ime.input);
    }
    pl->ime.active = false;
    im_clear_pending(pl);
    free(pl->ime.surr);
    pl->ime.surr = nullptr;
    pl->ime.surr_len = 0;
    pl->ime.surr_cursor = 0;
    pl->ime.cursor_valid = false;
}

/* Report the widget's text + caret as the IME surrounding text, but only
 * when it changed since the last report (the memento compare is the shared
 * platform_text helper). Returns true when set_surrounding_text was sent;
 * the caller then folds the commit into its own (enable transition or
 * steady-state update). */
static bool im_report_surrounding(wp_platform *pl, const optics_window_text_context *ctx) {
    if (!optics_window_text_memento_update(&pl->ime.surr, &pl->ime.surr_len, &pl->ime.surr_cursor,
                                           ctx->utf8, ctx->len, ctx->cursor))
        return false;
    zwp_text_input_v3_set_surrounding_text(pl->ime.input, ctx->utf8, (int32_t)ctx->cursor,
                                           (int32_t)ctx->cursor);
    return true;
}

/* ------------------------------------------------------------------ */
/*  zwp_text_input_v3 listener (IME)                                  */
/* ------------------------------------------------------------------ */

static void ti_enter(void *data, struct zwp_text_input_v3 *ti, struct wl_surface *surface) {
    wp_platform *pl = data;
    (void)ti;
    pl->ime.surface = surface;
}

static void ti_leave(void *data, struct zwp_text_input_v3 *ti, struct wl_surface *surface) {
    wp_platform *pl = data;
    (void)ti;
    (void)surface;
    pl->ime.surface = nullptr;
    /* The compositor's text-input focus left our surface: drop any pending
     * composition so an abandoned preedit never renders afterwards. */
    im_clear_pending(pl);
}

static void ti_preedit(void *data, struct zwp_text_input_v3 *ti, const char *text,
                       int32_t cursor_begin, int32_t cursor_end) {
    wp_platform *pl = data;
    (void)ti;
    /* boundary-aware copy: a raw byte cap could split a multi-byte sequence
     * at the buffer edge and hand ui invalid UTF-8. */
    optics_window_utf8_copy(pl->ime.pending.preedit, sizeof pl->ime.pending.preedit, text);
    pl->ime.pending.preedit_cursor_begin = cursor_begin;
    pl->ime.pending.preedit_cursor_end = cursor_end; /* active clause (ui underline) */
    pl->ime.pending.has_preedit = true;
}

static void ti_commit(void *data, struct zwp_text_input_v3 *ti, const char *text) {
    wp_platform *pl = data;
    (void)ti;
    optics_window_utf8_copy(pl->ime.pending.commit, sizeof pl->ime.pending.commit, text);
    pl->ime.pending.has_commit = true;
}

static void ti_delete_surrounding(void *data, struct zwp_text_input_v3 *ti, uint32_t before,
                                  uint32_t after) {
    wp_platform *pl = data;
    (void)ti;
    pl->ime.pending.delete_before = before;
    pl->ime.pending.delete_after = after;
    pl->ime.pending.has_delete = true;
}

static void ti_done(void *data, struct zwp_text_input_v3 *ti, uint32_t serial) {
    wp_platform *pl = data;
    (void)ti;
    (void)serial;

    /* Apply pending IME state in the order specified by the protocol:
     * 1. Delete surrounding text
     * 2. Insert commit string
     * 3. Set preedit string
     *
     * The actual deletion is performed by ui when it sees the
     * ime_delete_before / ime_delete_after fields in optics_window_input — we just
     * forward the request through wp_ime_drain. */
    if (pl->ime.pending.has_delete)
        (void)wp_emit_ime_delete(pl, pl->ime.pending.delete_before, pl->ime.pending.delete_after);

    if (pl->ime.pending.has_commit && pl->ime.pending.commit[0]) {
        /* Boundary-aware append: an over-long commit is clipped on a
         * code-point boundary instead of being dropped wholesale (old
         * behaviour) or split mid-sequence. */
        optics_window_emit_text(&pl->acc, pl->ime.pending.commit, strlen(pl->ime.pending.commit));
        pl->ime.pending.commit[0] = '\0';
    }

    if (pl->ime.pending.has_preedit)
        wp_emit_preedit(pl, pl->ime.pending.preedit, pl->ime.pending.preedit_cursor_begin,
                        pl->ime.pending.preedit_cursor_end);

    pl->ime.pending.has_commit = false;
    pl->ime.pending.has_preedit = false;
    /* NOTE: delete_before/delete_after are NOT cleared here — wp_ime_drain
     * consumes them when it assembles optics_window_input, then clears. This is so
     * a ti_done arriving between frames still delivers the delete request
     * to ui on the next frame. */
}

/* The interface is bound at v1, so the v2-only events below never arrive
 * today. They are still filled in: libwayland aborts the process when any
 * event hits a NULL listener slot, so raising the bind version later must not
 * be the difference between working IME and a crash. */
static void ti_action(void *data, struct zwp_text_input_v3 *ti, uint32_t action, uint32_t serial) {
    (void)data;
    (void)ti;
    (void)action;
    (void)serial;
}

static void ti_language(void *data, struct zwp_text_input_v3 *ti, const char *language) {
    (void)data;
    (void)ti;
    (void)language;
}

static void ti_preedit_hint(void *data, struct zwp_text_input_v3 *ti, uint32_t start, uint32_t end,
                            uint32_t hint) {
    (void)data;
    (void)ti;
    (void)start;
    (void)end;
    (void)hint;
}

static const struct zwp_text_input_v3_listener text_input_listener = {
    .enter = ti_enter,
    .leave = ti_leave,
    .preedit_string = ti_preedit,
    .commit_string = ti_commit,
    .delete_surrounding_text = ti_delete_surrounding,
    .done = ti_done,
    .action = ti_action,
    .language = ti_language,
    .preedit_hint = ti_preedit_hint,
};

/* The text input is per-seat; create it lazily so a seat arriving after
 * startup (or returning after a hot-unplug) gets one too. */
void wp_ime_attach(wp_platform *pl) {
    if (pl->ime.input || !pl->ime.manager || !pl->seat)
        return;
    pl->ime.input = zwp_text_input_manager_v3_get_text_input(pl->ime.manager, pl->seat);
    if (pl->ime.input)
        zwp_text_input_v3_add_listener(pl->ime.input, &text_input_listener, pl);
}

/* ------------------------------------------------------------------ */
/*  Per-frame IM evaluation (text-input-v3)                              */
/* ------------------------------------------------------------------ */

/* Once per frame after optics_ui_end: keep the text input enabled exactly while
 * the window has keyboard focus AND a ui text widget is focused, report
 * the widget's surrounding text when it changes, and position the IME
 * candidate window at the caret.
 *
 * Why per-frame: the wl_keyboard enter arrives before any frame has
 * rendered, so at enter time we cannot know whether a text widget holds
 * ui focus; and ui-side focus changes (Tab traversal, click) never
 * produce Wayland events at all. optics_ui_text_context_get() is the one
 * authoritative signal, refreshed by the focused text widget every frame,
 * so this evaluation owns enable/disable outright — kb_enter/kb_leave only
 * track the window-level focus that gates it. Transitions alone issue
 * protocol requests; steady state sends nothing (surrounding text goes out
 * only on content/cursor change, via the memento compare). */
void wp_ime_update(wp_platform *pl) {
    if (!pl->ime.input || !pl->ui)
        return;

    const optics_window_text_context ctx = pl->ui_frame.text;
    bool want = pl->kb_focused && ctx.utf8 != nullptr;
    if (want != pl->ime.active) {
        if (want) {
            zwp_text_input_v3_enable(pl->ime.input);
            zwp_text_input_v3_set_content_type(pl->ime.input,
                                               ctx.multiline
                                                   ? ZWP_TEXT_INPUT_V3_CONTENT_HINT_MULTILINE
                                                   : ZWP_TEXT_INPUT_V3_CONTENT_HINT_NONE,
                                               ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_NORMAL);
            im_report_surrounding(pl, &ctx); /* fresh session: always reports */
            zwp_text_input_v3_commit(pl->ime.input);
            pl->ime.active = true;
        } else {
            im_deactivate(pl);
        }
    } else if (want) {
        /* Steady state: report surrounding text only when it changed. */
        if (im_report_surrounding(pl, &ctx))
            zwp_text_input_v3_commit(pl->ime.input);
    }

    /* Candidate window follows the caret — only send when the integer
     * rectangle changed so steady-state frames do not spam protocol commits. */
    if (pl->ime.active && pl->ime.surface) {
        optics_gfx_rect caret = ctx.caret;
        if (caret.w > 0.0f) {
            int32_t cx = (int32_t)caret.x;
            int32_t cy = (int32_t)caret.y;
            int32_t cw = (int32_t)caret.w;
            int32_t ch = (int32_t)caret.h;
            if (!pl->ime.cursor_valid || cx != pl->ime.cursor_x || cy != pl->ime.cursor_y ||
                cw != pl->ime.cursor_w || ch != pl->ime.cursor_h) {
                pl->ime.cursor_x = cx;
                pl->ime.cursor_y = cy;
                pl->ime.cursor_w = cw;
                pl->ime.cursor_h = ch;
                pl->ime.cursor_valid = true;
                zwp_text_input_v3_set_cursor_rectangle(pl->ime.input, cx, cy, cw, ch);
                zwp_text_input_v3_commit(pl->ime.input);
            }
        }
    }
}

void wp_ime_lost_focus(wp_platform *pl) {
    if (pl->ime.active)
        im_deactivate(pl);
    else
        im_clear_pending(pl);
}

void wp_ime_drain(wp_platform *pl, optics_window_input *in) {
    /* Forward IME delete_surrounding (text-input-v3). ui consumes it
     * in textfield/textarea to honour compositor corrections (e.g. when
     * an IME replaces "teh" -> "the", it asks us to delete "teh" first). */
    if (pl->ime.pending.delete_before || pl->ime.pending.delete_after) {
        in->ime_delete_before = pl->ime.pending.delete_before;
        in->ime_delete_after = pl->ime.pending.delete_after;
    }
    pl->ime.pending.delete_before = pl->ime.pending.delete_after = 0;
    pl->ime.pending.has_delete = false;
}

/* Hot unplug and final shutdown both retire this seat's protocol object.
 * The manager remains usable when a replacement seat appears. */
void wp_ime_detach(wp_platform *pl) {
    if (pl->ime.input)
        zwp_text_input_v3_destroy(pl->ime.input);
    free(pl->ime.surr);
    pl->ime = (wp_ime_state){.manager = pl->ime.manager};
}
