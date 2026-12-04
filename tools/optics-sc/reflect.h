/*
 * tools/optics-sc/reflect.h — turn reflection JSON + SPIR-V bytes into an
 * artifact, and validate it against the installed contract (ADR-0197).
 */

#ifndef OPTICS_SC_REFLECT_H
#define OPTICS_SC_REFLECT_H

#include "artifact.h"
#include "contract.h"
#include "json.h"

#include <stdbool.h>
#include <stddef.h>

/* Read `path` as SPIR-V words, check the magic number, and compute the content
 * hash used as the pipeline-cache identity. */
[[nodiscard]] bool optics_sc_read_spirv(optics_sc_artifact *artifact, const char *path, char *error,
                                        size_t error_size);

/* Extract the reflected facts from `doc` and validate them against `contract`.
 * `expected` is the stage the caller asked for; a mismatch between the requested
 * stage and the reflected one is an error, not a warning. */
[[nodiscard]] bool optics_sc_reflect(optics_sc_artifact *artifact, const optics_sc_json_doc *doc,
                                     const optics_sc_contract *contract, optics_sc_stage expected,
                                     char *error, size_t error_size);

#endif /* OPTICS_SC_REFLECT_H */
