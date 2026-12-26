/* Single-line and multi-line editors share the same widget (ADR-0082). */
#include "../../input/input.h"
#include "../../internal.h"
#include "../../style/style.h"
#include "../../text/seam.h"
#include "textedit.h"
#include <string.h>

#define OPTICS_UI_TEXTEDIT_LINE_HEIGHT 1.4f

/* The host can replace a buffer between frames or set a caret in the
 * middle of a UTF-8 sequence. Only edit at boundaries of the current text. */
static uint32_t clamp_boundary(const char *buf, size_t len, uint32_t pos) {
    if (pos >= len)
        return (uint32_t)len;
    while (pos && ((unsigned char)buf[pos] & 0xc0) == 0x80)
        --pos;
    return pos;
}

optics_ui_response optics_ui_textedit(optics_ui *ui, const optics_ui_textedit_opts *opts) {
    optics_ui_textedit_opts default_opts = {};
    if (!opts)
        opts = &default_opts;
    if (opts->password && opts->multiline) {
        default_opts = *opts;
        default_opts.multiline = false;
        opts = &default_opts;
    }

    optics_ui__apply_box(ui, opts->box);
    const optics_ui_theme *t = &ui->theme;
    bool disabled = ui->next_disabled;
    for (optics_ui_node *parent = optics_ui__open_container(ui); parent; parent = parent->parent)
        disabled = disabled || parent->box_disabled;
    bool error = ui->next_error || opts->box.error;
    ui->next_disabled = false;
    ui->next_error = false;
    ui->next_placeholder = nullptr;
    optics_ui_style eff = optics_ui__style_effective(ui);
    float font_size = optics_ui__style_font_size(ui, &eff, t);
    float padding = optics_ui__style_padding(&eff, t);

    optics_ui_id id = optics_ui__gen_id(ui, opts->box.id, nullptr, "textedit");
    optics_ui_node *n = optics_ui__store_touch(ui, id);
    if (!n)
        return (optics_ui_response){};
    optics_ui__link_child(ui, n);
    optics_ui__node_box(ui, n, &opts->box);
    n->is_container = false;

    char *buf = opts->cap ? opts->buf : nullptr;
    size_t buf_cap = opts->cap;
    bool multiline = opts->multiline;

    optics_ui_textedit_state *ts = optics_ui_node_state(n, sizeof *ts, nullptr);
    if (!ts)
        return (optics_ui_response){};

    if (buf && buf_cap > 0)
        buf[buf_cap - 1] = '\0';
    size_t len = buf ? strlen(buf) : 0;
    ts->model.cursor = clamp_boundary(buf, len, ts->model.cursor);
    if (ts->model.sel_anchor != UINT32_MAX)
        ts->model.sel_anchor = clamp_boundary(buf, len, ts->model.sel_anchor);
    ts->sel_pivot_lo = clamp_boundary(buf, len, ts->sel_pivot_lo);
    ts->sel_pivot_hi = clamp_boundary(buf, len, ts->sel_pivot_hi);
    /* History offsets belong to the last edited value. A host can replace
     * the bytes in place, including with different UTF-8 boundaries. */
    if (opts->password) {
        if (!ts->was_password)
            memset(&ts->model.undo, 0, sizeof ts->model.undo);
        ts->history_hash = 0;
    } else if (ts->model.undo.count && ts->history_hash != optics_ui__hash(buf, len, 0)) {
        memset(&ts->model.undo, 0, sizeof ts->model.undo);
    }
    ts->was_password = opts->password;

    optics_ui_text_metrics fm = optics_ui__text_measure(ui, "Ag", font_size, 0.0f);
    float line_h = fm.height > 0.0f ? fm.height : font_size;
    float line_height = line_h * OPTICS_UI_TEXTEDIT_LINE_HEIGHT;

    optics_ui_response r = optics_ui__interact(ui, n, true, true, disabled);

    /* Text cursor hint on hover or drag */
    if (!disabled) {
        optics_ui__node_set_cursor(n, OPTICS_UI_CURSOR_TEXT);
        if (ts->drag != OPTICS_UI_EDIT_IDLE)
            optics_ui_set_cursor_hint(ui, OPTICS_UI_CURSOR_TEXT);
    }

    optics_ui_style_resolved rs = optics_ui__style_resolve(ui, &eff, t, r.state);

    optics_ui_textedit_frame frame = {
        .node = n,
        .opts = opts,
        .state = ts,
        .edit = {.model = &ts->model,
                 .bytes = buf,
                 .len = len,
                 .cap = buf_cap,
                 .password = opts->password},
        .response = r,
        .style = rs,
        .style_fields = eff.fields,
        .disabled = disabled,
        .error = error,
        .layout = {.metrics = fm,
                   .font_size = font_size,
                   .padding = padding,
                   .line_h = line_h,
                   .line_height = line_height},
    };
    optics_text_line scratch[32];
    optics_ui__textedit_measure(ui, &frame, scratch, sizeof scratch / sizeof *scratch);
    optics_ui__textedit_input(ui, &frame);
    if (frame.response.changed && ts->model.undo.count)
        ts->history_hash = optics_ui__hash(buf, frame.edit.len, 0);
    optics_ui__textedit_emit(ui, &frame);
    r = frame.response;

    uint32_t sem_flags = (r.focused ? OPTICS_UI_A11Y_FOCUSED : 0) |
                         (disabled ? OPTICS_UI_A11Y_DISABLED : 0) |
                         (opts->readonly ? OPTICS_UI_A11Y_READONLY : 0);
    optics_ui__node_semantics(ui, n, multiline ? OPTICS_UI_ROLE_TEXTAREA : OPTICS_UI_ROLE_TEXTFIELD,
                              opts->box.id, opts->password ? nullptr : buf, sem_flags);

    if (r.submitted) {
        optics_ui__feedback_replace(ui, n->id, OPTICS_UI_FEEDBACK_CLICK, OPTICS_UI_FEEDBACK_SUBMIT);
    } else if (r.clicked && !ui->input.mouse_released[OPTICS_UI_MOUSE_LEFT]) {
        /* Space / Return inside a text editor is text input, never a button click. */
        optics_ui__feedback_drop(ui, n->id, OPTICS_UI_FEEDBACK_CLICK);
    }
    ui->last_response = r;
    return r;
}

void optics_ui__text_scroll_resolve(optics_ui *ui) {
    if (!ui || !ui->text_scroll.node)
        return;
    const optics_gfx_rect solved = ui->text_scroll.node->final_rect;
    if (fabsf(solved.w - ui->text_scroll.w) > 0.5f || fabsf(solved.h - ui->text_scroll.h) > 0.5f)
        ui->anim_pending = true;
}

void optics_ui_textedit_set_caret(optics_ui *ui, const optics_ui_textedit_set_caret_opts *opts) {
    if (!ui || !opts || !opts->label)
        return;
    optics_ui_node *n = optics_ui_find(ui, optics_ui_current_id(ui, opts->label));
    if (!n)
        return;
    optics_ui_textedit_state *ts = optics_ui_node_state(n, sizeof *ts, nullptr);
    if (ts) {
        ts->model.cursor = opts->caret;
        sel_clear(&ts->model);
    }
}

bool optics_ui_textedit_get_caret(const optics_ui *ui,
                                  const optics_ui_textedit_get_caret_opts *opts) {
    if (!ui || !opts || !opts->label)
        return false;
    optics_ui_node *n = optics_ui_find((optics_ui *)ui, optics_ui_current_id(ui, opts->label));
    if (!n)
        return false;
    optics_ui_textedit_state *ts = optics_ui_node_state(n, sizeof *ts, nullptr);
    if (!ts)
        return false;
    if (opts->out_caret)
        *opts->out_caret = ts->model.cursor;
    return true;
}

void optics_ui_textedit_set_selection(optics_ui *ui,
                                      const optics_ui_textedit_set_selection_opts *opts) {
    if (!ui || !opts || !opts->label)
        return;
    optics_ui_node *n = optics_ui_find(ui, optics_ui_current_id(ui, opts->label));
    if (!n)
        return;
    optics_ui_textedit_state *ts = optics_ui_node_state(n, sizeof *ts, nullptr);
    if (ts) {
        ts->model.sel_anchor = opts->sel_start;
        ts->model.cursor = opts->sel_end;
    }
}

bool optics_ui_textedit_get_selection(const optics_ui *ui,
                                      const optics_ui_textedit_get_selection_opts *opts) {
    if (!ui || !opts || !opts->label)
        return false;
    optics_ui_node *n = optics_ui_find((optics_ui *)ui, optics_ui_current_id(ui, opts->label));
    if (!n)
        return false;
    optics_ui_textedit_state *ts = optics_ui_node_state(n, sizeof *ts, nullptr);
    if (!ts || !sel_active(&ts->model))
        return false;
    if (opts->out_sel_start)
        *opts->out_sel_start = sel_lo(&ts->model);
    if (opts->out_sel_end)
        *opts->out_sel_end = sel_hi(&ts->model);
    return true;
}
