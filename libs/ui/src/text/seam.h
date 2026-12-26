#ifndef OPTICS_UI_TEXT_SEAM_H
#define OPTICS_UI_TEXT_SEAM_H

#include <optics/text.h>
#include <optics/ui.h>

/* text — ui's thin seam (seam.c) over the shared text engine (liboptics_text).
 * These take ui (routing to ui->text) and apply ui label
 * conventions; the engine itself lives in <optics/text.h>. */

/* Measure `text` literally (labels and keyed widgets pass what they draw). */
optics_ui_text_metrics optics_ui__text_measure(optics_ui *ui, const char *text, float size_px,
                                               float weight);

/* Truncate `utf8[0, len)` to fit `max_width` with a trailing U+2026, copied
 * into the frame arena (ADR-0180). Returns `utf8` itself when it already fits,
 * and the bare ellipsis when not even that fits. `*out_advance` receives the
 * shaped width of the returned run. Never touches the heap. */
const char *optics_ui__ellipsize_to_arena(optics_ui *ui, const optics_text_style *style,
                                          const char *utf8, size_t len, float max_width,
                                          float *out_advance);

#endif
