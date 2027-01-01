/* nr_filter_form_test - nr_filter_form.c alone. nr_form_answered: from when on
 * the presents of a material and a mod's filter count, by how the graphics
 * driver stands with each profile of the material. nr_forms_note: whose modules
 * are kept. nr_filter_engine_part: a filter of the engine's own draws its
 * stages with modules from the binary. */
#include "nr_filter.h"
#include "nr_filter_form.h"
#include "../../core/mods/mod_filter_stages.h"

#include <stdio.h>
#include <string.h>

enum { S = OPENPETE_MOD_TWIN_STOCK, P = OPENPETE_MOD_TWIN_PORTAL, G = OPENPETE_MOD_TWIN_TERRAIN, OWN = 7 };

static rhi_twin_state s_state[OPENPETE_MOD_TWIN_PROFILES];   /* what the device says of each profile */
static int s_made[OPENPETE_MOD_TWIN_PROFILES];               /* whether it has a module */
static int s_shown;

/* What the function under test asks. */
rhi_twin_state rhi_stage_twin_state(const rhi_device *dev, uint64_t stage, uint64_t own) { (void)dev; return own == OWN ? s_state[stage - 1u] : RHI_TWIN_NONE; }
uint64_t openpete_mods_twin_stage(const struct openpete_mod_twin *t, int profile) { (void)t; return (uint64_t)profile + 1u; }
const uint32_t *openpete_mods_form_words(const struct openpete_mod_form *f, int profile, size_t *n)
{
    static const uint32_t word = 1;
    (void)f;
    *n = s_made[profile] ? 1u : 0u;
    return s_made[profile] ? &word : NULL;
}
void openpete_mods_form_shown(struct openpete_mod_form *f) { (void)f; s_shown++; }

/* What the rest of the file asks, none of which runs here. */
int openpete_mods_form_state(const struct openpete_mod_form *f) { (void)f; return OPENPETE_MOD_FORM_READY; }
int openpete_mods_form_claim(struct openpete_mod_form *f) { (void)f; return 0; }
void openpete_mods_form_build(struct openpete_mod_form *f) { (void)f; }
int openpete_mods_form_outcome(const struct openpete_mod_form *f, int profile) { (void)f; (void)profile; return OPENPETE_FORM_MADE; }
struct openpete_mod_form *openpete_mods_twin_form(struct openpete_mod_twin *t, const openpete_filter_t *filter, const char *mod, const char *dir) { (void)t; (void)filter; (void)mod; (void)dir; return NULL; }
static int s_asked;   /* how often a stage's head was asked for, whose modules are compiled here */
struct openpete_mod_twin *openpete_mods_stage_twin(const char *frag_spv) { (void)frag_spv; s_asked++; return NULL; }
const openpete_mod_filter_stage_t *openpete_mod_filter_stage(int i)
{
    static const openpete_mod_filter_stage_t k_stage[] = { { .stock = "terrain.frag.spv" }, { .stock = "psx_scene.frag.spv" } };
    return i < 2 ? &k_stage[i] : NULL;
}
void openpete_texture_filter_no_memory(uint32_t serial) { (void)serial; }
void openpete_texture_filter_refused(const char *key, const char *why) { (void)key; (void)why; }
const openpete_texture_filter_table_t *nr_filter_table(void) { static openpete_texture_filter_table_t t; return &t; }
unsigned nr_filter_plan_channels(const nr_filter_plan *p, int f) { return p->of[f] ? ~0u : 0u; }
nr_filter_plan nr_filter_asked(void) { return (nr_filter_plan){ 0 }; }
nr_filter_plan nr_filter_drawn(void) { return (nr_filter_plan){ 0 }; }
void nr_filter_stop_plant(const char *at) { (void)at; }
void openpete_mods_form_refused(struct openpete_mod_form *f, int profile) { (void)f; (void)profile; }
bool rhi_stage_twin_await(rhi_device *dev, uint64_t stage, uint64_t own) { (void)dev; (void)stage; (void)own; return true; }
bool rhi_stage_twin_refuse(rhi_device *dev, uint64_t stage, uint64_t own, bool run) { (void)dev; (void)stage; (void)own; (void)run; return true; }
static int s_put;     /* modules the device was handed for the filter's id, each the one that was looked up last */
static uint32_t s_module[2];
bool rhi_stage_twin_put(rhi_device *dev, uint64_t stage, uint64_t own, const uint32_t *words, size_t n, uint32_t ids)
{
    (void)dev; (void)stage; (void)ids;
    s_put += own == OWN && words == s_module && n == 2;
    return true;
}
uint64_t rhi_stage_of_spv(const char *name) { (void)name; return 0; }
static int s_lacks;   /* whether the binary lacks a module */
static char s_names[128];
const uint32_t *rhi_embedded_words(const char *name, size_t *n)
{
    strncat(s_names, name, sizeof s_names - strlen(s_names) - 1);
    *n = s_lacks ? 0u : 2u;
    return s_lacks ? NULL : s_module;
}
int rhi_compile_pool_submit_task(rhi_device *dev, rhi_pool_task_fn fn, void *tag) { (void)dev; (void)fn; (void)tag; return 0; }
void rhi_compile_pool_wait(rhi_device *dev, void (*pump)(void *ctx), void *ctx) { (void)dev; (void)pump; (void)ctx; }

/** @brief The filters drawn last are kept, the latest first and each once; one more than the list holds drives out the oldest.
 * @return The number of failures. */
static int kept(void)
{
    static openpete_filter_t f[NR_FORMS_KEPT + 1];
    const openpete_filter_t *last[NR_FORMS_KEPT] = { NULL };
    int bad = 0;
    nr_forms_note(last, &(nr_filter_plan){ .of = { &f[0], NULL, &f[1] } });
    nr_forms_note(last, &(nr_filter_plan){ .of = { &f[2] } });
    nr_forms_note(last, &(nr_filter_plan){ 0 });
    nr_forms_note(last, &(nr_filter_plan){ .of = { &f[0] } });
    if (last[0] != &f[0] || last[1] != &f[2] || last[2] != &f[1] || last[3]) { printf("FAIL: three filters, the first of them again\n"); bad++; }
    for (int i = 0; i <= NR_FORMS_KEPT; i++) nr_forms_note(last, &(nr_filter_plan){ .of = { &f[i] } });
    for (int i = 0; i < NR_FORMS_KEPT; i++)
        if (last[i] != &f[NR_FORMS_KEPT - i]) { printf("FAIL: place %d of a full list\n", i); bad++; }
    return bad;
}

/** @brief A filter of the engine's own hands the device a module of the binary for each stage and compiles none; one that is not there leaves the plan unready.
 * @return The number of failures. */
static int from_binary(void)
{
    static const openpete_filter_t own = { .builtin = "xbr" };
    const nr_filter_plan p = { .of = { NULL, &own }, .tex = { .own = { 0, OWN } } };
    int bad = 0;
    const int done = nr_filter_engine_part(NULL, &p, "built-in:xbr", "", 0);
    if (!done || s_put != 2 || s_asked) { printf("FAIL: a built-in filter: done %d, %d modules, %d asked of the compiler\n", done, s_put, s_asked); bad++; }
    if (strcmp(s_names, "flt-xbr-terrain.frag.spvflt-xbr-psx_scene.frag.spv") != 0) { printf("FAIL: the modules looked up: %s\n", s_names); bad++; }
    s_lacks = 1;
    if (nr_filter_engine_part(NULL, &p, "built-in:xbr", "", 0)) { printf("FAIL: ready without its modules\n"); bad++; }
    return bad;
}

/** @brief Run the cases.
 * @return 0 when every one holds, else 1. */
int main(void)
{
    static const struct { const char *what; rhi_twin_state stock, portal, ground; int made, counts; } k[] = {
        { "every profile drawn", RHI_TWIN_DRAWN, RHI_TWIN_DRAWN, RHI_TWIN_DRAWN, 1 << S | 1 << P | 1 << G, 1 },
        { "one drawn, the others without a pipeline", RHI_TWIN_DRAWN, RHI_TWIN_NONE, RHI_TWIN_NONE, 1 << S | 1 << P | 1 << G, 1 },
        { "every profile refused", RHI_TWIN_REFUSED, RHI_TWIN_NONE, RHI_TWIN_REFUSED, 1 << S | 1 << P | 1 << G, 1 },
        { "one refused, one drawn", RHI_TWIN_REFUSED, RHI_TWIN_NONE, RHI_TWIN_DRAWN, 1 << S | 1 << P | 1 << G, 1 },
        { "one drawn, the ground with the driver or short of memory", RHI_TWIN_DRAWN, RHI_TWIN_NONE, RHI_TWIN_HELD, 1 << S | 1 << P | 1 << G, 0 },
        { "one refused, the ground with the driver or short of memory", RHI_TWIN_REFUSED, RHI_TWIN_NONE, RHI_TWIN_HELD, 1 << S | 1 << P | 1 << G, 0 },
        { "the first with the driver, the ground refused", RHI_TWIN_HELD, RHI_TWIN_NONE, RHI_TWIN_REFUSED, 1 << S | 1 << P | 1 << G, 0 },
        { "one drawn, a module of the ground on its way", RHI_TWIN_DRAWN, RHI_TWIN_NONE, RHI_TWIN_OUT, 1 << S | 1 << P | 1 << G, 0 },
        { "a pipeline whose module did not compile, and no other", RHI_TWIN_NONE, RHI_TWIN_REFUSED, RHI_TWIN_NONE, 1 << S, 0 },
        { "nothing said of any", RHI_TWIN_NONE, RHI_TWIN_NONE, RHI_TWIN_NONE, 1 << S | 1 << P | 1 << G, 0 },
    };
    int bad = (kept() != 0) | (from_binary() != 0);
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        s_state[S] = k[i].stock;
        s_state[P] = k[i].portal;
        s_state[G] = k[i].ground;
        for (int p = 0; p < OPENPETE_MOD_TWIN_PROFILES; p++) s_made[p] = k[i].made >> p & 1;
        s_shown = 0;
        nr_form_answered(NULL, NULL, NULL, OWN);
        if (s_shown == k[i].counts) continue;
        printf("FAIL: %s: told %d times, not %d\n", k[i].what, s_shown, k[i].counts);
        bad = 1;
    }
    printf("nr_filter_form_test: %s\n", bad ? "FAIL" : "PASS");
    return bad;
}
