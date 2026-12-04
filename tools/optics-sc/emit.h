/*
 * tools/optics-sc/emit.h — write the artifact in the consumer's language
 * (ADR-0197).
 *
 * Both emitters are pure functions of a validated artifact: no reflection, no
 * I/O decisions, no defaults invented at emit time.
 */

#ifndef OPTICS_SC_EMIT_H
#define OPTICS_SC_EMIT_H

#include "artifact.h"

#include <stdbool.h>
#include <stddef.h>

/* C header: `#embed`s the .spv beside it, defines the reflected constants, and
 * emits the push struct with `static_assert`ed size and offsets. */
[[nodiscard]] bool optics_sc_emit_c(const optics_sc_artifact *artifact, const char *path,
                                    char *error, size_t error_size);

/* Rust module: `pub static SPIRV: [u32; N]` (no align-1 `include_bytes!`),
 * a `#[repr(C)]` push struct, and const-evaluated layout assertions. */
[[nodiscard]] bool optics_sc_emit_rust(const optics_sc_artifact *artifact, const char *path,
                                       char *error, size_t error_size);

/* Sidecar JSON for inspectors, docs and `optics-sc check`. Never read by the
 * runtime. */
[[nodiscard]] bool optics_sc_emit_json(const optics_sc_artifact *artifact, const char *path,
                                       char *error, size_t error_size);

#endif /* OPTICS_SC_EMIT_H */
