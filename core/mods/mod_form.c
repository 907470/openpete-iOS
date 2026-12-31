/* mod_form.c - one module of a texture filter and a fragment stage (see mod_form.h). */
#include "mod_form.h"
#include "mod_spv_alpha.h"

#include "openpete_log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Runs of op_material times its instructions up to which each run is written
 * out. Written out is faster to draw, a quarter to two fifths on the ground;
 * past 60,000 or so a driver's compiler takes from ten seconds to more memory
 * than a machine has. Of the materials measured the last one under it took 1.5 s
 * and 152 MB, the first one over it 10 s and 609 MB. */
#define FORM_WRITTEN_MAX 55000

int mod_form_loops(const openpete_filter_t* f, int kept, int32_t size) {
    /* Without texels the material runs on the four of the bilinear tap, in the
     * loop that has always held it. */
    if (f->sees == OPENPETE_FILTER_NOTHING) return 0;
    const int64_t runs = f->picks + (kept ? 0 : openpete_filter_texels(f->footprint) + 1);
    return size < 0 || runs * size > FORM_WRITTEN_MAX;
}

int mod_form_defines(const openpete_filter_t* f, int stock, int kept, int loops, char* out, size_t cap) {
    char hold[64] = "";
    /* In whole thousand millionths: a decimal point is the locale's to choose. */
    const unsigned nano = (unsigned)((double)f->hold * 1e9 + 0.5);
    if (f->hold > 0.0f) snprintf(hold, sizeof hold, "#define OP_FILTER_HOLD %u.%09u\n", nano / 1000000000u, nano % 1000000000u);
    return snprintf(out, cap, OPENPETE_MOD_FORM_PREAMBLE "#define OP_FILTER_FOOTPRINT %d\n#define OP_FILTER_SEES %d\n"
                    "#define OP_PICKS %d\n#define OP_FILTER_LIGHT %d\n#define OP_FILTER_TURNED %d\n%s%s%s%s%s"
                    "#define OP_FORM_STOCK %d\n#define OP_FORM_ALPHA_KEPT %d\n#define OP_FORM_LOOPS %d\n",
                    f->footprint, f->sees, f->picks, f->light != 0, f->turned != 0, hold, f->spent ? "#define OP_FILTER_SPENT (" : "",
                    f->spent ? f->spent : "", f->spent ? ")\n" : "", f->params ? "#define OP_FILTER_NUMBERS 1\n" : "", stock, kept, loops);
}

/** @brief Write the whole preamble of a module: the profile's own, what a walked profile needs under any filter, and the filter's.
 *
 * @param j The job.
 * @param kept Whether the material is asked at the picks alone.
 * @param loops Whether the passes stay loops.
 * @return The malloc'd text, or NULL. */
static char* form_preamble(const mod_form_job_t* j, int kept, int loops) {
    const openpete_filter_t* const f = j->form->filter;
    const char* const own = j->in->preamble ? j->in->preamble : "";
    const char* const walked = j->profile != OPENPETE_MOD_TWIN_TERRAIN && !j->form->head->engine ? OPENPETE_MOD_TWIN_PREAMBLE : "";
    const size_t head = strlen(own) + strlen(walked);
    const int body = f ? mod_form_defines(f, j->form->head->engine, kept, loops, NULL, 0) : 0;
    char* const out = (char*)malloc(head + (size_t)body + 1u);
    if (!out) return NULL;
    snprintf(out, head + 1u, "%s%s", own, walked);
    if (f) mod_form_defines(f, j->form->head->engine, kept, loops, out + head, (size_t)body + 1u);
    return out;
}

/** @brief Compile one module and move the plain module's tables in it.
 *
 * @param j The job.
 * @param kept Whether the material is asked at the picks alone.
 * @param ending The ending of the cache's name.
 * @param words Receives the malloc'd words.
 * @param n Receives their count.
 * @return MOD_FORM_*. */
static int form_compile(const mod_form_job_t* j, int kept, const char* ending, uint32_t** words, size_t* n) {
    const mod_twin_plain_t* const plain = &j->form->head->plain[j->profile];
    const openpete_filter_t* const f = j->form->filter;
    openpete_mod_glsl_input_t in = *j->in;
    const openpete_mod_glsl_text_t text = { OPENPETE_MOD_FORM_TEXT, f ? f->text : "" };
    char* const preamble = form_preamble(j, kept, f && !j->form->head->engine && mod_form_loops(f, kept, plain->size));
    if (!preamble) return MOD_FORM_NO_MEMORY;
    in.preamble = preamble;
    in.texts = f ? &text : NULL;
    in.n_texts = f != NULL;
    const int how = j->compile(j->ud, &in, ending, words, n);
    free(preamble);
    if (how < MOD_FORM_CACHED || !plain->tables.tabs) return how;
    uint32_t* moved = NULL;
    const int found = openpete_mod_spv_cdata_extract_as(*words, *n, &plain->tables, &moved, n);
    if (moved) { free(*words); *words = moved; }
    if (found < 0) { free(*words); return found == OPENPETE_MOD_SPV_CDATA_NO_MEMORY ? MOD_FORM_NO_MEMORY : MOD_FORM_MALFORMED; }
    if (found < plain->tables.tabs)
        OPL_WARN_F("mods", "%s: %s: %d of its %d constant tables stay in the texture filter's module, which a driver "
                   "may take long to compile", j->form->head->owner, j->what, plain->tables.tabs - found, plain->tables.tabs);
    return how;
}

/** @brief Log that a module could not be made, in words that say whose fault it is. */
static void form_log_failure(const mod_form_job_t* j, int how) {
    const openpete_mod_form* const f = j->form;
    const char* const why = how == MOD_FORM_NO_MEMORY ? "memory ran out" : how == MOD_FORM_MALFORMED ? "the compiled module is malformed" : "failed to compile, see ";
    const char* const log = how == MOD_FORM_FAILED ? j->log : "";
    if (!f->filter)
        OPL_ERROR_F("mods", "%s: %s: the texture filter's module: %s%s - its draws stay unfiltered", f->head->owner, j->what, why, log);
    else if (f->head->engine)
        OPL_ERROR_F("mods", "%s: texture filter %.16s: %s with it: %s%s", f->mod, f->filter->key, j->what, why, log);
    else
        OPL_ERROR_F("mods", "%s: %s with texture filter %.16s of %s: %s%s - its faces are drawn without the filter",
                    f->head->owner, j->what, f->filter->key, f->mod, why, log);
}

void mod_form_make(const mod_form_job_t* j) {
    openpete_mod_form* const f = j->form;
    char general[32] = ".filt", asked[40] = "";
    int kept = f->filter && !f->head->engine && f->head->plain[j->profile].kept;
    if (f->filter) {
        snprintf(general, sizeof general, ".flt-%.16s", f->filter->key);
        snprintf(asked, sizeof asked, "%s.kept", general);
    }
    const int hint = kept;
    for (;;) {
        uint32_t* words = NULL;
        size_t n = 0;
        const int how = form_compile(j, kept, kept ? asked : f->head->engine ? "" : general, &words, &n);
        if (how < MOD_FORM_CACHED) {
            form_log_failure(j, how);
            mod_form_fail(f, j->profile, how == MOD_FORM_NO_MEMORY);
            return;
        }
        const int proven = !f->head->engine && openpete_mod_spv_alpha_kept(words, n, OPENPETE_MOD_SPV_MATERIAL_FN, NULL);
        if (!kept || proven) {
            /* The other form's files, when this source does not come to it. */
            if (j->forget && asked[0] && how == MOD_FORM_COMPILED && kept == hint) j->forget(j->ud, kept ? general : asked);
            mod_form_take(f, j->profile, words, n, proven);
            return;
        }
        free(words);
        kept = 0;
    }
}
