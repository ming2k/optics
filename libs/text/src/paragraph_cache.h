#ifndef OPTICS_TEXT_PARAGRAPH_CACHE_H
#define OPTICS_TEXT_PARAGRAPH_CACHE_H

#include <optics/text.h>

/* Borrowed inputs for one layout. The same key is used for probing and
 * insertion, before the caller can change any style or span. */
typedef struct txt_para_key {
    const optics_text_paragraph_opts *opts;
    const optics_text_style *style;
    float scale;
    uint32_t shaping_gen;
    uint32_t hash;
} txt_para_key;

/* Complete geometry, independent of paint and caller buffer capacities. */
typedef struct txt_para_geometry {
    optics_text_line *lines;
    uint32_t line_count;
    optics_text_line_run *runs;
    uint32_t run_count;
    float width;
    float height;
    bool truncated;
} txt_para_geometry;

[[nodiscard]] txt_para_key txt_para_cache_key(const optics_text_ctx *t,
                                              const optics_text_paragraph_opts *opts,
                                              const optics_text_style *style);
/* A hit borrows the cache's arrays until the next insertion or compaction. */
[[nodiscard]] const txt_para_geometry *txt_para_cache_lookup(optics_text_ctx *t,
                                                             const txt_para_key *key);
void txt_para_cache_insert(optics_text_ctx *t, const txt_para_key *key,
                           const txt_para_geometry *geometry);
void txt_para_cache_release(optics_text_ctx *t);

#endif
