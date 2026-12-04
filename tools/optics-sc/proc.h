/*
 * tools/optics-sc/proc.h — run an external tool and capture its exit status.
 *
 * optics-sc is the only place `slangc` and `spirv-val` are invoked (ADR-0197),
 * so this is the whole subprocess surface of the shader toolchain. No shell: an
 * argument vector means a path with a space, a quote or a `$` is passed through
 * unchanged, which matters because the caller is a build system.
 */

#ifndef OPTICS_SC_PROC_H
#define OPTICS_SC_PROC_H

#include <stdbool.h>
#include <stddef.h>

/* Run `argv[0]` (resolved through PATH) with the NUL-terminated vector `argv`.
 * Returns the exit status (0 on success) or -1 when the program could not be
 * started, writing a message into `error`. `out_tail` receives up to
 * `tail_size` bytes of the child's combined stdout+stderr so the caller can put
 * a compiler diagnostic in its own error message; it is always NUL-terminated.
 */
[[nodiscard]] int optics_sc_proc_run(char *const argv[], char *out_tail, size_t tail_size,
                                     char *error, size_t error_size);

#endif /* OPTICS_SC_PROC_H */
