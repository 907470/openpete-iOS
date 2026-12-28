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
    pipe_variant_view(dev, &job->desc, &job->info, job->variant, job->form, job->slot_contest, v);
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
    if (twin) desc.filter_twin = true, desc.frag_twin_words = w, desc.frag_twin_n = OWN_WORDS;
    const rhi_pipe_variant var = { .tex = rhi_tex_forms_one(filter) };
    rhi_compile_job tw;
    rhi_pc_variant v;
    rhi_compile_job *job = rhi_compile_job_new(dev, &desc, NULL, 0, w, OWN_WORDS, var, 0, 0);
    expect("a job from a mod's words", kind, filter, job != NULL, 1);
    if (!job) return;
    pipe_variant_view(dev, &job->desc, &job->info, var, job->form, VK_FALSE, &v);
    expect("the ids a mod's fragment stage is handed", kind, filter, given(job->info.fs_ids, &v), frag);
    const bool drawn = job_twin_view(job, &tw);
    expect("a filtered twin", kind, filter, drawn, twin != 0);
    if (drawn) {
        pipe_variant_view(dev, &tw.desc, &tw.info, var, tw.form, VK_FALSE, &v);
        expect("the ids the filtered twin is handed", kind, filter, given(tw.info.fs_ids, &v), twin);
    }
    rhi_compile_job_discard(dev, job);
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
    pipe_variant_view(dev, &job->desc, &job->info, var, job->form, VK_FALSE, &v);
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
    rhi_set_tex_forms(rhi_tex_forms_one(RHI_TEX_FILTERS));
    expect("a filter out of range, shown", "-", RHI_TEX_FILTERS, (uint64_t)rhi_tex_filter(), RHI_TEX_FILTER_NEAREST);
    expect("a filter out of range, wanted for models", "-", RHI_TEX_FILTERS, (uint64_t)rhi_tex_filter_models_wanted(), 0);
    rhi_set_tex_forms(rhi_tex_forms_one(RHI_TEX_FILTER_SCENE_BOUND));
    expect("a filter for models, wanted", "-", RHI_TEX_FILTER_SCENE_BOUND, (uint64_t)(rhi_tex_filter_models_wanted() != 0), 1);
    rhi_set_tex_forms(rhi_tex_forms_one(RHI_TEX_FILTER_NEAREST));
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
    (void)pipe_take(dev, &p, rhi_pipe_variant_current(), fresh, 1, false);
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
    printf("rhi_filter_const_test: %d checks, %d failed: %s\n", s_checked, s_failed, s_failed ? "FAIL" : "PASS");
    return s_failed != 0;
}
