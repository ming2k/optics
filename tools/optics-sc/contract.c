/*
 * tools/optics-sc/contract.c — parse optics_gfx_abi.h (ADR-0197).
 *
 * The header is deliberately a flat list of `#define NAME VALUE` lines with
 * integer values, so a few hundred bytes of line scanner is the whole parser.
 * Comments and anything that is not an integer definition are ignored.
 */

#include "contract.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool read_file(const char *path, char **out, size_t *out_size, char *error,
                      size_t error_size) {
    FILE *file = fopen(path, "rb");
    if (!file) {
        (void)snprintf(error, error_size, "cannot open the contract header: %s", path);
        return false;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        (void)snprintf(error, error_size, "cannot size the contract header: %s", path);
        return false;
    }
    long size = ftell(file);
    if (size < 0) {
        fclose(file);
        (void)snprintf(error, error_size, "cannot size the contract header: %s", path);
        return false;
    }
    rewind(file);
    char *buffer = malloc((size_t)size + 1);
    if (!buffer) {
        fclose(file);
        (void)snprintf(error, error_size, "out of memory");
        return false;
    }
    size_t got = fread(buffer, 1, (size_t)size, file);
    fclose(file);
    buffer[got] = '\0';
    *out = buffer;
    *out_size = got;
    return true;
}

/* Parse a decimal or hexadecimal unsigned integer with an optional `u`/`U`
 * suffix and trailing whitespace. */
static bool parse_uint(const char *text, size_t length, uint32_t *out) {
    char buffer[32];
    if (length == 0 || length >= sizeof buffer)
        return false;
    size_t n = 0;
    for (size_t i = 0; i < length; ++i) {
        char c = text[i];
        if (c == ' ' || c == '\t' || c == '\r')
            break;
        buffer[n++] = c;
    }
    buffer[n] = '\0';
    while (n > 0 && (buffer[n - 1] == 'u' || buffer[n - 1] == 'U'))
        buffer[--n] = '\0';
    if (n == 0)
        return false;
    char *end = nullptr;
    unsigned long value = strtoul(buffer, &end, 0);
    if (end == buffer || *end != '\0')
        return false;
    *out = (uint32_t)value;
    return true;
}

typedef struct wanted {
    const char *name;
    uint32_t *slot;
    bool found;
} wanted;

static void scan_line(const char *line, size_t length, wanted *fields, size_t field_count) {
    const char *p = line;
    const char *end = line + length;
    while (p < end && (*p == ' ' || *p == '\t'))
        p++;
    if (end - p < 7 || memcmp(p, "#define", 7) != 0)
        return;
    p += 7;
    while (p < end && (*p == ' ' || *p == '\t'))
        p++;
    const char *name_start = p;
    while (p < end && (isalnum((unsigned char)*p) || *p == '_'))
        p++;
    size_t name_length = (size_t)(p - name_start);
    while (p < end && (*p == ' ' || *p == '\t'))
        p++;
    if (p >= end || name_length == 0)
        return;
    uint32_t value = 0;
    if (!parse_uint(p, (size_t)(end - p), &value))
        return;
    for (size_t i = 0; i < field_count; ++i) {
        if (strlen(fields[i].name) == name_length &&
            memcmp(fields[i].name, name_start, name_length) == 0) {
            *fields[i].slot = value;
            fields[i].found = true;
        }
    }
}

bool optics_sc_contract_load(optics_sc_contract *contract, const char *path, char *error,
                             size_t error_size) {
    *contract = (optics_sc_contract){};
    (void)snprintf(contract->path, sizeof contract->path, "%s", path);

    char *text = nullptr;
    size_t size = 0;
    if (!read_file(path, &text, &size, error, error_size))
        return false;

    wanted fields[] = {
        {"OPTICS_GFX_SHADER_ABI", &contract->abi, false},
        {"OPTICS_GFX_SHADER_PUSH_CONSTANT_BYTES", &contract->push_constant_bytes, false},
        {"OPTICS_GFX_SHADER_BINDING_SAMPLED_IMAGE", &contract->binding_sampled_image, false},
        {"OPTICS_GFX_SHADER_BINDING_STORAGE_IMAGE", &contract->binding_storage_image, false},
        {"OPTICS_GFX_SHADER_BINDING_SAMPLER", &contract->binding_sampler, false},
        {"OPTICS_GFX_SHADER_BINDING_STORAGE_BUFFER", &contract->binding_storage_buffer, false},
        {"OPTICS_GFX_SHADER_BINDING_COUNT", &contract->binding_count, false},
    };
    const size_t field_count = sizeof fields / sizeof fields[0];

    const char *line = text;
    const char *limit = text + size;
    while (line < limit) {
        const char *newline = memchr(line, '\n', (size_t)(limit - line));
        const char *line_end = newline ? newline : limit;
        scan_line(line, (size_t)(line_end - line), fields, field_count);
        line = newline ? newline + 1 : limit;
    }
    free(text);

    for (size_t i = 0; i < field_count; ++i) {
        if (!fields[i].found) {
            (void)snprintf(error, error_size,
                           "contract header %s does not define %s; "
                           "optics-sc and the installed contract disagree",
                           path, fields[i].name);
            return false;
        }
    }
    return true;
}
