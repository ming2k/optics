/* face.c — font face loading (FreeType + HarfBuzz), slot management and
 * backend lifecycle for the text path. Font discovery itself (family →
 * file path + face index, per-codepoint fallback) lives behind the
 * platform layer in txt_platform_font.h (fontconfig on Linux, DirectWrite
 * on Windows, CoreText on macOS).
 *
 * Two weight slots (regular <=500, bold >500); each holds up to
 * MAX_FACES_PER_SLOT faces from the platform's ranked family query so
 * missing glyphs fall back through the chain. See text_internal.h for
 * the shared state. */

#include "text_internal.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/*  Diagnostics                                                        */
/* ------------------------------------------------------------------ */

void txt_logf(optics_text_ctx *t, optics_gfx_log_level level, const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    if (t && t->dev) {
        optics_gfx_device_log(t->dev, level, "glyph", "%s", buf);
    } else {
        fprintf(stderr, "[text] %s\n", buf);
    }
}

/* ------------------------------------------------------------------ */
/*  Face loading                                                       */
/* ------------------------------------------------------------------ */

/* Forward decl: txt_load_patch_face and txt_init_slot_faces both need the
 * family→generic-name map (custom families resolve through their fallback). */
static const char *family_fc(optics_text_family fam);
static const char *family_fc_ctx(const optics_text_ctx *t, optics_text_family fam);
static int txt_load_patch_face(optics_text_ctx *t, int slot_idx, uint32_t cp);

static bool face_load(optics_text_ctx *t, int slot_idx, int face_idx, uint32_t req_px) {
    txt_face *f = &t->slots[slot_idx].faces[face_idx];
    if (f->valid) {
        if (f->face_px != req_px)
            txt_face_set_px(f, req_px);
        return true;
    }
    if (f->mem_bytes && f->mem_size > 0) {
        if (FT_New_Memory_Face(t->ft, f->mem_bytes, (FT_Long)f->mem_size, f->index, &f->face) !=
            0) {
            txt_logf(t, OPTICS_GFX_LOG_ERROR, "FT_New_Memory_Face failed for custom face");
            return false;
        }
        /* Apply the slot's CSS weight to variable fonts' `wght` axis (ADR-0208)
         * so a single variable TTF renders all 5 weight tiers authentically. */
        if (FT_HAS_MULTIPLE_MASTERS(f->face)) {
            FT_MM_Var *mm = nullptr;
            if (FT_Get_MM_Var(f->face, &mm) == 0 && mm) {
                if (mm->num_axis > 0 && mm->num_axis <= 16) {
                    FT_Fixed coords[16];
                    bool has_wght = false;
                    float want = t->slots[slot_idx].weight;
                    if (!(want > 0.0f))
                        want = 400.0f;
                    for (FT_UInt a = 0; a < mm->num_axis; a++) {
                        coords[a] = mm->axis[a].def;
                        if (mm->axis[a].tag == FT_MAKE_TAG('w', 'g', 'h', 't')) {
                            FT_Fixed w = (FT_Fixed)(want * 65536.0f);
                            if (w < mm->axis[a].minimum)
                                w = mm->axis[a].minimum;
                            if (w > mm->axis[a].maximum)
                                w = mm->axis[a].maximum;
                            coords[a] = w;
                            has_wght = true;
                        }
                    }
                    if (has_wght)
                        FT_Set_Var_Design_Coordinates(f->face, mm->num_axis, coords);
                }
                FT_Done_MM_Var(t->ft, mm);
            }
        }
    } else if (f->path) {
        if (FT_New_Face(t->ft, f->path, f->index, &f->face) != 0) {
            txt_logf(t, OPTICS_GFX_LOG_ERROR, "FT_New_Face failed for %s", f->path);
            return false;
        }
    } else {
        return false;
    }
    if (FT_Set_Pixel_Sizes(f->face, 0, req_px) != 0) {
        FT_Done_Face(f->face);
        f->face = nullptr;
        return false;
    }
    f->face_px = req_px;
    f->units_per_em = (float)f->face->units_per_EM;
    if (f->units_per_em <= 0.0f)
        f->units_per_em = 1000.0f;
    f->ascent_em = (float)f->face->ascender / f->units_per_em;
    f->descent_em = (float)(-f->face->descender) / f->units_per_em;

    f->hb_font = hb_ft_font_create_referenced(f->face);
    if (!f->hb_font) {
        FT_Done_Face(f->face);
        f->face = nullptr;
        return false;
    }
    /* The initial size enters the retained-size LRU as its front entry so
     * ownership is uniform: the LRU slots own every hb_font/FT_Size,
     * f->hb_font aliases the front slot (see txt_face_set_px and the
     * destroy path). The face's own implicit size object backs slot 0
     * here (no FT_New_Size yet); a later miss recycles it normally. */
    f->size_px[0] = req_px;
    f->sizes[0] = nullptr; /* the face's implicit size: no explicit handle */
    f->size_fonts[0] = f->hb_font;
    /* hb-ft sets scale/ppem from the face's current size; keep its default so
     * advances track the pixel size (see txt_face_set_px). */
    f->valid = true;
    return true;
}

bool txt_ensure_face_loaded(optics_text_ctx *t, int slot_idx, int face_idx, uint32_t req_px) {
    if (slot_idx < 0 || slot_idx >= OPTICS_GFX_TEXT_NUM_FAMILIES * TXT_STYLE_SLOTS)
        return false;
    txt_face_slot *slot = &t->slots[slot_idx];
    if (face_idx < 0 || face_idx >= slot->count)
        return false;

    txt_face *f = &slot->faces[face_idx];
    if (f->valid) {
        if (f->face_px != req_px)
            txt_face_set_px(f, req_px);
        return true;
    }
    if (!face_load(t, slot_idx, face_idx, req_px)) {
        free(f->path); // RAW_ALLOC_OK(paired-platform)
        f->path = nullptr;
        f->mem_bytes = nullptr;
        f->mem_size = 0;
        if (f->charset) {
            txtp_charset_free(f->charset);
            f->charset = nullptr;
        }
        return false;
    }
    return true;
}

int txt_find_face_for_char(optics_text_ctx *t, int slot_idx, uint32_t cp) {
    txt_face_slot *slot = &t->slots[slot_idx];
    for (int i = 0; i < slot->count; i++) {
        const txt_face *f = &slot->faces[i];
        if (f->charset) {
            if (txtp_charset_has_char(f->charset, cp))
                return i;
        } else if (f->valid && f->face && FT_Get_Char_Index(f->face, cp) != 0) {
            return i;
        }
    }
    /* No loaded face (primary chain or existing patch) covers this
     * codepoint. Ask the platform layer for a covering font and lazily
     * load the top candidate as a patch face. This is what makes rare
     * coverage — CJK Extension-B/C/D/E, historic scripts, emoji —
     * render even when their fonts rank outside the top-8 family query
     * that fills the primary chain. Bounded by MAX_TOTAL_FACES; once
     * full, further uncovered codepoints fall through to face 0
     * (.notdef → tofu) rather than growing without limit. */
    int patch = txt_load_patch_face(t, slot_idx, cp);
    if (patch >= 0)
        return patch;
    return 0;
}

/* Lazily load a charset-targeted patch face for cp. Asks the platform
 * layer for the best installed font covering cp (biased towards the
 * slot's family/weight/italic) and appends it to slot->faces. Returns
 * the new face index, or -1 on failure / cap hit / no installed
 * coverage. */
static int txt_load_patch_face(optics_text_ctx *t, int slot_idx, uint32_t cp) {
    txt_face_slot *slot = &t->slots[slot_idx];
    if (slot->count >= MAX_TOTAL_FACES)
        return -1;

    /* Deliberately the plain generic family name, NOT the OPTICS_TEXT_FONT
     * override the primary chain honoured — patch queries stay on the
     * generic family so an env override cannot skew rare-codepoint
     * fallback (same semantics as before the platform split). */
    txtp_font_match m = {};
    if (!txt_platform_font_query_codepoint(family_fc_ctx(t, slot->family), slot->weight,
                                           slot->italic, cp, &m))
        return -1;

    /* Grow the heap array (doubling). The primary chain pre-allocated
     * MAX_FACES_PER_SLOT entries at init; patch loading starts from
     * slot->count. */
    if (slot->count >= slot->cap) {
        int newcap = slot->cap ? slot->cap * 2 : MAX_FACES_PER_SLOT;
        if (newcap > MAX_TOTAL_FACES)
            newcap = MAX_TOTAL_FACES;
        txt_face *nf = txt_realloc(t, slot->faces, (size_t)slot->cap * sizeof *nf,
                                   (size_t)newcap * sizeof *nf, "faces");
        if (!nf) {
            txtp_font_match_clear(&m);
            return -1;
        }
        memset(nf + slot->cap, 0, (size_t)(newcap - slot->cap) * sizeof *nf);
        slot->faces = nf;
        slot->cap = newcap;
    }
    if (slot->count >= slot->cap) { /* still at the hard cap */
        txtp_font_match_clear(&m);
        return -1;
    }

    txt_face *f = &slot->faces[slot->count];
    memset(f, 0, sizeof *f);
    f->path = m.path; /* steal both owned fields; the match is cleared below */
    m.path = nullptr;
    f->index = m.index;
    f->charset = m.charset;
    m.charset = nullptr;
    int new_idx = slot->count;
    txtp_font_match_clear(&m);

    /* Eagerly load the patch at the same baseline pixel size as the
     * primary chain; per-use size changes are applied by
     * txt_ensure_face_loaded → txt_face_set_px. */
    if (!face_load(t, slot_idx, new_idx, 16)) {
        txt_logf(t, OPTICS_GFX_LOG_WARN,
                 "charset patch face (%s) for U+%04X failed to load; "
                 "glyph will render as .notdef",
                 f->path ? f->path : "<unknown>", (unsigned)cp);
        free(f->path); // RAW_ALLOC_OK(paired-platform)
        f->path = nullptr;
        if (f->charset) {
            txtp_charset_free(f->charset);
            f->charset = nullptr;
        }
        memset(f, 0, sizeof *f);
        return -1;
    }

    slot->count++;

    txt_logf(t, OPTICS_GFX_LOG_INFO,
             "loaded charset patch face #%d (%s) for U+%04X; slot has %d face(s)", new_idx, f->path,
             (unsigned)cp, slot->count);
    return new_idx;
}

/* ------------------------------------------------------------------ */
/*  Slot initialisation via the platform family query                  */
/* ------------------------------------------------------------------ */

/* Map a resolved family to the generic family name to query. The
 * platform backends map these generic names to platform defaults
 * (fontconfig: native generic aliases; DirectWrite / CoreText: explicit
 * system fonts). */
static const char *family_fc(optics_text_family fam) {
    switch (fam) {
    case OPTICS_TEXT_FAMILY_SERIF:
        return "serif";
    case OPTICS_TEXT_FAMILY_MONO:
        return "monospace";
    case OPTICS_TEXT_FAMILY_SANS:
    default:
        return "sans-serif";
    }
}

static const char *family_fc_ctx(const optics_text_ctx *t, optics_text_family fam) {
    if (t && (uint32_t)fam >= OPTICS_TEXT_FAMILY_CUSTOM_BASE) {
        uint32_t idx = (uint32_t)fam - OPTICS_TEXT_FAMILY_CUSTOM_BASE;
        if (idx < t->custom_family_count)
            return family_fc(t->custom_families[idx].fallback);
    }
    return family_fc(fam);
}

static const txt_custom_face *pick_custom_face(const txt_custom_family *cf, float weight,
                                               bool italic) {
    const txt_custom_face *best = nullptr;
    float best_score = 1e9f;
    for (size_t i = 0; i < cf->face_count; i++) {
        const txt_custom_face *cand = &cf->faces[i];
        float italic_penalty = (cand->italic == italic) ? 0.0f : 10000.0f;
        float weight_delta = 0.0f;
        if (weight < cand->min_weight)
            weight_delta = cand->min_weight - weight;
        else if (weight > cand->max_weight)
            weight_delta = weight - cand->max_weight;
        float score = italic_penalty + weight_delta;
        if (!best || score < best_score) {
            best = cand;
            best_score = score;
        }
    }
    return best;
}

bool txt_init_slot_faces(optics_text_ctx *t, int slot_idx, float weight, bool italic,
                         optics_text_family family) {
    const bool is_custom = (uint32_t)family >= OPTICS_TEXT_FAMILY_CUSTOM_BASE;
    const txt_custom_family *cf = nullptr;
    if (is_custom) {
        uint32_t idx = (uint32_t)family - OPTICS_TEXT_FAMILY_CUSTOM_BASE;
        if (idx >= t->custom_family_count || t->custom_families[idx].face_count == 0)
            return false;
        cf = &t->custom_families[idx];
    }

    /* The OPTICS_TEXT_FONT env var overrides the default (sans-serif)
     * family only, so a custom font never silently replaces serif/mono. */
    const char *fam = is_custom ? family_fc(cf->fallback) : family_fc(family);
    if (family == OPTICS_TEXT_FAMILY_SANS) {
        const char *env = getenv("OPTICS_TEXT_FONT");
        if (env && *env)
            fam = env;
    }

    int platform_budget = is_custom ? (MAX_FACES_PER_SLOT - 1) : MAX_FACES_PER_SLOT;
    txtp_font_list *list = txt_platform_font_query_family(fam, weight, italic, platform_budget);
    if (!list && !is_custom)
        return false;

    txt_face_slot *slot = &t->slots[slot_idx];
    /* Free any prior heap array (re-init path) and pre-allocate the
     * primary chain. Patch faces grow this array later via
     * txt_load_patch_face, up to MAX_TOTAL_FACES. */
    txt_free(t, slot->faces, "faces");
    slot->faces = txt_alloc(t, (size_t)MAX_FACES_PER_SLOT * sizeof *slot->faces, "faces");
    if (!slot->faces) {
        if (list)
            txtp_font_list_free(list);
        return false;
    }
    memset(slot->faces, 0, (size_t)MAX_FACES_PER_SLOT * sizeof *slot->faces);
    slot->cap = MAX_FACES_PER_SLOT;
    slot->count = 0;
    slot->family = family;
    slot->weight = weight;
    slot->italic = italic;

    if (is_custom) {
        const txt_custom_face *best = pick_custom_face(cf, weight, italic);
        if (best) {
            txt_face *f = &slot->faces[slot->count++];
            f->mem_bytes = best->bytes;
            f->mem_size = best->size;
            f->index = best->index;
            f->charset = nullptr;
        }
    }

    if (list) {
        for (int i = 0; i < list->count && slot->count < MAX_FACES_PER_SLOT; i++) {
            txtp_font_match *m = &list->matches[i];
            if (!m->path)
                continue;

            txt_face *f = &slot->faces[slot->count];
            f->path = m->path; /* steal; txtp_font_list_free skips NULLed fields */
            m->path = nullptr;

            /* The platform face index carries the chosen TTC member and, for
             * variable fonts under fontconfig, the requested named instance in
             * the high bits (Regular = 0x40000, Bold = 0x70000). Passing 0 to
             * FT_New_Face would load the default instance, so a bold run would
             * render at regular — forward the index instead. */
            f->index = m->index;

            f->charset = m->charset;
            m->charset = nullptr;

            slot->count++;
        }
        txtp_font_list_free(list);
    }

    if (slot->count == 0)
        return false;

    /* Eagerly load every fallback face, not just the primary.
     *
     * FT_New_Face on a large CJK font (Noto Sans CJK ~20 MB) takes
     * 50-200 ms; with up to MAX_FACES_PER_SLOT fallbacks in the slot,
     * the lazy-load path made the first render of any CJK glyph stall
     * for ~1 s inside glyph_draw — a visible multi-frame freeze on
     * the first frame containing CJK text (observed in a real consumer
     * whose frame deadline was 3 s).
     *
     * Loading every face at init pays the cost once, inside the
     * consumer's init phase before any frame deadline is armed.
     * Subsequent renders only pay the FT_Set_Pixel_Sizes
     * delta, which is sub-millisecond. A failed face load is logged
     * and skipped — the primary face is required, fallbacks are best
     * effort. */
    for (int i = 0; i < slot->count; i++) {
        if (!face_load(t, slot_idx, i, 16)) {
            txt_logf(t, OPTICS_GFX_LOG_WARN,
                     "fallback face #%d (%s) failed to load; "
                     "glyphs missing from this face will fall through to the next",
                     i, slot->faces[i].path ? slot->faces[i].path : "<unknown>");
            if (i == 0)
                return false; /* primary face is mandatory */
        }
    }

    return true;
}

/* ------------------------------------------------------------------ */
/*  Init / shutdown                                                    */
/* ------------------------------------------------------------------ */

optics_text_ctx *txt_engine_init(optics_gfx_device *dev) {
    /* The context itself precedes any device association, so it takes a plain
     * zeroed allocation; everything it owns afterwards goes through txt_alloc. */
    optics_text_ctx *t = calloc(1, sizeof *t); // RAW_ALLOC_OK(paired-platform)
    if (!t) {
        txt_logf(t, OPTICS_GFX_LOG_ERROR, "out of memory");
        return nullptr;
    }
    /* Retained, matching the canvas discipline: the atlas image and the
     * nearest sampler are released at shutdown and must never see a dead
     * device. optics_gfx_device_retain is NULL-safe. */
    t->dev = optics_gfx_device_retain(dev);
    txt_observe_acquire(t, "context", 0);

    if (FT_Init_FreeType(&t->ft) != 0) {
        txt_logf(t, OPTICS_GFX_LOG_ERROR, "FT_Init_FreeType failed");
        goto fail;
    }

    /* Slot 0 is the "regular" sans-serif face. The weight argument is on
     * the CSS 1–1000 scale the platform backends interpret (400 = regular,
     * 500 = medium, 700 = bold), NOT fontconfig's own FC_WEIGHT_* constants.
     * Passing FC_WEIGHT_REGULAR (= 80) here used to make fontconfig match
     * the THIN face (80 < 150), so every glyph looked starved — especially
     * CJK, which has more strokes to fill the same em box. */
    t->default_family = OPTICS_TEXT_FAMILY_SANS;
    if (!txt_init_slot_faces(t, 0, 400.0f, false, OPTICS_TEXT_FAMILY_SANS)) {
        txt_logf(t, OPTICS_GFX_LOG_ERROR, "no regular font available");
        goto fail;
    }

    t->hb_buf = hb_buffer_create();
    if (!t->hb_buf) {
        txt_logf(t, OPTICS_GFX_LOG_ERROR, "hb_buffer_create failed");
        goto fail;
    }

    /* Glyph cache: bounded open-addressing table with LRU eviction at
     * OPTICS_TEXT_HASH_CAP. Sized to start small (grows on demand up to the
     * cap); eviction only fires when the working set genuinely exceeds
     * the cap, which is rare even for long CJK sessions. */
    t->cache = glyph_cache_new(t->dev, OPTICS_TEXT_HASH_INIT, OPTICS_TEXT_HASH_CAP);
    if (!t->cache) {
        txt_logf(t, OPTICS_GFX_LOG_ERROR, "glyph cache alloc failed");
        goto fail;
    }

    {
        optics_gfx_sampler_desc sd = OPTICS_GFX_SAMPLER_DESC_INIT;
        sd.mag_filter = OPTICS_GFX_FILTER_NEAREST;
        sd.min_filter = OPTICS_GFX_FILTER_NEAREST;
        sd.mipmap_mode = OPTICS_GFX_FILTER_NEAREST;
        sd.address_u = OPTICS_GFX_ADDRESS_CLAMP_TO_EDGE;
        sd.address_v = OPTICS_GFX_ADDRESS_CLAMP_TO_EDGE;
        sd.address_w = OPTICS_GFX_ADDRESS_CLAMP_TO_EDGE;
        if (optics_gfx_sampler_create(t->dev, &sd, &t->nearest_sampler) != OPTICS_GFX_OK)
            t->nearest_sampler = nullptr;
    }

    if (!txt_atlas_init(t)) {
        txt_logf(t, OPTICS_GFX_LOG_ERROR, "atlas init failed");
        goto fail;
    }

    {
        txt_face *f = &t->slots[0].faces[0];
        FT_UInt gi = FT_Get_Char_Index(f->face, 'A');
        if (gi && FT_Load_Glyph(f->face, gi, FT_LOAD_DEFAULT) == 0 &&
            FT_Render_Glyph(f->face->glyph, FT_RENDER_MODE_NORMAL) == 0) {
            FT_Bitmap *b = &f->face->glyph->bitmap;
            txt_logf(t, OPTICS_GFX_LOG_INFO,
                     "%s (upem=%d, packed R8 atlas %dx%d, glyph 'A' = %dx%d, %d fallback face(s))",
                     f->path, (int)f->units_per_em, ATLAS_W, ATLAS_H, (int)b->width, (int)b->rows,
                     t->slots[0].count - 1);
        } else {
            txt_logf(t, OPTICS_GFX_LOG_WARN,
                     "%s (upem=%d, packed R8 atlas %dx%d, WARNING: glyph 'A' render failed, %d "
                     "fallback face(s))",
                     f->path, (int)f->units_per_em, ATLAS_W, ATLAS_H, t->slots[0].count - 1);
        }
    }
    return t;

fail:
    txt_engine_shutdown(t);
    return nullptr;
}

void txt_engine_shutdown(optics_text_ctx *t) {
    if (!t)
        return;
    /* Context-scope drain point (ADR-0129). Emitted before the device
     * reference is dropped, so the row is still nameable and the device
     * ledger still exists to receive it. */
    txt_observe_release(t, "context", 0);
    txt_atlas_destroy(t);
    glyph_cache_destroy(t->cache);
    t->cache = nullptr;
    txt_layout_cache_reset(t);
    txt_paragraph_release_all(t);
    /* Already freed by the callees above on most paths; these are the belt-and-
     * braces frees for a context that never reached them. Routed through the
     * funnel so they match the allocation. */
    txt_free(t, t->layout_buf, "layout");
    txt_free(t, t->atlas_upload_scratch, "atlas_scratch");
    txt_free(t, t->runs_buf, "run_buf");
    txt_free(t, t->run_levels_buf, "run_levels_buf");
    txt_itemize_release_scratch(t);
    if (t->nearest_sampler)
        optics_gfx_sampler_release(t->nearest_sampler);
    if (t->hb_buf)
        hb_buffer_destroy(t->hb_buf);
    for (int s = 0; s < OPTICS_GFX_TEXT_NUM_FAMILIES * TXT_STYLE_SLOTS; s++) {
        txt_face_slot *slot = &t->slots[s];
        for (int i = 0; i < slot->count; i++) {
            txt_face *f = &slot->faces[i];
            /* Retained size LRU: each slot owns an FT_Size and an hb_font
             * (hb-ft bakes the ppem into the font object, so one hb_font
             * per size). f->hb_font is only an alias for slot 0 and is
             * never destroyed here. */
            for (int k = 0; k < TXT_FACE_SIZE_LRU; k++) {
                if (f->size_fonts[k]) {
                    hb_font_destroy(f->size_fonts[k]);
                    f->size_fonts[k] = nullptr;
                }
                if (f->sizes[k]) {
                    /* FT_Done_Size deactivates if current; safe while the
                     * face is still alive. */
                    FT_Done_Size(f->sizes[k]);
                    f->sizes[k] = nullptr;
                }
                f->size_px[k] = 0;
            }
            f->hb_font = nullptr; /* alias only; ownership was in the slots */
            if (f->face)
                FT_Done_Face(f->face);
            if (f->charset)
                txtp_charset_free(f->charset);
            free(f->path); // RAW_ALLOC_OK(paired-platform)
        }
        txt_free(t, slot->faces, "faces");
        slot->faces = nullptr;
        slot->count = slot->cap = 0;
    }
    /* Free owned custom font buffers AFTER every FT_Done_Face above so
     * FreeType memory faces never observe freed memory (ADR-0208). */
    for (uint32_t c = 0; c < t->custom_family_count; c++) {
        txt_custom_family *cf = &t->custom_families[c];
        for (size_t j = 0; j < cf->face_count; j++)
            txt_free(t, cf->faces[j].bytes, "custom_font");
        txt_free(t, cf->faces, "custom_font");
        cf->faces = nullptr;
        cf->face_count = 0;
    }
    t->custom_family_count = 0;
    if (t->ft)
        FT_Done_FreeType(t->ft);
    /* Released last: the atlas image and sampler releases above dereference
     * the device (retire queue / bindless heap), so it must outlive them. */
    optics_gfx_device_release(t->dev);
    free(t); // RAW_ALLOC_OK(paired-platform)
}

/* ------------------------------------------------------------------ */
/*  Public lifecycle (<optics/text.h>)                            */
/* ------------------------------------------------------------------ */

optics_gfx_result optics_text_create(const optics_text_desc *desc, optics_text_ctx **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;

    optics_gfx_device *dev = desc ? desc->device : nullptr;
    float scale = (desc && desc->scale > 0.0f) ? desc->scale : 1.0f;

    /* Try the real backend; on any failure fall back to a measure-only
     * monospace context so callers never branch on backend availability. */
    optics_text_ctx *t = txt_engine_init(dev);
    if (t) {
        t->has_backend = true;
    } else {
        t = calloc(1, sizeof *t); // RAW_ALLOC_OK(paired-platform)
        if (!t)
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        t->dev = optics_gfx_device_retain(dev);
        t->has_backend = false;
    }
    atomic_init(&t->ref_count, 1u);
    t->scale = scale;
    *out = t;
    return OPTICS_GFX_OK;
}

optics_text_ctx *optics_text_retain(optics_text_ctx *t) {
    if (!t)
        return nullptr;
    atomic_fetch_add_explicit(&t->ref_count, 1u, memory_order_relaxed);
    return t;
}

void optics_text_release(optics_text_ctx *t) {
    if (!t)
        return;
    if (atomic_fetch_sub_explicit(&t->ref_count, 1u, memory_order_acq_rel) != 1u)
        return;
    txt_engine_shutdown(t);
}

optics_gfx_result optics_text_register_font_family(optics_text_ctx *t,
                                                   const optics_text_font_family_desc *desc,
                                                   optics_text_family *out_family) {
    if (!t || !desc || !out_family || !desc->faces || desc->face_count == 0 ||
        desc->face_count > OPTICS_TEXT_MAX_FACES_PER_FAMILY)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out_family = OPTICS_TEXT_FAMILY_DEFAULT;
    if (!t->has_backend || !t->ft)
        return OPTICS_GFX_ERROR_UNSUPPORTED;
    if (t->custom_family_count >= OPTICS_TEXT_MAX_CUSTOM_FAMILIES)
        return OPTICS_GFX_ERROR_OUT_OF_RANGE;

    txt_custom_face *faces = txt_alloc(t, desc->face_count * sizeof *faces, "custom_font");
    if (!faces)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    memset(faces, 0, desc->face_count * sizeof *faces);

    for (size_t i = 0; i < desc->face_count; i++) {
        const optics_text_font_face_desc *in = &desc->faces[i];
        if (!in->bytes || in->size == 0) {
            for (size_t k = 0; k < i; k++)
                txt_free(t, faces[k].bytes, "custom_font");
            txt_free(t, faces, "custom_font");
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        }
        /* Validate the font bytes up front via FreeType so malformed assets
         * fail synchronously at registration rather than mid-frame. */
        FT_Face probe = nullptr;
        if (FT_New_Memory_Face(t->ft, in->bytes, (FT_Long)in->size, (FT_Long)in->face_index,
                               &probe) != 0) {
            for (size_t k = 0; k < i; k++)
                txt_free(t, faces[k].bytes, "custom_font");
            txt_free(t, faces, "custom_font");
            return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
        }
        float weight = in->weight;
        if (!(weight > 0.0f)) {
            const TT_OS2 *os2 = (const TT_OS2 *)FT_Get_Sfnt_Table(probe, FT_SFNT_OS2);
            if (os2 && os2->usWeightClass >= 100 && os2->usWeightClass <= 900)
                weight = (float)os2->usWeightClass;
            else
                weight = (probe->style_flags & FT_STYLE_FLAG_BOLD) ? 700.0f : 400.0f;
        }
        float min_weight = weight;
        float max_weight = weight;
        if (FT_HAS_MULTIPLE_MASTERS(probe)) {
            FT_MM_Var *mm = nullptr;
            if (FT_Get_MM_Var(probe, &mm) == 0 && mm) {
                for (FT_UInt a = 0; a < mm->num_axis; a++) {
                    if (mm->axis[a].tag == FT_MAKE_TAG('w', 'g', 'h', 't')) {
                        min_weight = (float)mm->axis[a].minimum / 65536.0f;
                        max_weight = (float)mm->axis[a].maximum / 65536.0f;
                        break;
                    }
                }
                FT_Done_MM_Var(t->ft, mm);
            }
        }
        bool italic = in->italic || ((probe->style_flags & FT_STYLE_FLAG_ITALIC) != 0);
        FT_Done_Face(probe);

        uint8_t *copy = txt_alloc(t, in->size, "custom_font");
        if (!copy) {
            for (size_t k = 0; k < i; k++)
                txt_free(t, faces[k].bytes, "custom_font");
            txt_free(t, faces, "custom_font");
            return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
        }
        memcpy(copy, in->bytes, in->size);
        faces[i].bytes = copy;
        faces[i].size = in->size;
        faces[i].index = (FT_Long)in->face_index;
        faces[i].weight = weight;
        faces[i].min_weight = min_weight;
        faces[i].max_weight = max_weight;
        faces[i].italic = italic;
    }

    optics_text_family fallback = desc->fallback;
    if (fallback != OPTICS_TEXT_FAMILY_SANS && fallback != OPTICS_TEXT_FAMILY_SERIF &&
        fallback != OPTICS_TEXT_FAMILY_MONO)
        fallback = OPTICS_TEXT_FAMILY_SANS;

    uint32_t idx = t->custom_family_count++;
    t->custom_families[idx].faces = faces;
    t->custom_families[idx].face_count = desc->face_count;
    t->custom_families[idx].fallback = fallback;
    *out_family = (optics_text_family)(OPTICS_TEXT_FAMILY_CUSTOM_BASE + idx);
    return OPTICS_GFX_OK;
}

void optics_text_get_stats(const optics_text_ctx *t, optics_text_stats *out) {
    if (!out)
        return;
    optics_text_stats zero = {};
    *out = zero;
    if (!t)
        return;
    if (t->cache) {
        glyph_cache_stats gs;
        glyph_cache_get_stats(t->cache, &gs);
        out->glyph_cap = gs.cap;
        out->glyph_count = gs.count;
        out->glyph_max_cap = gs.max_cap;
        out->glyph_hits = gs.hits;
        out->glyph_misses = gs.misses;
        out->glyph_evictions = gs.evictions;
        out->glyph_invalidations = gs.invalidations;
        out->glyph_grows = gs.grows;
    }
    out->atlas_clears = t->atlas_clears;
    out->atlas_pages = t->atlas_page_count;
    out->atlas_uploads = t->atlas_uploads;
    out->layout_cap = t->layout_entries_cap;
    out->layout_live = t->layout_entries_live;
    txt_paragraph_stats(t, out);
}
