/* drawlist.c — record resolution-deferred draw commands (ADR-0030).
 *
 * Commands address geometry relative to the node box; absolute pixels
 * are resolved at replay, after layout. Commands live in the per-frame
 * arena (ADR-0032). */

#include "drawlist.h"
#include "../internal.h"
#include "../store/node.h"
#include <stdio.h>

/* A host object a draw command of this frame references (frame reference
 * ledger). Retained on push, released at the next optics_ui_begin or at
 * optics_ui_release — after which no command of that frame can be compiled. */
typedef struct optics_ui_frame_ref {
    optics_ui_draw_kind kind; /* OPTICS_UI_DRAW_IMAGE or OPTICS_UI_DRAW_DISPLAY_LIST */
    void *object;
} optics_ui_frame_ref;

#ifndef NDEBUG
static const char *overflow_cause_text(optics_ui_overflow cause) {
    switch (cause) {
    case OPTICS_UI_OVERFLOW_ARENA:
        return "per-frame arena exhausted; draw calls dropped — virtualize large listings or "
               "raise optics_ui_desc.arena_bytes";
    case OPTICS_UI_OVERFLOW_MEMORY:
        return "allocation failed; a node or exit snapshot was not retained";
    case OPTICS_UI_OVERFLOW_ID_STACK:
        return "id scopes nested deeper than OPTICS_UI_ID_DEPTH_MAX";
    case OPTICS_UI_OVERFLOW_CONTAINER_STACK:
        return "containers nested deeper than OPTICS_UI_CONTAINER_DEPTH_MAX";
    case OPTICS_UI_OVERFLOW_STYLE_STACK:
        return "style scopes nested deeper than OPTICS_UI_STYLE_DEPTH_MAX";
    case OPTICS_UI_OVERFLOW_CLIP_STACK:
        return "clip scopes nested deeper than OPTICS_UI_CLIP_DEPTH_MAX";
    case OPTICS_UI_OVERFLOW_NONE:
        break;
    }
    return "unknown overflow";
}
#endif

/* optics_ui__flag_overflow lives here (not context.c) because drawlist.c is
 * also compiled directly into test binaries (test_drawlist_hash): the single
 * writer for ui->overflow must link wherever the drawlist does. */
void optics_ui__flag_overflow(optics_ui *ui, optics_ui_overflow cause) {
    /* Internal contract: callers pass a live context. The guard is
     * analyzer teeth (clang-analyzer-core.NullDereference), not error
     * handling — every internal call site has a non-NULL ui. */
    if (!ui)
        return;
    ui->overflow |= (uint32_t)cause;
#ifndef NDEBUG
    /* One line per cause per process: the bits are per frame, the warning is
     * not — a flooded log would bury the signal as effectively as silence. */
    static uint32_t warned;
    if (!(warned & (uint32_t)cause)) {
        warned |= (uint32_t)cause;
        fprintf(stderr, "ui: %s\n", overflow_cause_text(cause));
    }
#endif
}

const char *optics_ui__arena_strndup(optics_ui *ui, const char *s, size_t len) {
    if (!s)
        return nullptr;
    char *copy = optics_gfx_arena_alloc(&ui->arena, len + 1);
    if (!copy) {
        optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ARENA);
        return "";
    }
    memcpy(copy, s, len);
    copy[len] = '\0';
    return copy;
}

/* Hash a finite float without float->uint32 cast overflow UB (even for huge
 * pill sentinels like 1e9f or FLT_MAX). Normalizes -0.0f to +0.0f so equal
 * values always hash identically. */
static uint32_t hash_f32(float v) {
    if (v == 0.0f)
        return 0u;
    uint32_t bits = 0;
    memcpy(&bits, &v, sizeof(bits));
    return bits;
}

static uint32_t hash_cmd(const optics_ui_draw_cmd *c) {
    uint32_t h = (uint32_t)c->kind;
    h = h * 31 + c->color;
    h = h * 31 + c->outline_color;
    h = h * 31 + hash_f32(c->rel.x);
    h = h * 31 + hash_f32(c->rel.y);
    h = h * 31 + hash_f32(c->rel.w);
    h = h * 31 + hash_f32(c->rel.h);
    h = h * 31 + hash_f32(c->corner_radii.tl);
    h = h * 31 + hash_f32(c->corner_radii.tr);
    h = h * 31 + hash_f32(c->corner_radii.br);
    h = h * 31 + hash_f32(c->corner_radii.bl);
    h = h * 31 + hash_f32(c->corner_curvature);
    h = h * 31 + hash_f32(c->width);
    h = h * 31 + c->border_edges;
    h = h * 31 + hash_f32(c->shadow.offset_x);
    h = h * 31 + hash_f32(c->shadow.offset_y);
    h = h * 31 + hash_f32(c->shadow.blur);
    h = h * 31 + hash_f32(c->shadow.spread);
    h = h * 31 + c->shadow.color;
    h = h * 31 + hash_f32(c->outline_width);
    h = h * 31 + hash_f32(c->text_size);
    h = h * 31 + hash_f32(c->text_height);
    h = h * 31 + hash_f32(c->text_weight);
    h = h * 31 + (uint32_t)c->text_family;
    h = h * 31 + ((uint32_t)c->text_italic | ((uint32_t)c->clip_insets << 1));
    if (c->text) {
        const char *p = c->text;
        while (*p)
            h = h * 31 + (unsigned char)*p++;
    }
    h = h * 31 + (uint32_t)c->icon_id;
    /* The borrowed image pointer shapes the pixels too; without it an
     * image-only change left cmd_hash (and so subtree_changed) stale. */
    h = h * 31 + (uint32_t)(uintptr_t)c->image;
    h = h * 31 + (uint32_t)c->image_fit;
    h = h * 31 + (uint32_t)c->text_overflow;
    h = h * 31 + hash_f32(c->text_fit_inset);
    h = h * 31 + ((uint32_t)c->text_anchor_end | ((uint32_t)c->anchor_end << 1));
    h = h * 31 +
        ((uint32_t)c->center_x | ((uint32_t)c->center_y << 1) | ((uint32_t)c->clamp_to_box << 2));
    /* DisplayList viewport: prefer caller-owned monotonic revision so identical
     * revisions never spuriously dirty the node; fall back to pointer identity
     * when revision is 0. Pointer identity is sound because the frame ledger
     * (and any node cache) holds a reference, so the address cannot be reused
     * by a different list while this frame's commands are alive. */
    if (c->kind == OPTICS_UI_DRAW_DISPLAY_LIST) {
        uint64_t key = c->display_list_revision != 0 ? c->display_list_revision
                                                     : (uint64_t)(uintptr_t)c->display_list;
        h = h * 31 + (uint32_t)key;
        h = h * 31 + (uint32_t)(key >> 32);
        h = h * 31 + (uint32_t)(c->display_list != nullptr);
    }
    return h;
}

/* Grow an arena-backed vector to hold at least `need` elements. The first
 * allocation of a frame is sized from the high-water `*cap` the previous frame
 * left behind, so a steady-state frame performs exactly one arena allocation
 * per vector and never touches the heap. Returns false on arena exhaustion
 * (the caller flags overflow and drops the element). */
static bool arena_vec_reserve(optics_ui *ui, void **items, uint32_t count, uint32_t *cap,
                              size_t elem) {
    if (*items && count < *cap)
        return true;
    uint32_t nc = *cap ? *cap : 8u;
    if (*items && count >= nc)
        nc = nc * 2u;
    void *na = optics_gfx_arena_alloc(&ui->arena, (size_t)nc * elem);
    if (!na)
        return false;
    if (*items && count)
        memcpy(na, *items, (size_t)count * elem);
    *items = na;
    *cap = nc;
    return true;
}

/* Retain a host object for the lifetime of this frame's commands. */
static bool frame_ref_hold(optics_ui *ui, optics_ui_draw_kind kind, void *object) {
    void *items = ui->frame_refs;
    if (!arena_vec_reserve(ui, &items, ui->frame_ref_count, &ui->frame_ref_cap,
                           sizeof *ui->frame_refs))
        return false;
    ui->frame_refs = items;
    if (kind == OPTICS_UI_DRAW_IMAGE)
        (void)optics_gfx_image_retain(object);
    else
        (void)optics_gfx_display_list_retain(object);
    ui->frame_refs[ui->frame_ref_count++] = (optics_ui_frame_ref){.kind = kind, .object = object};
    return true;
}

void optics_ui__frame_refs_release(optics_ui *ui) {
    if (!ui)
        return;
    for (uint32_t i = 0; i < ui->frame_ref_count; i++) {
        const optics_ui_frame_ref *ref = &ui->frame_refs[i];
        if (ref->kind == OPTICS_UI_DRAW_IMAGE)
            optics_gfx_image_release(ref->object);
        else
            optics_gfx_display_list_release(ref->object);
    }
    ui->frame_refs = nullptr;
    ui->frame_ref_count = 0;
    ui->text_fits = nullptr;
    ui->text_fit_count = 0;
    ui->text_scroll.node = nullptr;
}

void optics_ui__drawlist_push(optics_ui *ui, optics_ui_node *n, optics_ui_draw_cmd cmd) {
    if (!ui || !n)
        return;

    /* Sanitize geometry and numeric properties: a degenerate command (NaN from a
     * division by a zero-height container, or a negative extent from an
     * overshooting spring) must not enter the drawlist. gfx's encoder rejects
     * any non-finite or negative-extent geometry with OPTICS_GFX_ERROR_INVALID_ARGUMENT,
     * and that failure is sticky for the rest of the frame — so one NaN in one
     * widget destroys the entire scene snapshot. Guarding here keeps the failure
     * local: drop a non-finite command and clamp a negative extent/radius to
     * zero. */
    if (!isfinite(cmd.rel.x) || !isfinite(cmd.rel.y) || !isfinite(cmd.rel.w) ||
        !isfinite(cmd.rel.h) || !isfinite(cmd.width) || !isfinite(cmd.text_size) ||
        !isfinite(cmd.corner_curvature) || !isfinite(cmd.corner_radii.tl) ||
        !isfinite(cmd.corner_radii.tr) || !isfinite(cmd.corner_radii.br) ||
        !isfinite(cmd.corner_radii.bl)) {
        return;
    }
    if (cmd.kind != OPTICS_UI_DRAW_TEXT) {
        if (cmd.rel.w < 0.0f)
            cmd.rel.w = 0.0f;
        if (cmd.rel.h < 0.0f)
            cmd.rel.h = 0.0f;
    }
    if (cmd.corner_radii.tl < 0.0f)
        cmd.corner_radii.tl = 0.0f;
    if (cmd.corner_radii.tr < 0.0f)
        cmd.corner_radii.tr = 0.0f;
    if (cmd.corner_radii.br < 0.0f)
        cmd.corner_radii.br = 0.0f;
    if (cmd.corner_radii.bl < 0.0f)
        cmd.corner_radii.bl = 0.0f;
    if (cmd.corner_curvature < 0.0f)
        cmd.corner_curvature = 0.0f;
    if (cmd.corner_curvature > 1.0f)
        cmd.corner_curvature = 1.0f;
    if (cmd.width < 0.0f)
        cmd.width = 0.0f;

    /* Text commands keep only a pointer, but replay runs after the build
     * phase returns — so a caller's stack buffer (snprintf'd labels,
     * loop-local strings) would dangle. Copy the run into the per-frame
     * arena so any caller lifetime is safe. */
    /* Stamp the context's current text family onto text commands (0 in a
     * widget literal means "inherit"), so replay shapes with the same voice
     * the build-time measure used. */
    if (cmd.kind == OPTICS_UI_DRAW_TEXT && cmd.text_family == 0) {
        cmd.text_family = ui->text_family;
    }
    if (cmd.kind == OPTICS_UI_DRAW_TEXT &&
        (!isfinite(cmd.text_fit_inset) || cmd.text_fit_inset < 0.0f))
        cmd.text_fit_inset = 0.0f;

    if (cmd.kind == OPTICS_UI_DRAW_TEXT && cmd.text)
        cmd.text = optics_ui__arena_strndup(ui, cmd.text, strlen(cmd.text));

    /* Host objects are borrowed from the caller only for the duration of the
     * push: the frame ledger takes its own reference, which keeps the object
     * alive until the next optics_ui_begin — past optics_ui_end and the
     * snapshot compile that reads it. Without that reference a caller that
     * releases its list right after optics_ui_viewport (Rust's Drop at the end
     * of the build closure) left the command pointing at freed memory. */
    if (cmd.kind == OPTICS_UI_DRAW_IMAGE && cmd.image) {
        if (!frame_ref_hold(ui, OPTICS_UI_DRAW_IMAGE, cmd.image)) {
            optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ARENA);
            return;
        }
    } else if (cmd.kind == OPTICS_UI_DRAW_DISPLAY_LIST && cmd.display_list) {
        if (!frame_ref_hold(ui, OPTICS_UI_DRAW_DISPLAY_LIST, (void *)cmd.display_list)) {
            optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ARENA);
            return;
        }
    }

    if (!n->cmds || n->cmd_count == n->cmd_cap) {
        /* The frame reset cleared n->cmds while cmd_cap retained last
         * frame's high-water mark, so the first push of a frame sizes the
         * allocation from it in one step — one arena alloc, no doubling
         * chain, no memcpy of previously emitted commands. Growth beyond
         * the retained cap keeps the doubling policy. */
        uint32_t nc = n->cmd_cap ? n->cmd_cap : 8;
        if (n->cmds && n->cmd_count == nc)
            nc = nc * 2;
        optics_ui_draw_cmd *na = optics_gfx_arena_alloc(&ui->arena, nc * sizeof *na);
        if (!na) {
            optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ARENA);
            return;
        }
        if (n->cmds && n->cmd_count)
            memcpy(na, n->cmds, n->cmd_count * sizeof *na);
        n->cmds = na;
        n->cmd_cap = nc;
    }
    n->cmds[n->cmd_count++] = cmd;
    uint32_t cmd_h = hash_cmd(&cmd);
    if (cmd.kind == OPTICS_UI_DRAW_TEXT &&
        (uint32_t)cmd.text_family >= (uint32_t)OPTICS_UI_TEXT_FAMILY_CUSTOM_BASE) {
        cmd_h = cmd_h * 31u + ui->font_epoch;
    }
    n->cmd_hash = n->cmd_hash * 31 + cmd_h;

    if (cmd.kind == OPTICS_UI_DRAW_TEXT && cmd.text_overflow == OPTICS_UI_TEXT_OVERFLOW_ELLIPSIS &&
        cmd.text && cmd.text[0]) {
        void *items = ui->text_fits;
        if (!arena_vec_reserve(ui, &items, ui->text_fit_count, &ui->text_fit_cap,
                               sizeof *ui->text_fits)) {
            /* Degrades to a clipped run; the frame is flagged as overflowed. */
            optics_ui__flag_overflow(ui, OPTICS_UI_OVERFLOW_ARENA);
            return;
        }
        ui->text_fits = items;
        ui->text_fits[ui->text_fit_count++] =
            (optics_ui_text_fit){.node = n, .cmd = n->cmd_count - 1u};
    }
}
