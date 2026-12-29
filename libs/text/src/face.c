/* face.c — font face loading (FreeType + HarfBuzz), slot management and
 * backend lifecycle for the text path. Font discovery itself (family →
 * file path + face index, per-codepoint fallback) lives behind the
 * platform layer in txt_platform_font.h (fontconfig on Linux, DirectWrite
 * on Windows, CoreText on macOS, AFontMatcher on Android).
 *
 * Two weight slots (regular <=500, bold >500); each holds up to
 * MAX_FACES_PER_SLOT faces from the platform's ranked family query so
 * missing glyphs fall back through the chain. See text_internal.h for
 * the shared state. */

#include "paragraph_cache.h"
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
        optics_gfx_device_log(t->dev, level, "text", "%s", buf);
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

/* Android supplies the matched design coordinates. Custom fonts use the
 * slot's CSS weight on their wght axis (ADR-0208). All other axes retain
 * the font's default. FreeType resolves named instances via the face index. */
static void apply_instance(optics_text_ctx *t, const txt_face *f, float weight) {
    if ((!f->mem_bytes && !f->match.axis_count) || !FT_HAS_MULTIPLE_MASTERS(f->face))
        return;
    FT_MM_Var *mm = nullptr;
    if (FT_Get_MM_Var(f->face, &mm) != 0 || !mm)
        return;
    const txtp_axis custom = {FT_MAKE_TAG('w', 'g', 'h', 't'), weight > 0 ? weight : 400};
    const txtp_axis *axes = f->mem_bytes ? &custom : f->match.axes;
    const size_t count = f->mem_bytes ? 1 : f->match.axis_count;
    FT_Fixed *coords = txt_alloc(t, mm->num_axis * sizeof *coords, "axes");
    if (coords) {
        bool changed = false;
        for (FT_UInt a = 0; a < mm->num_axis; ++a) {
            const FT_Var_Axis *axis = &mm->axis[a];
            coords[a] = axis->def;
            for (size_t i = 0; i < count; ++i) {
                if (axes[i].tag != axis->tag)
                    continue;
                const double fixed = (double)axes[i].value * 65536.0;
                coords[a] = (FT_Fixed)fmin(axis->maximum, fmax(axis->minimum, fixed));
                changed = true;
                break;
            }
        }
        if (changed)
            FT_Set_Var_Design_Coordinates(f->face, mm->num_axis, coords);
        txt_free(t, coords, "axes");
    }
    FT_Done_MM_Var(t->ft, mm);
}

static bool face_load(optics_text_ctx *t, int slot_idx, int face_idx, uint32_t req_px) {
    txt_face *f = &t->slots[slot_idx].faces[face_idx];
    if (f->valid) {
        if (f->face_px != req_px)
            txt_face_set_px(f, req_px);
        return true;
    }
    if (f->mem_bytes && f->mem_size > 0) {
        if (FT_New_Memory_Face(t->ft, f->mem_bytes, (FT_Long)f->mem_size, f->match.index,
                               &f->face) != 0) {
            txt_logf(t, OPTICS_GFX_LOG_ERROR, "FT_New_Memory_Face failed for custom face");
            return false;
        }
    } else if (f->match.path) {
        if (FT_New_Face(t->ft, f->match.path, f->match.index, &f->face) != 0) {
            txt_logf(t, OPTICS_GFX_LOG_ERROR, "FT_New_Face failed for %s", f->match.path);
            return false;
        }
    } else {
        return false;
    }
    apply_instance(t, f, t->slots[slot_idx].weight);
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
        txtp_font_match_clear(&f->match);
        f->mem_bytes = nullptr;
        f->mem_size = 0;
        return false;
    }
    return true;
}

int txt_find_face_for_char(optics_text_ctx *t, int slot_idx, uint32_t cp) {
    txt_face_slot *slot = &t->slots[slot_idx];
    for (int i = 0; i < slot->count; i++) {
        const txt_face *f = &slot->faces[i];
        if (f->match.charset) {
            if (txtp_charset_has_char(f->match.charset, cp))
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
    *f = (txt_face){.match = m};
    int new_idx = slot->count;

    /* Eagerly load the patch at the same baseline pixel size as the
     * primary chain; per-use size changes are applied by
     * txt_ensure_face_loaded → txt_face_set_px. */
    if (!face_load(t, slot_idx, new_idx, 16)) {
        txt_logf(t, OPTICS_GFX_LOG_WARN,
                 "charset patch face (%s) for U+%04X failed to load; "
                 "glyph will render as .notdef",
                 f->match.path ? f->match.path : "<unknown>", (unsigned)cp);
        txtp_font_match_clear(&f->match);
        memset(f, 0, sizeof *f);
        return -1;
    }

    slot->count++;

    txt_logf(t, OPTICS_GFX_LOG_INFO,
             "loaded charset patch face #%d (%s) for U+%04X; slot has %d face(s)", new_idx,
             f->match.path, (unsigned)cp, slot->count);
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
    uint32_t visited = 0;
    while (t) {
        uint32_t idx = 0, gen = 0;
        if (!txt_decode_custom_family(fam, &idx, &gen))
            break;
        if (visited & (1u << idx))
            return family_fc(OPTICS_TEXT_FAMILY_SANS);
        visited |= (1u << idx);
        const txt_custom_family *cf = &t->custom_families[idx];
        if (!cf->active || cf->generation != gen)
            return family_fc(OPTICS_TEXT_FAMILY_SANS);
        fam = cf->fallback;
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

static void txt_teardown_face_slot(optics_text_ctx *t, int slot_idx) {
    txt_face_slot *slot = &t->slots[slot_idx];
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
        txtp_font_match_clear(&f->match);
    }
    txt_free(t, slot->faces, "faces");
    slot->faces = nullptr;
    slot->count = slot->cap = 0;
    slot->family = OPTICS_TEXT_FAMILY_DEFAULT;
    slot->weight = 0.0f;
    slot->italic = false;
}

bool txt_init_slot_faces(optics_text_ctx *t, int slot_idx, float weight, bool italic,
                         optics_text_family family) {
    /* Walk the ordered custom fallback chain (if any) down to its terminal
     * generic family (ADR-0228). Cycles are impossible by construction because
     * registration only accepts already-live families; `visited` is defense in
     * depth. */
    const txt_custom_face *chain[MAX_FACES_PER_SLOT];
    int chain_count = 0;
    optics_text_family terminal = family;
    bool is_custom = false;
    uint32_t visited = 0;
    while (true) {
        uint32_t idx = 0, gen = 0;
        if (!txt_decode_custom_family(terminal, &idx, &gen))
            break;
        is_custom = true;
        if (visited & (1u << idx)) {
            terminal = OPTICS_TEXT_FAMILY_SANS;
            break;
        }
        visited |= (1u << idx);
        const txt_custom_family *cf = &t->custom_families[idx];
        if (!cf->active || cf->generation != gen || cf->face_count == 0) {
            if (chain_count == 0)
                return false;
            terminal = OPTICS_TEXT_FAMILY_SANS;
            break;
        }
        const txt_custom_face *best = pick_custom_face(cf, weight, italic);
        if (best && chain_count < MAX_FACES_PER_SLOT)
            chain[chain_count++] = best;
        terminal = cf->fallback;
    }

    /* The OPTICS_TEXT_FONT env var overrides the default (sans-serif)
     * family only, so a custom font never silently replaces serif/mono. */
    const char *fam = family_fc(terminal);
    if (family == OPTICS_TEXT_FAMILY_SANS) {
        const char *env = getenv("OPTICS_TEXT_FONT");
        if (env && *env)
            fam = env;
    }

    int platform_budget = MAX_FACES_PER_SLOT - chain_count;
    txtp_font_list *list = nullptr;
    if (platform_budget > 0) {
        list = txt_platform_font_query_family(fam, weight, italic, platform_budget);
        if (!list && !is_custom)
            return false;
    }

    txt_face_slot *slot = &t->slots[slot_idx];
    /* Tear down any prior faces cleanly before pre-allocating the primary
     * chain. Patch faces grow this array later via txt_load_patch_face, up to
     * MAX_TOTAL_FACES. */
    txt_teardown_face_slot(t, slot_idx);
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

    for (int i = 0; i < chain_count && slot->count < MAX_FACES_PER_SLOT; i++) {
        txt_face *f = &slot->faces[slot->count++];
        f->mem_bytes = chain[i]->bytes;
        f->mem_size = chain[i]->size;
        f->match.index = chain[i]->index;
        f->match.charset = nullptr;
    }

    if (list) {
        for (int i = 0; i < list->count && slot->count < MAX_FACES_PER_SLOT; i++) {
            txtp_font_match *m = &list->matches[i];
            if (!m->path)
                continue;

            slot->faces[slot->count++].match = *m;
            *m = (txtp_font_match){};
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
     * for ~1 s inside optics_text_draw — a visible multi-frame freeze on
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
                     i, slot->faces[i].match.path ? slot->faces[i].match.path : "<unknown>");
            if (i == 0)
                return false; /* primary face is mandatory */
        }
    }

    return true;
}

/* ------------------------------------------------------------------ */
/*  Init / shutdown                                                    */
/* ------------------------------------------------------------------ */

static bool txt_engine_init(optics_text_ctx *t) {
    if (FT_Init_FreeType(&t->ft) != 0) {
        txt_logf(t, OPTICS_GFX_LOG_ERROR, "FT_Init_FreeType failed");
        return false;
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
        return false;
    }

    t->hb_buf = hb_buffer_create();
    if (!t->hb_buf) {
        txt_logf(t, OPTICS_GFX_LOG_ERROR, "hb_buffer_create failed");
        return false;
    }

    /* Glyph cache: bounded open-addressing table with LRU eviction at
     * OPTICS_TEXT_HASH_CAP. Sized to start small (grows on demand up to the
     * cap); eviction only fires when the working set genuinely exceeds
     * the cap, which is rare even for long CJK sessions. */
    t->cache = glyph_cache_new(t->dev, OPTICS_TEXT_HASH_INIT, OPTICS_TEXT_HASH_CAP);
    if (!t->cache) {
        txt_logf(t, OPTICS_GFX_LOG_ERROR, "glyph cache alloc failed");
        return false;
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
        return false;
    }

    {
        txt_face *f = &t->slots[0].faces[0];
        FT_UInt gi = FT_Get_Char_Index(f->face, 'A');
        if (gi && FT_Load_Glyph(f->face, gi, FT_LOAD_DEFAULT) == 0 &&
            FT_Render_Glyph(f->face->glyph, FT_RENDER_MODE_NORMAL) == 0) {
            FT_Bitmap *b = &f->face->glyph->bitmap;
            txt_logf(t, OPTICS_GFX_LOG_INFO,
                     "%s (upem=%d, packed R8 atlas %dx%d, glyph 'A' = %dx%d, %d fallback face(s))",
                     f->match.path, (int)f->units_per_em, ATLAS_W, ATLAS_H, (int)b->width,
                     (int)b->rows, t->slots[0].count - 1);
        } else {
            txt_logf(t, OPTICS_GFX_LOG_WARN,
                     "%s (upem=%d, packed R8 atlas %dx%d, WARNING: glyph 'A' render failed, %d "
                     "fallback face(s))",
                     f->match.path, (int)f->units_per_em, ATLAS_W, ATLAS_H, t->slots[0].count - 1);
        }
    }
    return true;
}

static void txt_engine_shutdown(optics_text_ctx *t) {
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
    for (int s = 0; s < OPTICS_GFX_TEXT_NUM_FAMILIES * TXT_STYLE_SLOTS; s++)
        txt_teardown_face_slot(t, s);
    /* Free owned custom font buffers AFTER every FT_Done_Face above so
     * FreeType memory faces never observe freed memory (ADR-0208, ADR-0228). */
    for (uint32_t c = 0; c < OPTICS_TEXT_MAX_CUSTOM_FAMILIES; c++) {
        txt_custom_family *cf = &t->custom_families[c];
        if (!cf->active)
            continue;
        for (size_t j = 0; j < cf->face_count; j++)
            txt_free(t, cf->faces[j].bytes, "custom_font");
        txt_free(t, cf->faces, "custom_font");
        cf->active = false;
        cf->faces = nullptr;
        cf->face_count = 0;
    }
    if (t->ft)
        FT_Done_FreeType(t->ft);
}

/* ------------------------------------------------------------------ */
/*  Public lifecycle (<optics/text.h>)                            */
/* ------------------------------------------------------------------ */

optics_gfx_result optics_text_create(const optics_text_desc *desc, optics_text_ctx **out) {
    if (!out)
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    *out = nullptr;

    optics_gfx_device *dev = desc ? desc->device : nullptr;
    float scale = (desc && isfinite(desc->scale) && desc->scale > 0.0f) ? desc->scale : 1.0f;

    optics_text_ctx *t = optics_context_alloc(dev, sizeof *t, "text/core", "context");
    if (!t)
        return OPTICS_GFX_ERROR_OUT_OF_MEMORY;
    t->dev = optics_gfx_device_retain(dev);
    if (txt_engine_init(t)) {
        t->has_backend = true;
    } else {
        /* Keep the same allocation and device reference for monospace
         * measurement after unwinding the partially initialized backend. */
        txt_engine_shutdown(t);
        memset(t, 0, sizeof *t);
        t->dev = dev;
    }
    atomic_init(&t->ref_count, 1u);
    t->scale = scale;
    t->spacing = txt_default_spacing();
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
    optics_gfx_device *dev = t->dev;
    txt_engine_shutdown(t);
    optics_context_free(dev, t, "text/core", "context");
    optics_gfx_device_release(dev);
}

typedef struct txt_glyph_evict_ctx {
    glyph_cache *cache;
    uint32_t custom_family_mask;
} txt_glyph_evict_ctx;

static bool evict_custom_family_glyph(glyph_entry *e, void *ctx_ptr) {
    txt_glyph_evict_ctx *ctx = (txt_glyph_evict_ctx *)ctx_ptr;
    int fam_idx = (e->face_id >> 8) / TXT_STYLE_SLOTS;
    if (fam_idx >= 3) {
        uint32_t c = (uint32_t)(fam_idx - 3);
        if (c < OPTICS_TEXT_MAX_CUSTOM_FAMILIES && (ctx->custom_family_mask & (1u << c)))
            glyph_cache_invalidate(ctx->cache, e);
    }
    return true;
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

    optics_text_family fallback = desc->fallback;
    if (fallback == OPTICS_TEXT_FAMILY_DEFAULT) {
        fallback = OPTICS_TEXT_FAMILY_SANS;
    } else if (!txt_is_valid_family(t, fallback)) {
        return OPTICS_GFX_ERROR_INVALID_ARGUMENT;
    }

    uint32_t idx = OPTICS_TEXT_MAX_CUSTOM_FAMILIES;
    for (uint32_t c = 0; c < OPTICS_TEXT_MAX_CUSTOM_FAMILIES; c++) {
        if (!t->custom_families[c].active) {
            idx = c;
            break;
        }
    }
    if (idx >= OPTICS_TEXT_MAX_CUSTOM_FAMILIES)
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

    txt_custom_family *cf = &t->custom_families[idx];
    uint32_t gen = cf->generation + 1u;
    if (gen == 0u || gen > TXT_CUSTOM_GEN_MAX)
        gen = 1u;

    cf->active = true;
    cf->generation = gen;
    cf->faces = faces;
    cf->face_count = desc->face_count;
    cf->fallback = fallback;
    *out_family = txt_make_custom_family(idx, gen);
    return OPTICS_GFX_OK;
}

void optics_text_unregister_font_family(optics_text_ctx *t, optics_text_family family) {
    uint32_t idx = 0, gen = 0;
    if (!t || !txt_decode_custom_family(family, &idx, &gen))
        return;
    txt_custom_family *victim = &t->custom_families[idx];
    if (!victim->active || victim->generation != gen)
        return;

    /* Find every live custom family whose fallback chain reaches `victim`
     * (transitively). Every such family's style slots may hold FT_Face objects
     * borrowing `victim`'s memory buffers, so tear them all down first. */
    uint32_t affected_mask = 1u << idx;
    bool changed = true;
    while (changed) {
        changed = false;
        for (uint32_t c = 0; c < OPTICS_TEXT_MAX_CUSTOM_FAMILIES; c++) {
            if ((affected_mask & (1u << c)) || !t->custom_families[c].active)
                continue;
            uint32_t fb_idx = 0, fb_gen = 0;
            if (txt_decode_custom_family(t->custom_families[c].fallback, &fb_idx, &fb_gen) &&
                t->custom_families[fb_idx].active &&
                t->custom_families[fb_idx].generation == fb_gen &&
                (affected_mask & (1u << fb_idx))) {
                affected_mask |= (1u << c);
                changed = true;
            }
        }
    }

    /* Tear down FT_Faces and hb_fonts BEFORE freeing victim's byte buffers. */
    for (uint32_t c = 0; c < OPTICS_TEXT_MAX_CUSTOM_FAMILIES; c++) {
        if (!(affected_mask & (1u << c)))
            continue;
        int base_slot = (3 + (int)c) * TXT_STYLE_SLOTS;
        for (int k = 0; k < TXT_STYLE_SLOTS; k++)
            txt_teardown_face_slot(t, base_slot + k);
    }

    /* Invalidate cached glyphs and hinted outlines keyed by torn-down physical
     * slot indices so a recycled slot never hits a previous font's pixels. */
    if (t->cache) {
        txt_glyph_evict_ctx evict = {.cache = t->cache, .custom_family_mask = affected_mask};
        glyph_cache_visit(t->cache, evict_custom_family_glyph, &evict);
    }
    for (size_t i = 0; i < TXT_OUTLINE_SLOTS; ++i) {
        if (!t->outlines[i].glyph)
            continue;
        int fam_idx = (t->outlines[i].face_id >> 8) / TXT_STYLE_SLOTS;
        if (fam_idx >= 3 && (uint32_t)(fam_idx - 3) < OPTICS_TEXT_MAX_CUSTOM_FAMILIES &&
            (affected_mask & (1u << (uint32_t)(fam_idx - 3)))) {
            FT_Done_Glyph(t->outlines[i].glyph);
            t->outlines[i].glyph = nullptr;
        }
    }

    txt_layout_cache_reset(t);
    txt_para_cache_release(t);

    /* Splice direct dependents around `victim` so live chains degrade cleanly
     * (A -> victim -> C becomes A -> C). */
    const optics_text_family spliced = victim->fallback;
    for (uint32_t c = 0; c < OPTICS_TEXT_MAX_CUSTOM_FAMILIES; c++) {
        if (c != idx && t->custom_families[c].active && t->custom_families[c].fallback == family) {
            t->custom_families[c].fallback = spliced;
        }
    }

    if (t->default_family == family)
        t->default_family = OPTICS_TEXT_FAMILY_SANS;

    for (size_t j = 0; j < victim->face_count; j++)
        txt_free(t, victim->faces[j].bytes, "custom_font");
    txt_free(t, victim->faces, "custom_font");
    victim->active = false;
    victim->faces = nullptr;
    victim->face_count = 0;
    victim->fallback = OPTICS_TEXT_FAMILY_SANS;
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
