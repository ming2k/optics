/*
 * tools/optics-sc/contract.h — read the installed shader contract (ADR-0197).
 *
 * The tool never carries its own copy of the binding numbers. It reads
 * `optics_gfx_abi.h` — the same file the caller's shaders include — so a stale
 * tool cannot bless a stale contract, and a contract change needs no tool
 * release.
 */

#ifndef OPTICS_SC_CONTRACT_H
#define OPTICS_SC_CONTRACT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct optics_sc_contract {
    uint32_t abi;
    uint32_t push_constant_bytes;
    uint32_t binding_sampled_image;
    uint32_t binding_storage_image;
    uint32_t binding_sampler;
    uint32_t binding_storage_buffer;
    uint32_t binding_count;
    char path[512];
} optics_sc_contract;

/* Parse the header at `path`. Returns false with a message when a required
 * definition is missing, which is how a *newer* contract that renamed something
 * fails loudly instead of being silently mis-read. */
[[nodiscard]] bool optics_sc_contract_load(optics_sc_contract *contract, const char *path,
                                           char *error, size_t error_size);

#endif /* OPTICS_SC_CONTRACT_H */
