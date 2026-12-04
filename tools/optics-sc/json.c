/*
 * tools/optics-sc/json.c — the minimal JSON scanner (ADR-0197).
 *
 * Tokens are emitted depth-first in document order and carry byte offsets into
 * one copied buffer, so a container's subtree is exactly the run of tokens whose
 * `start` lies inside it. Siblings are therefore found by binary search rather
 * than by walking subtrees, which keeps a 30 KB reflection document cheap.
 */

#include "json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct scanner {
    const char *base; /* doc->text, for offset arithmetic */
    const char *p;
    const char *end;
    char *error;
    size_t error_size;
    bool failed;
} scanner;

static void fail(scanner *s, const char *message) {
    if (s->failed)
        return;
    s->failed = true;
    if (s->error && s->error_size)
        (void)snprintf(s->error, s->error_size, "%s at byte %zu", message,
                       (size_t)(s->p - s->base));
}

static void skip_ws(scanner *s) {
    while (s->p < s->end) {
        char c = *s->p;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
            s->p++;
        else
            break;
    }
}

static bool token_push(scanner *s, optics_sc_json_doc *doc, size_t *capacity,
                       optics_sc_json_type type, const char *start, uint32_t parent) {
    if (doc->count == *capacity) {
        size_t grown = *capacity ? *capacity * 2 : 256;
        optics_sc_json_token *next = realloc(doc->tokens, grown * sizeof *next);
        if (!next) {
            fail(s, "out of memory");
            return false;
        }
        doc->tokens = next;
        *capacity = grown;
    }
    uint32_t index = doc->count++;
    doc->tokens[index] = (optics_sc_json_token){
        .type = type,
        .start = (uint32_t)(start - s->base),
        .end = (uint32_t)(s->p - s->base),
        .size = 0,
        .parent = parent,
    };
    return true;
}

static bool scan_string_body(scanner *s) {
    /* s->p is just past the opening quote. */
    while (s->p < s->end) {
        unsigned char c = (unsigned char)*s->p;
        if (c == '\\') {
            if (s->p + 1 >= s->end) {
                fail(s, "truncated escape");
                return false;
            }
            s->p += 2;
            continue;
        }
        s->p++;
        if (c == '"')
            return true;
    }
    fail(s, "unterminated string");
    return false;
}

static bool scan_value(scanner *s, optics_sc_json_doc *doc, size_t *capacity, uint32_t parent,
                       uint32_t depth);

static bool scan_container(scanner *s, optics_sc_json_doc *doc, size_t *capacity, uint32_t self,
                           uint32_t depth, bool is_object) {
    char close = is_object ? '}' : ']';
    s->p++; /* consume '{' or '[' */
    for (;;) {
        skip_ws(s);
        if (s->p >= s->end) {
            fail(s, is_object ? "unterminated object" : "unterminated array");
            return false;
        }
        if (*s->p == close) {
            s->p++;
            return true;
        }
        if (is_object) {
            if (*s->p != '"') {
                fail(s, "expected an object key");
                return false;
            }
            s->p++;
            const char *key_start = s->p;
            if (!scan_string_body(s))
                return false;
            if (!token_push(s, doc, capacity, OPTICS_SC_JSON_STRING, key_start, self))
                return false;
            /* Key contents only: exclude the closing quote. */
            doc->tokens[doc->count - 1].end = (uint32_t)(s->p - 1 - s->base);
            skip_ws(s);
            if (s->p >= s->end || *s->p != ':') {
                fail(s, "expected ':'");
                return false;
            }
            s->p++;
        }
        if (!scan_value(s, doc, capacity, self, depth + 1))
            return false;
        skip_ws(s);
        if (s->p < s->end && *s->p == ',') {
            s->p++;
            continue;
        }
        if (s->p < s->end && *s->p == close) {
            s->p++;
            return true;
        }
        fail(s, "expected ',' or a closing bracket");
        return false;
    }
}

static bool scan_value(scanner *s, optics_sc_json_doc *doc, size_t *capacity, uint32_t parent,
                       uint32_t depth) {
    if (depth > 512) {
        fail(s, "nesting too deep");
        return false;
    }
    skip_ws(s);
    if (s->p >= s->end) {
        fail(s, "unexpected end of input");
        return false;
    }
    char c = *s->p;
    if (c == '{' || c == '[') {
        bool is_object = c == '{';
        if (!token_push(s, doc, capacity, is_object ? OPTICS_SC_JSON_OBJECT : OPTICS_SC_JSON_ARRAY,
                        s->p, parent))
            return false;
        uint32_t self = doc->count - 1;
        if (!scan_container(s, doc, capacity, self, depth, is_object))
            return false;
        doc->tokens[self].end = (uint32_t)(s->p - s->base);
        return true;
    }
    if (c == '"') {
        s->p++;
        const char *start = s->p;
        if (!scan_string_body(s))
            return false;
        /* Contents only: start..end excludes the quotes. */
        if (!token_push(s, doc, capacity, OPTICS_SC_JSON_STRING, start, parent))
            return false;
        doc->tokens[doc->count - 1].end = (uint32_t)(s->p - 1 - s->base);
        doc->tokens[doc->count - 1].size = 1;
        return true;
    }
    const char *start = s->p;
    while (s->p < s->end) {
        char d = *s->p;
        if (d == ',' || d == '}' || d == ']' || d == ' ' || d == '\t' || d == '\n' || d == '\r')
            break;
        s->p++;
    }
    if (s->p == start) {
        fail(s, "expected a value");
        return false;
    }
    return token_push(s, doc, capacity, OPTICS_SC_JSON_PRIMITIVE, start, parent);
}

bool optics_sc_json_parse(optics_sc_json_doc *doc, const char *text, size_t length, char *error,
                          size_t error_size) {
    *doc = (optics_sc_json_doc){};
    if (error && error_size)
        error[0] = '\0';

    char *copy = malloc(length + 1);
    if (!copy) {
        if (error && error_size)
            (void)snprintf(error, error_size, "out of memory");
        return false;
    }
    memcpy(copy, text, length);
    copy[length] = '\0';
    doc->text = copy;

    scanner s = {
        .base = copy, .p = copy, .end = copy + length, .error = error, .error_size = error_size};
    size_t capacity = 0;
    if (!scan_value(&s, doc, &capacity, UINT32_MAX, 0)) {
        optics_sc_json_free(doc);
        return false;
    }
    skip_ws(&s);
    if (s.p != s.end) {
        fail(&s, "trailing bytes after the document");
        optics_sc_json_free(doc);
        return false;
    }
    return true;
}

void optics_sc_json_free(optics_sc_json_doc *doc) {
    free(doc->tokens);
    free(doc->text);
    *doc = (optics_sc_json_doc){};
}

/* First token at or after `from` whose start offset is >= `offset`, or count. */
static uint32_t lower_bound(const optics_sc_json_doc *doc, uint32_t from, uint32_t offset) {
    uint32_t lo = from;
    uint32_t hi = doc->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (doc->tokens[mid].start < offset)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

/* Index of the token following `token`'s whole subtree. */
static uint32_t next_after_subtree(const optics_sc_json_doc *doc, uint32_t token) {
    if (token >= doc->count)
        return doc->count;
    return lower_bound(doc, token + 1, doc->tokens[token].end);
}

bool optics_sc_json_raw(const optics_sc_json_doc *doc, uint32_t token, const char **out,
                        size_t *out_size) {
    if (token >= doc->count)
        return false;
    const optics_sc_json_token *t = &doc->tokens[token];
    if (out)
        *out = doc->text + t->start;
    if (out_size)
        *out_size = t->end - t->start;
    return true;
}

uint32_t optics_sc_json_object_get(const optics_sc_json_doc *doc, uint32_t object,
                                   const char *key) {
    if (object >= doc->count || doc->tokens[object].type != OPTICS_SC_JSON_OBJECT)
        return UINT32_MAX;
    size_t key_len = strlen(key);
    uint32_t limit = doc->tokens[object].end;
    uint32_t index = object + 1;
    while (index < doc->count && doc->tokens[index].start < limit) {
        const optics_sc_json_token *t = &doc->tokens[index];
        if (t->type == OPTICS_SC_JSON_STRING && (t->end - t->start) == key_len &&
            memcmp(doc->text + t->start, key, key_len) == 0) {
            uint32_t value = index + 1;
            return value < doc->count ? value : UINT32_MAX;
        }
        index = next_after_subtree(doc, index);
    }
    return UINT32_MAX;
}

uint32_t optics_sc_json_array_at(const optics_sc_json_doc *doc, uint32_t array, uint32_t index) {
    if (array >= doc->count || doc->tokens[array].type != OPTICS_SC_JSON_ARRAY)
        return UINT32_MAX;
    uint32_t limit = doc->tokens[array].end;
    uint32_t cursor = array + 1;
    for (uint32_t i = 0; i < index; ++i) {
        if (cursor >= doc->count || doc->tokens[cursor].start >= limit)
            return UINT32_MAX;
        cursor = next_after_subtree(doc, cursor);
    }
    if (cursor >= doc->count || doc->tokens[cursor].start >= limit)
        return UINT32_MAX;
    return cursor;
}

uint32_t optics_sc_json_path(const optics_sc_json_doc *doc, uint32_t root, const char *path) {
    uint32_t current = root;
    const char *cursor = path;
    while (*cursor && current != UINT32_MAX) {
        const char *dot = strchr(cursor, '.');
        size_t len = dot ? (size_t)(dot - cursor) : strlen(cursor);
        if (len == 0)
            return UINT32_MAX;
        bool numeric = true;
        for (size_t i = 0; i < len; ++i) {
            if (cursor[i] < '0' || cursor[i] > '9') {
                numeric = false;
                break;
            }
        }
        if (numeric) {
            uint32_t index = 0;
            for (size_t i = 0; i < len; ++i)
                index = index * 10u + (uint32_t)(cursor[i] - '0');
            current = optics_sc_json_array_at(doc, current, index);
        } else {
            char key[128];
            if (len >= sizeof key)
                return UINT32_MAX;
            memcpy(key, cursor, len);
            key[len] = '\0';
            current = optics_sc_json_object_get(doc, current, key);
        }
        if (!dot)
            break;
        cursor = dot + 1;
    }
    return current;
}

bool optics_sc_json_string(const optics_sc_json_doc *doc, uint32_t token, char *out,
                           size_t out_size) {
    if (token >= doc->count || doc->tokens[token].type != OPTICS_SC_JSON_STRING || out_size == 0)
        return false;
    const optics_sc_json_token *t = &doc->tokens[token];
    size_t written = 0;
    for (uint32_t i = t->start; i < t->end; ++i) {
        char c = doc->text[i];
        if (c == '\\' && i + 1 < t->end) {
            char escape = doc->text[++i];
            switch (escape) {
            case 'n':
                c = '\n';
                break;
            case 't':
                c = '\t';
                break;
            case 'r':
                c = '\r';
                break;
            case 'b':
                c = '\b';
                break;
            case 'f':
                c = '\f';
                break;
            case 'u': {
                /* Reflection identifiers are ASCII; decode \u00XX and pass
                 * anything wider through as '?', which no valid name needs. */
                unsigned value = 0;
                for (int k = 0; k < 4 && i + 1 < t->end; ++k) {
                    char hex = doc->text[++i];
                    value <<= 4;
                    if (hex >= '0' && hex <= '9')
                        value |= (unsigned)(hex - '0');
                    else if (hex >= 'a' && hex <= 'f')
                        value |= (unsigned)(hex - 'a' + 10);
                    else if (hex >= 'A' && hex <= 'F')
                        value |= (unsigned)(hex - 'A' + 10);
                }
                c = value < 0x80 ? (char)value : '?';
                break;
            }
            default:
                c = escape;
                break;
            }
        }
        if (written + 1 >= out_size)
            return false;
        out[written++] = c;
    }
    out[written] = '\0';
    return true;
}

bool optics_sc_json_int(const optics_sc_json_doc *doc, uint32_t token, int64_t *out) {
    const char *text = nullptr;
    size_t size = 0;
    if (!optics_sc_json_raw(doc, token, &text, &size) || size == 0)
        return false;
    char buffer[64];
    if (size >= sizeof buffer)
        return false;
    memcpy(buffer, text, size);
    buffer[size] = '\0';
    char *end = nullptr;
    long long value = strtoll(buffer, &end, 10);
    if (end == buffer)
        return false;
    *out = (int64_t)value;
    return true;
}

bool optics_sc_json_uint(const optics_sc_json_doc *doc, uint32_t token, uint32_t *out) {
    int64_t value = 0;
    if (!optics_sc_json_int(doc, token, &value) || value < 0)
        return false;
    *out = (uint32_t)value;
    return true;
}

bool optics_sc_json_bool(const optics_sc_json_doc *doc, uint32_t token) {
    const char *text = nullptr;
    size_t size = 0;
    return optics_sc_json_raw(doc, token, &text, &size) && size == 4 &&
           memcmp(text, "true", 4) == 0;
}

bool optics_sc_json_string_at(const optics_sc_json_doc *doc, uint32_t root, const char *path,
                              char *out, size_t out_size) {
    return optics_sc_json_string(doc, optics_sc_json_path(doc, root, path), out, out_size);
}

bool optics_sc_json_uint_at(const optics_sc_json_doc *doc, uint32_t root, const char *path,
                            uint32_t *out) {
    return optics_sc_json_uint(doc, optics_sc_json_path(doc, root, path), out);
}
