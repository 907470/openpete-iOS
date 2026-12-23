/* tests/unit/rhi_filter_const_test.c - the filter constant of a filtered twin
 * carries its pipeline's blend class.
 *
 * A scene stage's constant 10 holds the texel filter in bits 0-7 and the class
 * of the pipeline's blend from RHI_SPEC_TEX_FILTER_BLEND_SHIFT up: 0 opaque, 1
 * a blend that reads the source's alpha, 2 one whose source factor is
 * constant. Without the class a blended face draws at nearest coverage and no
 * error is reported. Two views of one job hand the constant over: the job's
 * own, from which its key is taken, and the copy it compiles from, whose own
 * stages are the twins (job_twin_view). Over every blend mode and every
 * filter the test builds both, fills the fragment stage's specialization data
 * as a create does and holds the value to a table written here; both views
 * must have one key. A terrain pipeline and one without twins take the filter
 * alone or nothing. */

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

/** @brief Return the value a view's fragment stage receives for constant 10, UINT32_MAX when it gets none.
 * @param dev The device.
 * @param job The view's job.
 * @param v Receives the view's variant description.
 * @return The value. */
static uint32_t handed(const rhi_device *dev, const rhi_compile_job *job, rhi_pc_variant *v)
{
    stage_spec s;
    pipe_variant_view(dev, &job->desc, &job->info, job->variant, job->slot_contest, v);
    const VkSpecializationInfo *info = stage_spec_fill(&s, job->info.fs_ids, v);
    for (uint32_t i = 0; info && i < info->mapEntryCount; i++)
        if (s.e[i].constantID == RHI_SPEC_TEX_FILTER) return s.d[i];
    return UINT32_MAX;
}

/** @brief Check a job with filtered twins under one blend mode and filter.
 * @param dev The device.
 * @param b Row of k_blend.
 * @param filter The filter. */
static void check_twins(const rhi_device *dev, int b, int filter)
{
    static const uint32_t byte = 0;
    rhi_compile_job job = { .desc = { .blend = k_blend[b].mode, .filter_twin = true },
                            .tname = { "a_filt.vert.spv", "a_filt.frag.spv" },
                            .tb = { &byte, &byte }, .tbn = { 4, 4 },
                            .info = { .desc_hash = 1, .vs_hash = 2, .fs_hash = 3, .tvs_hash = 4, .tfs_hash = 5,
                                      .fs_ids = 1u, .tfs_ids = 1u | 1u << RHI_SPEC_TEX_FILTER },
                            .variant = { .filter = (uint8_t)filter } };
    rhi_compile_job tw;
    rhi_pc_variant own, copy;
    const uint32_t plain = handed(dev, &job, &own);
    const bool drawn = job_twin_view(&job, &tw);
    expect("the twins draw", k_blend[b].name, filter, drawn, rhi_tex_filter_on_models(filter) != 0);
    expect("the plain stage's constant 10", k_blend[b].name, filter, plain, UINT32_MAX);
    if (!drawn) {
        expect("the filter in the key at nearest", k_blend[b].name, filter, own.filter, 0);
        return;
    }
    const uint32_t want = (uint32_t)filter | k_blend[b].cls << RHI_SPEC_TEX_FILTER_BLEND_SHIFT;
    expect("constant 10 of the compiled copy", k_blend[b].name, filter, handed(dev, &tw, &copy), want);
    expect("the filter in the job's key", k_blend[b].name, filter, own.filter, want);
    expect("one key for both views", k_blend[b].name, filter,
           rhi_pc_variant_key(&copy), rhi_pc_variant_key(&own));
}

/** @brief Check a blended terrain pipeline under one filter: its stage declares constant 10 and receives no class.
 * @param dev The device.
 * @param filter The filter. */
static void check_terrain(const rhi_device *dev, int filter)
{
    rhi_compile_job job = { .desc = { .blend = RHI_BLEND_ALPHA, .terrain_pipeline = true },
                            .info = { .fs_ids = 1u << RHI_SPEC_TEX_FILTER }, .variant = { .filter = (uint8_t)filter } };
    rhi_pc_variant v;
    expect("a terrain stage's constant 10", "alpha", filter, handed(dev, &job, &v),
           rhi_tex_filter_on_models(filter) ? RHI_TEX_FILTER_BILINEAR_HALF_ART : (uint32_t)filter);
}

/** @brief Run every blend mode under every filter.
 * @return 0 when all hold. */
int main(void)
{
    static rhi_device dev;
    for (int filter = 0; filter < RHI_TEX_FILTERS; filter++) {
        for (int b = 0; b <= RHI_BLEND_ADD_QUARTER; b++) check_twins(&dev, b, filter);
        check_terrain(&dev, filter);
    }
    printf("rhi_filter_const_test: %d checks, %d failed: %s\n", s_checked, s_failed, s_failed ? "FAIL" : "PASS");
    return s_failed != 0;
}
