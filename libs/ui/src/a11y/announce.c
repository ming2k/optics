/* announce.c — the live-region channel (ADR-0191).
 *
 * A fixed ring in the context: queueing and draining are allocation-free, and
 * the host decides which platform transport (if any) turns an announcement
 * into speech. The library never guesses a protocol.
 */

#include "../internal.h"
#include <optics/ui.h>

#include <string.h>

#define ANNOUNCE_SLOTS 4

OPTICS_UI_API void optics_ui_announce(optics_ui *ui, const optics_ui_announce_opts *opts) {
    if (!ui || !opts || !opts->text || !opts->text[0])
        return;

    /* Full ring: drop the oldest, keep the newest. */
    if (ui->announce_count >= ANNOUNCE_SLOTS) {
        ui->announce_head = (uint8_t)((ui->announce_head + 1u) % ANNOUNCE_SLOTS);
        ui->announce_count--;
    }
    const uint8_t slot = (uint8_t)((ui->announce_head + ui->announce_count) % ANNOUNCE_SLOTS);
    const size_t n = strlen(opts->text);
    const size_t keep =
        n < OPTICS_UI_ANNOUNCEMENT_TEXT_MAX - 1u ? n : OPTICS_UI_ANNOUNCEMENT_TEXT_MAX - 1u;
    memcpy(ui->announce_text[slot], opts->text, keep);
    ui->announce_text[slot][keep] = '\0';
    ui->announce_priority[slot] = (uint8_t)opts->priority;
    ui->announce_count++;
}

OPTICS_UI_API bool optics_ui_take_announcement(optics_ui *ui,
                                               const optics_ui_take_announcement_opts *opts) {
    if (!ui || !opts || !opts->out || opts->capacity == 0 || ui->announce_count == 0)
        return false;

    const uint8_t slot = ui->announce_head;
    const char *src = ui->announce_text[slot];
    size_t n = strlen(src);
    if (n > opts->capacity - 1u)
        n = opts->capacity - 1u;
    memcpy(opts->out, src, n);
    opts->out[n] = '\0';
    if (opts->out_priority)
        *opts->out_priority = (optics_ui_announcement_priority)ui->announce_priority[slot];

    ui->announce_head = (uint8_t)((ui->announce_head + 1u) % ANNOUNCE_SLOTS);
    ui->announce_count--;
    return true;
}
