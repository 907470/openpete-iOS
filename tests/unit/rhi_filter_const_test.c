/* tests/unit/rhi_filter_const_test.c - the filter constant of a filtered twin
 * carries its pipeline's blend class, and a mod's own constants keep their
 * defaults.
 *
 * A scene stage's constant RHI_SPEC_TEX_FILTER holds the texel filter in bits 0-7 and the class
 * of the pipeline's blend from RHI_SPEC_TEX_FILTER_BLEND_SHIFT up: 0 opaque, 1
 * a blend that reads the source's alpha, 2 one whose source factor is
 * constant. Without the class a blended face draws at nearest coverage and no
 * error is reported. Two views of one job hand the constant over: the job's
 * own, from which its key is taken, and the copy it compiles from, whose own
 * stages are the twins (job_twin_view). Over every blend mode, every filter
 * and every form, the other forms holding other filters, the test builds
 * both, fills the fragment stage's specialization data as a create does and
 * holds the value to a table written here; both views must have one key. A terrain pipeline and one without twins take the filter
 * alone or nothing. Beside it: the forms a pipeline is built for, the counts
 * of one that got only some of its objects, and the census of one in every
 * view and form.
 *
 * A stage given as SPIR-V words is a mod's. Modules that declare every id up
 * to 40 are given to a job of each pipeline kind, and the ids handed over are
 * held to a list written here: what the contract headers declare and, in the
 * forms the engine compiles itself, what these add. */

#include "../../core/rhi/rhi_vulkan.c"

/* The class of each blend mode, by the mode's name. */
static const struct { rhi_blend_mode mode; const char *name; uint32_t cls; } k_blend[] = {
    { RHI_BLEND_NONE, "none", 0 }, { RHI_BLEND_ALPHA, "alpha", 1 }, { RHI_BLEND_ADD, "add", 2 },
    { RHI_BLEND_SUBTRACT, "subtract", 2 }, { RHI_BLEND_ADD_QUARTER, "add quarter", 2 },
};
_Static_assert(sizeof k_blend / sizeof k_blend[0] == RHI_BLEND_ADD_QUARTER + 1, "a row for every blend mode");

static int s_failed, s_checked;

/** @brief Compare one value and print the case on a difference.
 * @param what What was compared.
 * @param blend The blend mode's name.
 * @param filter The filter.
 * @param got The value found.
 * @param want The value expected. */
static void expect(const char *what, const char *blend, int filter, uint64_t got, uint64_t want)
{
    s_checked++;
    if (got == want) return;
    printf("FAIL: %s, blend %s, filter %d: %llu, expected %llu\n", what, blend, filter,
           (unsigned long long)got, (unsigned long long)want);
    s_failed++;
}

/** @brief Return the value a view's fragment stage receives for the filter constant, UINT32_MAX when it gets none.
 * @param dev The device.
 * @param job The view's job.
 * @param v Receives the view's variant description.
 * @return The value. */
static uint32_t handed(const rhi_device *dev, const rhi_compile_job *job, rhi_pc_variant *v)
{
    stage_spec s;
    pipe_variant_view(dev, &job->desc, &job->info, job->tw, job->variant, job->form, job->slot_contest, v);
    const VkSpecializationInfo *info = stage_spec_fill(&s, job->info.fs_ids, v);
    for (uint32_t i = 0; info && i < info->mapEntryCount; i++)
        if (s.e[i].constantID == RHI_SPEC_TEX_FILTER) return s.d[i];
    return UINT32_MAX;
}

/** @brief Return a variant with a filter in one form and other filters in every other form, so that a stage reading another form's shows.
 * @param form The form.
 * @param filter Its filter.
 * @return The variant. */
static rhi_pipe_variant one_form(int form, int filter)
{
    rhi_pipe_variant var = { .tex = { .used = 0xFF, .terrain = (uint8_t)form } };
    for (int f = 0; f < RHI_PIPE_FORMS; f++) var.tex.filter[f] = (uint8_t)((filter + (f - form) + RHI_TEX_FILTERS) % RHI_TEX_FILTERS);
    return var;
}

/** @brief Check a job with filtered twins under one blend mode, form and filter.
 * @param dev The device.
 * @param b Row of k_blend.
 * @param form The form the job compiles.
 * @param filter Its filter. */
static void check_twins(const rhi_device *dev, int b, int form, int filter)
{
    static const uint32_t byte = 0;
    rhi_compile_job job = { .desc = { .blend = k_blend[b].mode, .filter_twin = true },
                            .tname = { "a_filt.vert.spv", "a_filt.frag.spv" },
                            .tb = { &byte, &byte }, .tbn = { 4, 4 },
                            .info = { .desc_hash = 1, .vs_hash = 2, .fs_hash = 3, .tvs_hash = 4, .tfs_hash = 5,
                                      .fs_ids = 1u, .tfs_ids = 1u | 1u << RHI_SPEC_TEX_FILTER },
                            .form = form, .variant = one_form(form, filter) };
    rhi_compile_job tw;
    rhi_pc_variant own, copy;
    const uint32_t plain = handed(dev, &job, &own);
    const bool drawn = job_twin_view(&job, &tw);
    expect("the twins draw", k_blend[b].name, filter, drawn, rhi_tex_filter_on_models(filter) != 0);
    expect("the plain stage's filter constant", k_blend[b].name, filter, plain, UINT32_MAX);
    if (!drawn) {
        expect("the filter in the key at nearest", k_blend[b].name, filter, own.filter, 0);
        return;
    }
    const uint32_t want = (uint32_t)filter | k_blend[b].cls << RHI_SPEC_TEX_FILTER_BLEND_SHIFT;
    expect("the filter constant of the compiled copy", k_blend[b].name, filter, handed(dev, &tw, &copy), want);
    expect("the filter in the job's key", k_blend[b].name, filter, own.filter, want);
    expect("one key for both views", k_blend[b].name, filter,
           rhi_pc_variant_key(&copy), rhi_pc_variant_key(&own));
}

/** @brief Check a blended terrain pipeline under one form and filter: its stage declares the filter constant and receives no class.
 * @param dev The device.
 * @param form The form the job compiles.
 * @param filter Its filter. */
static void check_terrain(const rhi_device *dev, int form, int filter)
{
    rhi_compile_job job = { .desc = { .blend = RHI_BLEND_ALPHA, .terrain_pipeline = true },
                            .info = { .fs_ids = 1u << RHI_SPEC_TEX_FILTER },
                            .form = form, .variant = one_form(form, filter) };
    rhi_pc_variant v;
    expect("a terrain stage's filter constant", "alpha", filter, handed(dev, &job, &v),
           rhi_tex_filter_on_models(filter) ? RHI_TEX_FILTER_BILINEAR_HALF_ART : (uint32_t)filter);
}

enum { OWN_IDS = 41, OWN_WORDS = 5 + 4 * OWN_IDS };

/** @brief Build a module's header and one SpecId decoration for each id below OWN_IDS.
 * @param w Receives the words. */
static void own_module(uint32_t w[OWN_WORDS])
{
    memset(w, 0, 5 * sizeof *w);
    w[0] = 0x07230203u;
    w[1] = 0x00010000u;
    for (uint32_t i = 0; i < OWN_IDS; i++)
        memcpy(&w[5 + 4 * i], (uint32_t[4]){ 4u << 16 | 71u, i + 1u, 1u, i }, 4 * sizeof *w);
}

/** @brief Return the ids a stage is handed values for, as bits.
 * @param ids The stage's ids among its job's facts.
 * @param v The view's variant description. */
static uint64_t given(uint32_t ids, const rhi_pc_variant *v)
{
    stage_spec s;
    uint64_t mask = 0;
    const VkSpecializationInfo *info = stage_spec_fill(&s, ids, v);
    for (uint32_t i = 0; info && i < info->mapEntryCount; i++) mask |= (uint64_t)1 << s.e[i].constantID;
    return mask;
}

/** @brief Check which ids a mod's stages are handed in one kind of pipeline, under a filter that covers model faces.
 * @param dev The device.
 * @param kind The kind's name.
 * @param desc Its description.
 * @param frag The ids its fragment stage is handed.
 * @param twin The ids the filtered twin of that stage is handed, 0 without one. */
static void check_own(rhi_device *dev, const char *kind, rhi_pipeline_desc desc, uint64_t frag, uint64_t twin)
{
    enum { filter = RHI_TEX_FILTER_SCENE_BOUND };
    uint32_t w[OWN_WORDS];
    own_module(w);
    desc.vert_spv = "psx_scene.vert.spv";
    if (twin) {
        desc.filter_twin = true;
        desc.frag_stage = 1;
        expect("a twin handed over", kind, filter, rhi_stage_twin_put(dev, 1, 0, w, OWN_WORDS, RHI_SPEC_MOD_TWIN), 1);
    }
    const rhi_pipe_variant var = { .tex = rhi_tex_forms_one(filter) };
    rhi_compile_job tw;
    rhi_pc_variant v;
    rhi_compile_job *job = rhi_compile_job_new(dev, &desc, NULL, 0, w, OWN_WORDS, var, 0, 0);
    expect("a job from a mod's words", kind, filter, job != NULL, 1);
    if (!job) return;
    pipe_variant_view(dev, &job->desc, &job->info, job->tw, var, job->form, VK_FALSE, &v);
    expect("the ids a mod's fragment stage is handed", kind, filter, given(job->info.fs_ids, &v), frag);
    const bool drawn = job_twin_view(job, &tw);
    expect("a filtered twin", kind, filter, drawn, twin != 0);
    if (drawn) {
        pipe_variant_view(dev, &tw.desc, &tw.info, tw.tw, var, tw.form, VK_FALSE, &v);
        expect("the ids the filtered twin is handed", kind, filter, given(tw.info.fs_ids, &v), twin);
    }
    rhi_compile_job_discard(dev, job);
}

/** @brief Check that a job finds the twin of its stage and of each form's filter: two filters over one stage, one stage beside another, a filter without a twin, and a job that outlives the store's.
 * @param dev The device. */
static void check_store(rhi_device *dev)
{
    enum { B = RHI_TEX_FILTER_SCENE_BOUND, S = 5 };
    uint32_t w[4][OWN_WORDS];
    for (uint32_t i = 0; i < 4; i++) { own_module(w[i]); w[i][2] = i + 1u; }
    const uint64_t k_put[3][2] = { { S, 7 }, { S, 9 }, { S + 1, 7 } };
    for (int i = 0; i < 3; i++) expect("a twin handed over", "-", i, rhi_stage_twin_put(dev, k_put[i][0], k_put[i][1], w[i + 1], OWN_WORDS, ~0u), 1);
    const rhi_pipeline_desc desc = { .vert_spv = "psx_scene.vert.spv", .material_pipeline = true, .filter_twin = true, .frag_stage = S };
    const rhi_pipe_variant var = { .tex = { .used = 31, .filter = { 0, B, B, B, B }, .own = { 0, 7, 9, 0, 11 } } };
    rhi_compile_job *job = rhi_compile_job_new(dev, &desc, NULL, 0, w[0], OWN_WORDS, var, 0, 0);
    expect("a job over the store", "-", B, job != NULL, 1);
    if (!job) return;
    uint64_t key[RHI_PIPE_FORMS];
    view_form_keys(dev, &job->desc, &job->info, job->tw, var, 31, VK_FALSE, key);
    expect("two filters, one key", "-", 7, key[1] == key[2], 0);
    expect("a filter as nearest", "-", 7, key[1] == key[0] || key[2] == key[0], 0);
    expect("a filter without a twin, as nearest", "-", 11, key[3] == key[0] && key[4] == key[0], 1);
    static const uint32_t k_form[5] = { 0, 2, 3, 0, 0 };   /* the third word of the module each form draws */
    for (int round = 0; round < 2; round++) {
        for (int f = 0; f < 5; f++) {
            rhi_compile_job tw;
            job->form = f;
            const bool drawn = job_twin_view(job, &tw);
            expect(round ? "the module a form draws, the store empty" : "the module a form draws", "-", f,
                   drawn ? ((const uint32_t *)tw.fb)[2] : 0u, k_form[f]);
        }
        twins_prune(dev);   /* no form shows either filter and no pipeline names a stage: all go, the job keeps what it holds */
        expect("the twins held", "-", 0, rhi_stage_twins(dev), 0);
    }
    rhi_compile_job_discard(dev, job);
}

/** @brief Check that a stage with a name has its named twin under the engine's filter and none under a mod's.
 * @param dev The device. */
static void check_named(rhi_device *dev)
{
    enum { B = RHI_TEX_FILTER_SCENE_BOUND };
    const rhi_pipeline_desc desc = { .vert_spv = "psx_scene.vert.spv", .frag_spv = "psx_scene.frag.spv", .filter_twin = true };
    const rhi_pipe_variant var = { .tex = { .used = 7, .filter = { 0, B, B }, .own = { 0, 0, 7 } } };
    rhi_compile_job *job = rhi_compile_job_new(dev, &desc, NULL, 0, NULL, 0, var, 0, 0);
    expect("a job of named stages", "-", B, job != NULL, 1);
    if (!job) return;
    uint64_t key[RHI_PIPE_FORMS];
    view_form_keys(dev, &job->desc, &job->info, job->tw, var, 7, VK_FALSE, key);
    expect("the engine's filter as nearest", "-", B, key[1] == key[0], 0);
    expect("a mod's filter the store has no twin for, as nearest", "-", B, key[2] == key[0], 1);
    for (int f = 0; f < 3; f++) {
        rhi_compile_job tw;
        job->form = f;
        expect("the named twin draws", "-", f, job_twin_view(job, &tw), f == 1);
    }
    rhi_compile_job_discard(dev, job);
}

/** @brief Check a stage of the engine under filters of mods: it draws the module handed over under its name, with the filtered vertex stage in the scene and with the plain one on the ground, and plain at nearest for a filter without one.
 * @param dev The device.
 * @param ground Whether the pipeline is the ground's.
 * @param mod Whether its fragment stage is a material's, given as words. */
static void check_mod_filter(rhi_device *dev, bool ground, bool mod)
{
    enum { A = RHI_TEX_FILTER_SCENE_BOUND, H = RHI_TEX_FILTER_BILINEAR_HALF_ART, S = 12 };
    const char *const kind = mod ? "a material on the ground" : ground ? "the ground" : "the scene";
    const rhi_pipeline_desc desc = { .vert_spv = ground ? "terrain.vert.spv" : "psx_scene.vert.spv",
                                     .frag_spv = ground ? "terrain.frag.spv" : "psx_scene.frag.spv",
                                     .terrain_pipeline = ground, .filter_twin = !ground, .frag_stage = mod ? S : 0 };
    uint32_t w[2][OWN_WORDS], own[OWN_WORDS];
    own_module(own);
    for (uint32_t i = 0; i < 2; i++) { own_module(w[i]); w[i][2] = i + 1u; }
    const uint64_t stage = mod ? S : rhi_stage_of_spv(desc.frag_spv);
    for (uint32_t i = 0; i < 2; i++) expect("a twin handed over", kind, (int)i, rhi_stage_twin_put(dev, stage, 7 + i, w[i], OWN_WORDS, ~0u), 1);
    /* nearest, the engine's, two of mods, one that has no module, the ground's own value of a filter */
    const rhi_pipe_variant var = { .tex = { .used = 63, .filter = { 0, A, A, A, A, H }, .own = { 0, 0, 7, 8, 9, 7 } } };
    rhi_compile_job *job = rhi_compile_job_new(dev, &desc, NULL, 0, mod ? own : NULL, mod ? OWN_WORDS : 0, var, 0, 0);
    expect("a job under filters of mods", kind, 0, job != NULL, 1);
    if (!job) return;
    uint64_t key[RHI_PIPE_FORMS];
    view_form_keys(dev, &job->desc, &job->info, job->tw, var, 63, VK_FALSE, key);
    expect("the engine's filter as nearest", kind, 0, key[1] == key[0], 0);
    expect("two filters, one key", kind, 0, key[2] == key[3] || key[2] == key[0] || key[2] == key[1], 0);
    expect("a filter without a module, as nearest", kind, 0, key[4] == key[0], 1);
    if (ground) expect("a filter by the ground's value, as by the scene's", kind, 0, key[5] == key[2], 1);
    static const uint32_t k_form[6] = { 0, 0, 1, 2, 0, 1 };
    for (int f = 0; f < (ground ? 6 : 5); f++) {
        rhi_compile_job tw;
        rhi_pc_variant v, of;
        job->form = f;
        const bool drawn = job_twin_view(job, &tw);
        expect("a module in the stage's place", kind, f, drawn, k_form[f] != 0 || (f == 1 && !ground));
        if (!drawn || !k_form[f]) continue;
        expect("the module", kind, f, ((const uint32_t *)tw.fb)[2], k_form[f]);
        expect("the plain vertex stage", kind, f, tw.vb == job->vb, ground);
        pipe_variant_view(dev, &tw.desc, &tw.info, tw.tw, var, f, VK_FALSE, &v);
        pipe_variant_view(dev, &job->desc, &job->info, job->tw, var, f, VK_FALSE, &of);
        expect("the filter it is handed", kind, f, v.filter & 0xFFu, ground ? H : A);
        expect("the key of the view, that of the job", kind, f, rhi_pc_variant_key(&v), rhi_pc_variant_key(&of));
    }
    rhi_compile_job_discard(dev, job);
    twins_prune(dev);
    expect("the twins held", kind, 0, rhi_stage_twins(dev), 0);
}

/** @brief Check that a job made before its twin came finds it when it is made anew for the variant shown.
 * @param dev The device. */
static void check_late_twin(rhi_device *dev)
{
    enum { B = RHI_TEX_FILTER_SCENE_BOUND, S = 8 };
    uint32_t w[OWN_WORDS];
    own_module(w);
    rhi_set_tex_forms(rhi_tex_forms_one(B));
    const rhi_pipeline_desc desc = { .vert_spv = "psx_scene.vert.spv", .material_pipeline = true, .filter_twin = true, .frag_stage = S };
    rhi_compile_job *job = rhi_compile_job_new(dev, &desc, NULL, 0, w, OWN_WORDS, rhi_pipe_variant_current(), 0, 0);
    expect("a job ahead of its twin", "-", B, job != NULL, 1);
    if (!job) return;
    rhi_compile_job tw;
    expect("a job ahead of its twin, drawn with one", "-", B, job_twin_view(job, &tw), 0);
    w[2] = 1u;
    expect("a twin handed over", "-", B, rhi_stage_twin_put(dev, S, 0, w, OWN_WORDS, RHI_SPEC_MOD_TWIN), 1);
    rhi_compile_job_retarget(dev, job);
    expect("the twin after a retarget", "-", B, job_twin_view(job, &tw), 1);
    rhi_compile_job_discard(dev, job);
    rhi_set_tex_forms(rhi_tex_forms_one(RHI_TEX_FILTER_NEAREST));
}

/** @brief Check a mod's vertex stage: it is handed what the stock scene vertex stage declares.
 * @param dev The device. */
static void check_own_vertex(rhi_device *dev)
{
    uint32_t w[OWN_WORDS];
    own_module(w);
    const rhi_pipeline_desc desc = { .material_pipeline = true };
    const rhi_pipe_variant var = { .tex = rhi_tex_forms_one(RHI_TEX_FILTER_NEAREST) };
    rhi_pc_variant v;
    rhi_compile_job *job = rhi_compile_job_new(dev, &desc, w, OWN_WORDS, w, OWN_WORDS, var, 0, 0);
    expect("a job from a mod's vertex words", "material", 0, job != NULL, 1);
    if (!job) return;
    pipe_variant_view(dev, &job->desc, &job->info, job->tw, var, job->form, VK_FALSE, &v);
    expect("the ids a mod's vertex stage is handed", "material", 0, given(job->info.vs_ids, &v), 0x43);
    rhi_compile_job_discard(dev, job);
}

/** @brief Check the forms a pipeline is built for: a scene pipeline's are all in use, a terrain one's the terrain's, and the packed word keeps both. */
static void check_forms(void)
{
    const rhi_pipeline_desc scene = { 0 }, terrain = { .terrain_pipeline = true };
    const rhi_tex_forms t = { .used = 0x93, .filter = { 0, RHI_TEX_FILTER_SCENE_BOUND, 0, 0, RHI_TEX_FILTERS - 1, 0, 0, 1 }, .terrain = 4 };
    const rhi_tex_forms unnamed = { .used = 2, .filter = { 0, RHI_TEX_FILTER_SCENE_BOUND } };
    expect("a scene pipeline's forms", "-", 0, desc_forms_used(&scene, t), 0x93);
    expect("a terrain pipeline's forms", "-", 0, desc_forms_used(&terrain, t), 1u << 4);
    expect("a terrain pipeline's, its form not in use", "-", 0, desc_forms_used(&terrain, unnamed), 2);
    expect("a terrain pipeline's, nothing named", "-", 0, desc_forms_used(&terrain, (rhi_tex_forms){ 0 }), 1);
    s_tex_forms = tex_forms_pack(t);
    expect("the word of a set", "-", 0, rhi_tex_forms_same(tex_forms_shown(), t), 1);
    rhi_tex_forms mods = t;
    mods.own[1] = 7; mods.own[4] = 9; mods.own[2] = 11;   /* form 2 is not in use */
    const uint32_t epoch = rhi_pipe_variant_epoch();
    rhi_set_tex_forms(mods);
    mods.own[2] = 0;
    expect("the forms of two owners, shown", "-", 0, rhi_tex_forms_same(tex_forms_shown(), mods), 1);
    expect("two owners, as one", "-", 0, rhi_tex_forms_same(mods, t), 0);
    expect("another owner of the same filter, an epoch", "-", 0, rhi_pipe_variant_epoch() - epoch, 1);
    rhi_set_tex_forms(rhi_tex_forms_one(RHI_TEX_FILTERS));
    expect("a filter out of range, shown", "-", RHI_TEX_FILTERS, (uint64_t)rhi_tex_filter(), RHI_TEX_FILTER_NEAREST);
    expect("a filter out of range, wanted for models", "-", RHI_TEX_FILTERS, (uint64_t)rhi_tex_filter_models_wanted(), 0);
    rhi_set_tex_forms(rhi_tex_forms_one(RHI_TEX_FILTER_SCENE_BOUND));
    expect("a filter for models, wanted", "-", RHI_TEX_FILTER_SCENE_BOUND, (uint64_t)(rhi_tex_filter_models_wanted() != 0), 1);
    rhi_set_tex_forms(rhi_tex_forms_one(RHI_TEX_FILTER_NEAREST));
}

/** @brief Check what the producers are asked for, the reach of the models' bounds and the terrain's table, under the forms drawn and those announced. */
static void check_wanted(void)
{
    static const struct { const char *name; rhi_tex_forms tex; int reach, terrain; } k_sets[] = {
        { "nearest", { .used = 1 }, 0, 0 },
        { "models alone, behind a form of the terrain's kind",
          { .used = 7, .filter = { 0, RHI_TEX_FILTER_BILINEAR_HALF_ART, RHI_TEX_FILTER_SCENE_BOUND } }, 1, 0 },
        { "the terrain alone", { .used = 3, .filter = { 0, RHI_TEX_FILTER_BILINEAR_INT_ART }, .terrain = 1 }, 0, 1 },
        { "both", { .used = 6, .filter = { 0, RHI_TEX_FILTER_BILINEAR_INT_ART, RHI_TEX_FILTER_SCENE_BOUND }, .terrain = 1 }, 1, 1 },
    };
    for (size_t i = 0; i < sizeof k_sets / sizeof k_sets[0]; i++)
        for (int drawn = 0; drawn < 2; drawn++) {
            rhi_set_tex_forms(drawn ? k_sets[i].tex : k_sets[0].tex);
            rhi_announce_tex_forms(drawn ? k_sets[0].tex : k_sets[i].tex);
            expect(k_sets[i].name, drawn ? "reach, drawn" : "reach, announced", 0, (uint64_t)rhi_tex_filter_models_wanted(), (uint64_t)k_sets[i].reach);
            expect(k_sets[i].name, drawn ? "terrain, drawn" : "terrain, announced", 0, (uint64_t)rhi_tex_filter_terrain_wanted(), (uint64_t)k_sets[i].terrain);
        }
    for (int f = 0; f <= RHI_TEX_FILTERS; f++)
        expect("reach on models", "-", (uint32_t)f, (uint64_t)rhi_tex_filter_models_reach(f), f >= RHI_TEX_FILTER_SCENE_BOUND && f < RHI_TEX_FILTERS);
    rhi_set_tex_forms(k_sets[0].tex);
}

/** @brief Check the count of a pipeline that got one of the two objects it lacked: failed, not rebuilt, the form named by the pipeline and in the counts; with the second it is rebuilt.
 * @param dev The device, no rebuild in flight. */
static void check_partial(rhi_device *dev)
{
    enum { B = RHI_TEX_FILTER_SCENE_BOUND, F = RHI_TEX_FILTER_SCENE_FREE };
    rhi_pipeline p = { .desc = { .filter_twin = true },
                       .info = { .desc_hash = 1, .vs_hash = 2, .fs_hash = 3, .tvs_hash = 4, .tfs_hash = 5, .fs_ids = 1u,
                                 .tfs_ids = 1u | 1u << RHI_SPEC_TEX_FILTER } };
    dev->rb.target.tex = (rhi_tex_forms){ .used = 7, .filter = { 0, B, F } };
    uint64_t key[RHI_PIPE_FORMS];
    (void)pipe_form_keys(dev, &p, dev->rb.target, key);
    pipe_compiled fresh[RHI_PIPE_FORMS] = { { .key = key[0] } };
    (void)pipe_take(dev, &p, rhi_pipe_variant_current(), fresh, 1, false, false);
    expect("the failed forms of a pipeline with nothing failed", "-", 0, rhi_pipeline_forms_failed(&p), 0);
    rhi_rebuild_stats st = { 0 };
    fresh[0].key = key[2];
    rebuild_give(dev, &p, fresh, 1, &st);
    expect("one of two objects missing, rebuilt", "-", B, st.rebuilt, 0);
    expect("one of two objects missing, failed", "-", B, st.failed, 1);
    expect("one of two objects missing, its form in the counts", "-", B, st.forms_failed, 1u << 1);
    expect("one of two objects missing, its form", "-", B, rhi_pipeline_forms_failed(&p), 1u << 1);
    st = (rhi_rebuild_stats){ 0 };
    fresh[0].key = key[1];
    rebuild_give(dev, &p, fresh, 1, &st);
    expect("the second object, rebuilt", "-", B, st.rebuilt, 1);
    expect("the second object, failed", "-", B, st.failed + st.forms_failed + rhi_pipeline_forms_failed(&p), 0);
}

/** @brief Check that the census counts a base of as many variants as a pipeline can have: every view in every form. */
static void check_census(void)
{
    rhi_pc_variant v[6 * RHI_PIPE_FORMS] = { 0 };
    const int n = (int)(sizeof v / sizeof v[0]);
    for (int i = 0; i < n; i++) v[i].desc_hash = (uint64_t)i + 1u;
    expect("the census's distinct create infos of one base", "-", 0, rhi_pc_add_base((rhi_pipe_site)0, v, n), (uint64_t)n);
}

/** @brief Run every blend mode under every filter in every form, and a mod's stages in every kind of pipeline.
 * @return 0 when all hold. */
int main(void)
{
    static rhi_device dev;
    check_forms();
    check_wanted();
    check_partial(&dev);
    check_census();
    for (int i = 0; i < RHI_TEX_FILTERS * RHI_PIPE_FORMS; i++) {
        const int filter = i / RHI_PIPE_FORMS, form = i % RHI_PIPE_FORMS;
        for (int b = 0; b <= RHI_BLEND_ADD_QUARTER; b++) check_twins(&dev, b, form, filter);
        check_terrain(&dev, form, filter);
    }
    const uint64_t contract = 0x1D9, filtered = (uint64_t)1 << RHI_SPEC_TEX_FILTER;   /* 0 3 4 6 7 8 */
    check_own(&dev, "post-process", (rhi_pipeline_desc){ .postfx = true }, 0, 0);
    check_own(&dev, "material", (rhi_pipeline_desc){ .material_pipeline = true }, contract, contract | filtered);
    check_own(&dev, "material without a twin", (rhi_pipeline_desc){ .material_pipeline = true }, contract, 0);
    check_own(&dev, "terrain", (rhi_pipeline_desc){ .terrain_pipeline = true }, 0x3D5 | filtered, 0);   /* 0 2 4 6 7 8 9 */
    check_own_vertex(&dev);
    check_store(&dev);
    check_late_twin(&dev);
    check_named(&dev);
    check_mod_filter(&dev, false, false);
    check_mod_filter(&dev, true, false);
    check_mod_filter(&dev, true, true);
    printf("rhi_filter_const_test: %d checks, %d failed: %s\n", s_checked, s_failed, s_failed ? "FAIL" : "PASS");
    return s_failed != 0;
}
