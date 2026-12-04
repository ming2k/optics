/*
 * tools/optics-sc/json.h — a minimal JSON scanner (ADR-0197).
 *
 * Just enough JSON to read `slangc -reflection-json` output: a flat token array
 * with parent/size links, string values unescaped on request, and numbers parsed
 * as integers or doubles. No DOM, no allocation per node, no floats-in-strings
 * surprises.
 *
 * Deliberately hand-written: the alternative was vendoring jsmn/yyjson, and the
 * tool is required to add zero third-party surface to a downstream build
 * (ADR-0197, negative knowledge 1). The scanner tolerates the superset that
 * matters in practice — it never rejects a document a reflection emitter
 * produces, and it reports byte offsets so an error can point at the input.
 */

#ifndef OPTICS_SC_JSON_H
#define OPTICS_SC_JSON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum optics_sc_json_type : uint8_t {
    OPTICS_SC_JSON_UNDEFINED = 0,
    OPTICS_SC_JSON_OBJECT = 1,
    OPTICS_SC_JSON_ARRAY = 2,
    OPTICS_SC_JSON_STRING = 3,
    OPTICS_SC_JSON_PRIMITIVE = 4, /* number, true, false, null */
} optics_sc_json_type;

typedef struct optics_sc_json_token {
    optics_sc_json_type type;
    uint32_t start;  /* byte offset into the document */
    uint32_t end;    /* exclusive */
    uint32_t size;   /* OBJECT/ARRAY: direct children; STRING: 1 */
    uint32_t parent; /* index of the enclosing token, or UINT32_MAX */
} optics_sc_json_token;

typedef struct optics_sc_json_doc {
    char *text; /* owned, NUL-terminated */
    optics_sc_json_token *tokens;
    uint32_t count;
} optics_sc_json_doc;

/* Parse `length` bytes of `text` (which is copied). Returns false and writes a
 * message into `error` on malformed input. */
[[nodiscard]] bool optics_sc_json_parse(optics_sc_json_doc *doc, const char *text, size_t length,
                                        char *error, size_t error_size);

void optics_sc_json_free(optics_sc_json_doc *doc);

/* First key `key` of OBJECT token `object`, or UINT32_MAX. */
[[nodiscard]] uint32_t optics_sc_json_object_get(const optics_sc_json_doc *doc, uint32_t object,
                                                 const char *key);

/* `count`-th element of ARRAY token `array`, or UINT32_MAX. */
[[nodiscard]] uint32_t optics_sc_json_array_at(const optics_sc_json_doc *doc, uint32_t array,
                                               uint32_t index);

/* Follow a dotted path from `root`: "type.elementType.fields" walks object
 * members, "entryPoints.0.stage" walks array indices. UINT32_MAX when absent. */
[[nodiscard]] uint32_t optics_sc_json_path(const optics_sc_json_doc *doc, uint32_t root,
                                           const char *path);

/* Copy a STRING token's unescaped contents into `out`. */
[[nodiscard]] bool optics_sc_json_string(const optics_sc_json_doc *doc, uint32_t token, char *out,
                                         size_t out_size);

/* Raw (still escaped) view of a token's contents. */
[[nodiscard]] bool optics_sc_json_raw(const optics_sc_json_doc *doc, uint32_t token,
                                      const char **out, size_t *out_size);

[[nodiscard]] bool optics_sc_json_int(const optics_sc_json_doc *doc, uint32_t token, int64_t *out);
[[nodiscard]] bool optics_sc_json_uint(const optics_sc_json_doc *doc, uint32_t token,
                                       uint32_t *out);

/* True when the token is the literal `true`. */
[[nodiscard]] bool optics_sc_json_bool(const optics_sc_json_doc *doc, uint32_t token);

/* Convenience: dotted path resolved to a string. Returns false when the path is
 * absent or is not a string. */
[[nodiscard]] bool optics_sc_json_string_at(const optics_sc_json_doc *doc, uint32_t root,
                                            const char *path, char *out, size_t out_size);
[[nodiscard]] bool optics_sc_json_uint_at(const optics_sc_json_doc *doc, uint32_t root,
                                          const char *path, uint32_t *out);

#endif /* OPTICS_SC_JSON_H */
