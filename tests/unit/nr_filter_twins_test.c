/* nr_filter_twins_test - a material drawn with a mod's filter, from
 * nr_twins_of through the device's pipelines to the mark file: when the line of
 * the two goes, by the surfaces the filter is on, the pipelines the material
 * has and what the graphics driver has answered. mod_twin.c, mod_filter_mark.c
 * and rhi_vulkan.c are the game's, the driver is the test's. */
#include "rhi_fake_driver.h"

#include "mod_filter_mark.h"
#include "mod_filter_stages.h"
#include "mod_twin.h"
#include "nr_filter.h"
#include "nr_filter_form.h"
#include "openpete_mod_api.h"   /* OP_CHAN_* */

enum { STOCK = 1u << OPENPETE_MOD_TWIN_STOCK, GROUND = 1u << OPENPETE_MOD_TWIN_TERRAIN };
/* Presents, each with a tick, after which every line that goes is gone. */
enum { LONG = 2 * OPENPETE_MOD_FILTER_MARK_PRESENTS };

static const char *s_file;                     /* the mark's */
static openpete_texture_filter_table_t s_tab;
static nr_filter_plan s_asked, s_drawn;
static uint32_t s_name;                        /* names the material in its modules: the stock's is this, the ground's one more */

/* ---- what the files under test ask of the rest of the renderer and of the mods ---- */

const openpete_texture_filter_table_t *nr_filter_table(void) { return &s_tab; }
nr_filter_plan nr_filter_asked(void) { return s_asked; }
nr_filter_plan nr_filter_drawn(void) { return s_drawn; }
void nr_filter_stop_plant(const char *at) { (void)at; }
int openpete_texture_filter_held(void) { return 0; }
void openpete_texture_filter_chosen(char *out, size_t size) { snprintf(out, size, "%s", ""); }
void openpete_texture_filter_touch(void) { }
void openpete_texture_filter_pair_held(const char *filter, const char *owner) { (void)filter; (void)owner; }
void openpete_texture_filter_no_memory(uint32_t serial) { (void)serial; }
void openpete_texture_filter_refused(const char *key, const char *why) { (void)key; (void)why; }
struct openpete_mod_twin *openpete_mods_stage_twin(const char *frag_spv) { (void)frag_spv; return NULL; }
const openpete_mod_filter_stage_t *openpete_mod_filter_stage(int i) { (void)i; return NULL; }

/* ---- a material, a filter and a present ---- */

/* A material and its pipelines, those that it has. */
typedef struct {
    openpete_mod_twin *twin;
    rhi_pipeline *stock, *ground;
} mat_t;

/** @brief Build the two modules of a material with a filter. */
static void two_modules(openpete_mod_form *f)
{
    for (uint32_t i = 0; i < 2; i++) {
        uint32_t *w = malloc(WORDS * sizeof *w);
        if (!w) exit(1);
        memcpy(w, module_words(s_name + i), WORDS * sizeof *w);
        mod_form_take(f, i ? OPENPETE_MOD_TWIN_TERRAIN : OPENPETE_MOD_TWIN_STOCK, w, WORDS, 0);
    }
}

/** @brief Give a material a pipeline of the ground. */
static rhi_pipeline *ground(const openpete_mod_twin *t)
{
    const rhi_pipeline_desc d = { .vert_spv = "terrain.vert.spv", .terrain_pipeline = true, .depth_test = true, .tex_ssbo_set2 = true,
                                  .frag_stage = openpete_mods_twin_stage(t, OPENPETE_MOD_TWIN_TERRAIN) };
    return rhi_create_pipeline_spv(&s_dev, &d, NULL, 0, module_words(PLAIN), WORDS);
}

/** @brief Make a material whose modules nobody else has, with some pipelines. */
static mat_t mat_new(unsigned pipes)
{
    static uint32_t names = 0x900;
    s_name = names += 0x10;
    mat_t m = { .twin = mod_twin_new(two_modules, "mat", NULL, 0) };
    if (!m.twin) exit(1);
    m.twin->has = STOCK | GROUND;
    if (pipes & STOCK) m.stock = material(openpete_mods_twin_stage(m.twin, OPENPETE_MOD_TWIN_STOCK), RHI_BLEND_NONE);
    if (pipes & GROUND) m.ground = ground(m.twin);
    return m;
}

/** @brief Let a material's pipelines go. */
static void pipes_end(mat_t *m)
{
    if (m->stock) rhi_destroy_pipeline(&s_dev, m->stock);
    if (m->ground) rhi_destroy_pipeline(&s_dev, m->ground);
    m->stock = m->ground = NULL;
}

/** @brief Ask for a table with one filter.
 * @param f The filter, or NULL for a table without any.
 * @param on_ground Whether the ground has it.
 * @param on_rest Whether everything else has it. */
static void ask(openpete_filter_t *f, int on_ground, int on_rest)
{
    static uint32_t serial = 6;
    s_tab = (openpete_texture_filter_table_t){ .serial = ++serial, .by_mod = 1, .id = "one", .filters = f ? 1 : 0, .filter = { f } };
    for (int c = 0; c < OPENPETE_TEXTURE_FILTER_CHANNELS; c++) s_tab.channel[c] = f && (c == OP_CHAN_TERRAIN ? on_ground : on_rest) ? 0 : -1;
    s_asked = nr_filter_plan_of_mod(&s_tab);
    nr_filter_plan_was(&s_asked, &s_drawn);
    (void)openpete_texture_filter_drawing(&s_tab);
    if (f) (void)rhi_stage_twin_put(&s_dev, rhi_stage_of_spv("psx_scene.frag.spv"), openpete_filter_own(f), module_words(0x500), WORDS, ~0u);
}

/** @brief Ask the device for the plan's pipelines. */
static void request(void)
{
    const rhi_pipe_variant v = { .tex = s_asked.tex };
    (void)rhi_rebuild_request(&s_dev, v, false);
}

/* What the driver does during a present. */
typedef enum { ANSWERS, SILENT, ANSWERS_BUT_GROUND } driver_t;

/** @brief Show pictures, a tick of the game with each: tell the device of the material, ask for what is owed, let the driver work and take in what came.
 * @param m The material, or NULL when it is gone.
 * @param pipes Its profiles that have a pipeline.
 * @param whole Whether none of its pipelines is a late compile still out.
 * @param driver What the driver does.
 * @param n How many pictures. */
static void present(const mat_t *m, unsigned pipes, int whole, driver_t driver, int n)
{
    while (n-- > 0) {
        if (m) (void)nr_twins_of(&s_dev, m->twin, pipes, 1, whole);
        if (rhi_stage_twins_owed(&s_dev)) request();
        if (driver == ANSWERS) (void)work(0);
        if (driver == ANSWERS_BUT_GROUND) {
            (void)work(rhi_stage_of_spv("psx_scene.frag.spv"));
            (void)work(openpete_mods_twin_stage(m->twin, OPENPETE_MOD_TWIN_STOCK));
        }
        (void)poll(NULL);
        s_drawn = s_asked;
        openpete_texture_filter_presented(s_tab.serial);
        openpete_mod_filter_mark_ticked();
        openpete_mod_filter_mark_tick();
    }
}

/** @brief Ask for a filter and tell the device of a material, ahead of the first picture. */
static void begin(const mat_t *m, unsigned pipes, openpete_filter_t *f, int on_ground, int on_rest)
{
    ask(f, on_ground, on_rest);
    (void)nr_twins_of(&s_dev, m->twin, pipes, 1, 0);
    request();
}

/** @brief Show a table without a filter. */
static void leave(void)
{
    ask(NULL, 0, 0);
    request();
    present(NULL, 0, 1, ANSWERS, 2);
}

/** @brief Return a filter that no case had before. */
static openpete_filter_t *filter_new(void)
{
    static openpete_filter_t flt[16];
    static int n;
    openpete_filter_t *const f = &flt[n++];
    f->footprint = OPENPETE_FILTER_2X2;
    snprintf(f->key, sizeof f->key, "%016xcccccccccccccccccccccccccccccccccccccccccccccccc", 0xa0u + (unsigned)n);
    return f;
}

/** @brief Return the form of the plan asked for that draws the mod's filter. */
static int form_of_mod(void)
{
    int f = 0;
    while (f < RHI_PIPE_FORMS - 1 && !s_asked.of[f]) f++;
    return f;
}

/** @brief Return how many lines the mark file has: the filter's own, and the pair's. */
static int lines(void)
{
    char line[200];
    int n = 0;
    FILE *const f = fopen(s_file, "r");
    while (f && fgets(line, sizeof line, f)) n++;
    if (f) fclose(f);
    return n;
}

/* ---- the cases ---- */

/** @brief The line goes whatever the filter is on and whatever pipelines the material has, and the ground draws with the filter where it is on the ground alone. */
static void case_surfaces(void)
{
    static const struct { const char *what; int on_ground, on_rest; unsigned pipes; int pair; } k[] = {
        { "on everything", 1, 1, STOCK | GROUND, 1 },
        { "on the ground alone", 1, 0, STOCK | GROUND, 1 },
        { "not on the ground, no pipeline of the ground", 0, 1, STOCK, 1 },
        { "not on the ground, and a pipeline of the ground", 0, 1, STOCK | GROUND, 1 },
        { "not on the ground, the material on nothing else", 0, 1, GROUND, 0 },   /* the two are never put together */
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        mat_t m = mat_new(k[i].pipes);
        begin(&m, k[i].pipes, filter_new(), k[i].on_ground, k[i].on_rest);
        printf("%s\n", k[i].what);
        IS("the lines at first", lines(), 1 + k[i].pair);
        present(&m, k[i].pipes, 1, ANSWERS, LONG);
        IS("the lines later", lines(), 0);
        if (m.ground) IS("the ground's module", draws(m.ground, s_asked.tex.terrain), k[i].on_ground ? s_name + 1 : PLAIN);
        if (m.stock) IS("the stock's module", draws(m.stock, form_of_mod()), s_name);
        pipes_end(&m);
        leave();
        mod_twin_release(m.twin);
    }
}

/** @brief A pipeline of the ground that is still out holds the count back: with the driver, and as a late compile that the device knows nothing of. */
static void case_ground_out(void)
{
    mat_t m = mat_new(STOCK | GROUND);
    begin(&m, STOCK | GROUND, filter_new(), 1, 1);
    present(&m, STOCK | GROUND, 1, ANSWERS_BUT_GROUND, LONG);
    IS("the stock's is drawn", draws(m.stock, form_of_mod()), s_name);
    IS("the ground's with the driver", lines(), 1);
    present(&m, STOCK | GROUND, 1, ANSWERS, LONG);
    IS("and answered", lines(), 0);
    pipes_end(&m);
    leave();
    mod_twin_release(m.twin);
    m = mat_new(STOCK);
    begin(&m, STOCK, filter_new(), 1, 1);
    present(&m, STOCK, 0, ANSWERS, LONG);
    IS("the ground's a late compile", lines(), 1);
    m.ground = ground(m.twin);
    present(&m, STOCK | GROUND, 1, ANSWERS, LONG);
    IS("and made", lines(), 0);
    pipes_end(&m);
    leave();
    mod_twin_release(m.twin);
}

/** @brief A refused pipeline is an answer. */
static void case_pair_refused(void)
{
    mat_t m = mat_new(STOCK);
    s_refuse = s_name; s_refusals = 2;
    begin(&m, STOCK, filter_new(), 1, 1);
    present(&m, STOCK, 1, ANSWERS, LONG);
    IS("both tries are used up", s_refusals, 0);
    IS("the lines", lines(), 0);
    pipes_end(&m);
    leave();
    mod_twin_release(m.twin);
}

/** @brief A material that goes before the driver has answered takes its line with it, after as long as any other. */
static void case_gone(void)
{
    mat_t m = mat_new(STOCK);
    begin(&m, STOCK, filter_new(), 1, 1);
    present(&m, STOCK, 1, SILENT, LONG);
    const int before = lines();
    pipes_end(&m);
    mod_twin_release(m.twin);
    present(NULL, 0, 1, SILENT, 1);
    IS("no answer, and gone just now", before == lines(), 1);
    present(NULL, 0, 1, ANSWERS, LONG);
    IS("gone for long", lines(), 0);
    leave();
}

/** @brief Run every case.
 * @param argc 2.
 * @param argv The path of the mark file, in a directory of the test's own.
 * @return 0 when all hold. */
int main(int argc, char **argv)
{
    if (argc != 2) { printf("usage: nr_filter_twins_test MARK-FILE\n"); return 2; }
    s_file = argv[1];
    remove(s_file);
    driver_begin();
    if (!engine()) { printf("nr_filter_twins_test: no pipeline: FAIL\n"); return 1; }
    openpete_mod_filter_mark_boot(s_file);
    case_surfaces();
    case_ground_out();
    case_pair_refused();
    case_gone();
    printf("nr_filter_twins_test: %d checks, %d failed: %s\n", s_checked, s_failed, s_failed ? "FAIL" : "PASS");
    return s_failed != 0;
}
