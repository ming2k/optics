/* feedback.c — semantic interaction feedback channel (ADR-0213).
 *
 * A fixed-capacity ring in the ui context: queueing, role resolution, and
 * draining are strictly allocation-free. The host decides what audio, haptic,
 * or telemetry system consumes the events; Optics never embeds an audio
 * backend or asset decoder (ADR-0174).
 */

#include "../internal.h"
#include "input.h"
#include <optics/ui.h>

static_assert(OPTICS_UI_FEEDBACK_SLOTS <= UINT8_MAX, "ring indices are uint8_t");

static void pop_oldest(optics_ui *ui) {
    ui->feedback_head = (uint8_t)((ui->feedback_head + 1u) % OPTICS_UI_FEEDBACK_SLOTS);
    ui->feedback_count--;
    if (ui->feedback_prior)
        ui->feedback_prior--;
}

void optics_ui__feedback_push(optics_ui *ui, optics_ui_feedback_kind kind, optics_ui_id id,
                              optics_ui_role role, uint32_t tag, float value) {
    if (!ui || ui->feedback_suppressed || kind == OPTICS_UI_FEEDBACK_NONE ||
        kind > OPTICS_UI_FEEDBACK_CUSTOM)
        return;

    /* Full ring: drop the oldest, keep the newest. */
    if (ui->feedback_count >= OPTICS_UI_FEEDBACK_SLOTS)
        pop_oldest(ui);
    const uint8_t slot =
        (uint8_t)((ui->feedback_head + ui->feedback_count) % OPTICS_UI_FEEDBACK_SLOTS);
    ui->feedback_ring[slot] = (optics_ui_feedback_event){
        .kind = kind,
        .id = id,
        .role = role,
        .tag = tag,
        .value = value,
    };
    ui->feedback_count++;
}

void optics_ui__feedback_replace(optics_ui *ui, optics_ui_id id, optics_ui_feedback_kind from_kind,
                                 optics_ui_feedback_kind to_kind) {
    if (!ui || ui->feedback_suppressed || to_kind == OPTICS_UI_FEEDBACK_NONE ||
        to_kind > OPTICS_UI_FEEDBACK_CUSTOM)
        return;

    /* Walk backwards from the newest entry so a widget that already emitted
     * CLICK in optics_ui__interact upgrades it in place (e.g. TOGGLE_ON /
     * TOGGLE_OFF / SUBMIT) without double-firing. */
    for (uint8_t i = ui->feedback_count; i > ui->feedback_prior; i--) {
        const uint8_t slot = (uint8_t)((ui->feedback_head + i - 1u) % OPTICS_UI_FEEDBACK_SLOTS);
        optics_ui_feedback_event *ev = &ui->feedback_ring[slot];
        if (ev->id == id && ev->kind == from_kind) {
            ev->kind = to_kind;
            return;
        }
    }
    optics_ui__feedback_push(ui, to_kind, id, OPTICS_UI_ROLE_NONE, 0, 0.0f);
}

void optics_ui__feedback_drop(optics_ui *ui, optics_ui_id id, optics_ui_feedback_kind kind) {
    if (!ui || ui->feedback_suppressed || ui->feedback_count == 0 ||
        kind == OPTICS_UI_FEEDBACK_NONE)
        return;

    /* Remove the newest matching (id, kind) entry, preserving FIFO order. */
    for (uint8_t i = ui->feedback_count; i > ui->feedback_prior; i--) {
        const uint8_t idx = (uint8_t)(i - 1u);
        const uint8_t slot = (uint8_t)((ui->feedback_head + idx) % OPTICS_UI_FEEDBACK_SLOTS);
        if (ui->feedback_ring[slot].id == id && ui->feedback_ring[slot].kind == kind) {
            for (uint8_t j = idx; j + 1u < ui->feedback_count; j++) {
                const uint8_t dst = (uint8_t)((ui->feedback_head + j) % OPTICS_UI_FEEDBACK_SLOTS);
                const uint8_t src =
                    (uint8_t)((ui->feedback_head + j + 1u) % OPTICS_UI_FEEDBACK_SLOTS);
                ui->feedback_ring[dst] = ui->feedback_ring[src];
            }
            ui->feedback_count--;
            return;
        }
    }
}

void optics_ui__feedback_resolve_roles(optics_ui *ui) {
    if (!ui)
        return;
    for (uint8_t i = ui->feedback_prior; i < ui->feedback_count; i++) {
        const uint8_t slot = (uint8_t)((ui->feedback_head + i) % OPTICS_UI_FEEDBACK_SLOTS);
        optics_ui_feedback_event *ev = &ui->feedback_ring[slot];
        if (ev->role == OPTICS_UI_ROLE_NONE && ev->id != 0) {
            const optics_ui_node *n = optics_ui__store_find(ui, ev->id);
            if (n)
                ev->role = n->semantics.role;
        }
    }
}

OPTICS_UI_API void optics_ui_emit_feedback(optics_ui *ui, const optics_ui_feedback_opts *opts) {
    if (!ui || !opts)
        return;
    optics_ui__feedback_push(ui, opts->kind, opts->id, opts->role, opts->tag, opts->value);
}

OPTICS_UI_API bool optics_ui_take_feedback(optics_ui *ui, optics_ui_feedback_event *out) {
    if (!ui || !out || ui->feedback_count == 0)
        return false;

    const uint8_t slot = ui->feedback_head;
    *out = ui->feedback_ring[slot];
    pop_oldest(ui);
    return true;
}
