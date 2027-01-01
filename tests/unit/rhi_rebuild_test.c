/* tests/unit/rhi_rebuild_test.c - a change of texture filters over pipelines
 * whose fragment stages are drawn with a module for each filter: what is shown
 * when, and with which object (rhi_fake_driver.h); and what is drawn with an
 * image whose descriptor set could not be made. */

#include "rhi_fake_driver.h"

#include <unistd.h>   /* dup, dup2 */

/** @brief Return the forms of a table: nearest, and two filters.
 * @param one The filter of form 1, 0 for none; from 0x10 on one that reads two texels far.
 * @param two The filter of form 2, 0 for none.
 * @param was The two forms before, tens and ones, one more than the form each; 0 for the same. */
static rhi_pipe_variant table(uint64_t one, uint64_t two, int was)
{
    rhi_pipe_variant v = { .tex = { .used = 1 } };
    const uint64_t own[3] = { 0, one, two };
    for (int f = 1; f < 3; f++) {
        if (!own[f]) continue;
        v.tex.used |= (uint8_t)(1u << f);
        v.tex.filter[f] = RHI_TEX_FILTER_SCENE_BOUND;
        v.tex.own[f] = own[f];
        v.tex.reach[f] = own[f] >= 0x10 ? 2 : 1;
    }
    v.tex.was[1] = (uint8_t)(was / 10);
    v.tex.was[2] = (uint8_t)(was % 10);
    return v;
}

/** @brief Return the forms of a table with one filter for every kind of surface: a single form, and none that is nearest.
 * @param own The filter. */
static rhi_pipe_variant whole(uint64_t own)
{
    rhi_pipe_variant v = { .tex = { .used = 1 } };
    v.tex.filter[0] = RHI_TEX_FILTER_SCENE_BOUND;
    v.tex.own[0] = own;
    v.tex.reach[0] = 1;
    return v;
}

/** @brief Give a stage its module with a filter, named by the filter. */
static void put(uint64_t stage, uint64_t own) { (void)rhi_stage_twin_put(&s_dev, stage, own, module_words((uint32_t)own), WORDS, ~0u); }

/** @brief Show a table with everything there is of it, and leave nothing out. */
static void show(rhi_pipe_variant v)
{
    (void)rhi_rebuild_request(&s_dev, v, false);
    (void)work(0);
    (void)poll(NULL);
    IS("a table shown whole", rhi_rebuild_pending(&s_dev), 0);
}

/* ---- the cases ---- */

enum { A = 0x11, B = 2, C = 3, D = 4, E = 5 };
static uint64_t s_scene;   /* the engine's stage */
enum { LIGHT = 8, HEAVY = 12, OTHER = 16 };

/** @brief Return how many forms of materials' pipelines draw the filter shown and how many do not, as a hundred of the first and ones of the second. */
static unsigned filtered(void)
{
    unsigned with = 0, without = 0;
    rhi_stage_twins_drawn(&s_dev, &with, &without);
    return with * 100u + without;
}

/** @brief The engine's surfaces change in one call, without waiting for a material; each material follows by itself, all its pipelines at once. */
static void case_groups(rhi_pipeline *e, rhi_pipeline *light, rhi_pipeline *const heavy[2])
{
    rhi_rebuild_stats st = { 0 };
    const uint32_t plain = draws(e, 0);
    IS("plain at first", draws(light, 0), PLAIN);
    put(s_scene, A);
    put(LIGHT, A);
    (void)rhi_stage_twin_await(&s_dev, HEAVY, A);
    (void)rhi_rebuild_request(&s_dev, table(A, 0, 0), false);
    IS("jobs of the light one", work(LIGHT), 1);
    IS("a material ahead of the engine changes nothing", poll(&st), 0);
    IS("and draws what it drew", draws(light, 0), PLAIN);
    IS("jobs of the engine", work(s_scene), 1);
    IS("a job for one without its module", s_dev.cpool->queued, 0);
    IS("the table is shown", poll(&st), 1);
    IS("the engine draws it", draws(e, 1), A);
    IS("nearest beside it", draws(e, 0), plain);
    IS("so does the light one", draws(light, 1), A);
    IS("the heavy one is as it was", draws(heavy[0], 1), PLAIN);
    IS("its state", rhi_stage_twin_state(&s_dev, HEAVY, A), RHI_TWIN_OUT);
    IS("the light one's", rhi_stage_twin_state(&s_dev, LIGHT, A), RHI_TWIN_DRAWN);
    IS("one filtered, two not", filtered(), 102);
    IS("a form that waits is no failed one", st.failed + rhi_pipeline_forms_failed(heavy[0]), 0);
    IS("shown", rhi_tex_forms_same(rhi_pipe_variant_current().tex, table(A, 0, 0).tex), 1);
    IS("nothing owed", rhi_stage_twins_owed(&s_dev), 0);
    put(HEAVY, A);
    IS("the state of one that came", rhi_stage_twin_state(&s_dev, HEAVY, A), RHI_TWIN_HELD);
    IS("one owed", rhi_stage_twins_owed(&s_dev), 1);
    (void)rhi_rebuild_request(&s_dev, table(A, 0, 0), false);
    IS("two jobs", s_dev.cpool->queued, 2);
    job_end(job_take(HEAVY));
    (void)poll(&st);
    IS("half a material changes nothing", draws(heavy[0], 1) == PLAIN && draws(heavy[1], 1) == PLAIN, 1);
    IS("nor what is counted", filtered(), 102);
    (void)work(0);
    IS("the whole of it", poll(&st), 1);
    IS("changes", draws(heavy[0], 1) == A && draws(heavy[1], 1) == A, 1);
    IS("and ends it", st.ended && !rhi_rebuild_pending(&s_dev), 1);
    IS("all filtered", filtered(), 300);
    put(s_scene, B);
    (void)rhi_stage_twin_await(&s_dev, LIGHT, B);
    (void)rhi_stage_twin_refuse(&s_dev, LIGHT, B, false);
    IS("a filter neither shown nor asked for owes nothing", rhi_stage_twins_owed(&s_dev), 0);
    (void)rhi_rebuild_request(&s_dev, table(B, 0, 0), false);
    put(LIGHT, B);
    IS("one asked for does", rhi_stage_twins_owed(&s_dev), 1);
    (void)rhi_rebuild_request(&s_dev, table(A, 0, 0), false);
    (void)work(0);
    (void)poll(NULL);
    (void)rhi_rebuild_request(&s_dev, table(A, 0, 0), false);
    IS("a table that needs nothing", s_dev.cpool->queued, 0);
    (void)poll(NULL);
}

/** @brief A material keeps the object of the form its surface had, whatever number that has now, until its own is there; the bounds stay wide enough for it. */
static void case_was(rhi_pipeline *e, rhi_pipeline *light)
{
    for (int i = 0; i < 4; i++) { put(s_scene, (uint64_t)B + (uint64_t)i); }
    put(LIGHT, B);
    put(HEAVY, B);
    show(table(A, B, 0));
    IS("two filters", draws(light, 1) == A && draws(light, 2) == B && draws(e, 2) == B, 1);
    IS("the reach", rhi_tex_filter_models_wanted(), 2);
    /* The two change places: nothing is compiled. */
    const uint32_t before = s_creates;
    put(s_scene, A); put(LIGHT, A); put(HEAVY, A); put(s_scene, B); put(LIGHT, B); put(HEAVY, B);
    show(table(B, A, 32));
    IS("the other way round", draws(light, 1) == B && draws(light, 2) == A, 1);
    IS("without a compile", s_creates - before, 0);
    /* Form 1 was form 2, and form 2, a new filter, was form 1. */
    put(s_scene, A); put(s_scene, C);
    put(LIGHT, A);
    put(HEAVY, A); put(HEAVY, C);
    (void)rhi_stage_twin_await(&s_dev, LIGHT, C);
    (void)rhi_rebuild_request(&s_dev, table(A, C, 32), false);
    (void)work(0);
    (void)poll(NULL);
    IS("one that is out keeps its surface's object", draws(light, 2), B);
    IS("the other form has its own", draws(light, 1), A);
    put(LIGHT, C);
    show(table(A, C, 0));
    IS("then its own", draws(light, 2), C);
    /* From the wide filter to a narrow one. */
    put(s_scene, D); put(HEAVY, D);
    (void)rhi_stage_twin_await(&s_dev, LIGHT, D);
    (void)rhi_rebuild_request(&s_dev, table(D, C, 0), false);
    (void)work(0);
    (void)poll(NULL);
    IS("the wide filter drawn on", draws(light, 1), A);
    IS("its reach", rhi_tex_filter_models_wanted(), 2);
    put(LIGHT, D);
    show(table(D, C, 0));
    IS("the narrow one", draws(light, 1), D);
    IS("its reach at last", rhi_tex_filter_models_wanted(), 1);
    /* To nearest: plain in the call that shows the table. */
    (void)rhi_stage_twin_await(&s_dev, LIGHT, E);
    put(s_scene, E); put(HEAVY, E);
    (void)rhi_rebuild_request(&s_dev, table(E, 0, 0), false);
    (void)work(0);
    (void)poll(NULL);
    IS("still the one before", draws(light, 1), D);
    show(table(0, 0, 0));
    IS("plain at once", draws(light, 0), PLAIN);
    IS("no reach", rhi_tex_filter_models_wanted(), 0);
}

/** @brief A pipeline that a material gets while its module is out draws plain, and gets the module as the others do. */
static void case_new(void)
{
    put(s_scene, A); put(LIGHT, A); put(HEAVY, A);
    show(table(A, 0, 0));
    (void)rhi_stage_twin_await(&s_dev, OTHER, A);
    rhi_pipeline *p = material(OTHER, RHI_BLEND_NONE);
    IS("a new one, plain", draws(p, 1), PLAIN);
    IS("without a failure", rhi_pipeline_forms_failed(p), 0);
    put(OTHER, A);
    show(table(A, 0, 0));
    IS("a new one, filtered", draws(p, 1), A);
    show(table(0, 0, 0));
    rhi_destroy_pipeline(&s_dev, p);
}

/** @brief A refused compile is tried once more; then a material draws plain by itself, and an engine's stage keeps the table from being shown. */
static void case_refused(rhi_pipeline *e, rhi_pipeline *light, rhi_pipeline *const heavy[2])
{
    rhi_rebuild_stats st = { 0 };
    /* Once: nobody sees it. */
    put(s_scene, 0x21); put(LIGHT, 0x21); put(HEAVY, 0x21);
    s_refuse = 0x21; s_refusals = 1;
    show(table(0x21, 0, 0));
    IS("one refusal", draws(e, 1) == 0x21 && draws(light, 1) == 0x21, 1);
    /* A material's, for good; its module has a name of its own here. */
    put(s_scene, 0x22); put(HEAVY, 0x22);
    (void)rhi_stage_twin_put(&s_dev, LIGHT, 0x22, module_words(0x999), WORDS, ~0u);
    s_refuse = 0x999; s_refusals = 100;
    (void)rhi_rebuild_request(&s_dev, table(0x22, 0, 0), false);
    (void)work(0);
    IS("shown without it", poll(&st), 1);
    IS("refused twice and no more", 100 - s_refusals, 2);
    IS("the engine and the other", draws(e, 1) == 0x22 && draws(heavy[1], 1) == 0x22, 1);
    (void)work(0);
    (void)poll(&st);
    IS("plain", draws(light, 1), PLAIN);
    IS("counted as not filtered", filtered(), 201);
    IS("its state", rhi_stage_twin_state(&s_dev, LIGHT, 0x22), RHI_TWIN_REFUSED);
    IS("one pair told, no filter", st.pairs_refused == 1 && !st.refused_own && !st.no_memory && st.ended, 1);
    (void)rhi_stage_twin_put(&s_dev, LIGHT, 0x22, module_words(0x999), WORDS, ~0u);
    show(table(0, 0, 0));
    put(s_scene, 0x22); put(HEAVY, 0x22); (void)rhi_stage_twin_put(&s_dev, LIGHT, 0x22, module_words(0x999), WORDS, ~0u);
    show(table(0x22, 0, 0));
    IS("not tried again in this run", 100 - s_refusals, 2);
    /* The engine's. */
    put(s_scene, 0x23); put(LIGHT, 0x23); put(HEAVY, 0x23);
    (void)rhi_rebuild_request(&s_dev, table(0x23, 0, 0), false);
    s_refuse = 0x23; s_refusals = 2;
    (void)work(s_scene);
    s_refusals = 0;
    (void)work(0);
    st = (rhi_rebuild_stats){ 0 };
    IS("told", poll(&st), 1);
    IS("whose", st.refused_own, 0x23);
    IS("over", st.ended && !rhi_rebuild_pending(&s_dev), 1);
    IS("nothing of it is shown", draws(e, 1) == 0x22 && draws(heavy[0], 1) == 0x22 && draws(light, 1) == PLAIN, 1);
    IS("the table before is", st.shown.tex.own[1], 0x22);
    /* For want of memory: no verdict. */
    s_refusal = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    put(s_scene, 0x24); put(HEAVY, 0x24); (void)rhi_stage_twin_put(&s_dev, LIGHT, 0x24, module_words(0x998), WORDS, ~0u);
    s_refuse = 0x998; s_refusals = 2;
    (void)rhi_rebuild_request(&s_dev, table(0x24, 0, 0), false);
    (void)work(0);
    st = (rhi_rebuild_stats){ 0 };
    (void)poll(&st);
    IS("memory is told of", st.no_memory && !st.pairs_refused && !st.refused_own, 1);
    IS("and is no refusal", rhi_stage_twin_state(&s_dev, LIGHT, 0x24) != RHI_TWIN_REFUSED, 1);
    put(s_scene, 0x25); put(HEAVY, 0x25); put(LIGHT, 0x25);
    s_refuse = 0x25; s_refusals = 2;
    (void)rhi_rebuild_request(&s_dev, table(0x25, 0, 0), false);
    (void)work(s_scene);
    s_refusals = 0;
    (void)work(0);
    st = (rhi_rebuild_stats){ 0 };
    (void)poll(&st);
    IS("memory for an engine's stage", st.no_memory && st.refused_own == 0x25 && draws(e, 1) == 0x24, 1);
    s_refusal = VK_ERROR_UNKNOWN;
    show(table(0, 0, 0));
}

/** @brief A material whose pipelines are filtered gets another one, refused at its first create: that one draws plain till the rebuild it owes, which gives it the filter or takes the filter from the whole material. */
static void case_late_refused(rhi_pipeline *e, rhi_pipeline *light)
{
    put(s_scene, 0x41); put(LIGHT, 0x41); put(HEAVY, 0x41);
    show(table(0x41, 0, 0));
    s_refuse = 0x41; s_refusals = 1;
    rhi_pipeline *p = material(LIGHT, RHI_BLEND_ALPHA);
    IS("refused once: plain beside a filtered one", draws(p, 1) == PLAIN && draws(light, 1) == 0x41, 1);
    IS("a rebuild is owed", rhi_stage_twins_owed(&s_dev), 1);
    show(table(0x41, 0, 0));
    IS("which filters it", draws(p, 1) == 0x41 && draws(light, 1) == 0x41, 1);
    IS("and is owed no more", rhi_stage_twins_owed(&s_dev), 0);
    rhi_destroy_pipeline(&s_dev, p);
    /* For good, in a table where no form is nearest: the filtered ones hold no plain object. */
    put(s_scene, 0x42); put(LIGHT, 0x42); put(HEAVY, 0x42);
    show(whole(0x42));
    s_refuse = 0x42; s_refusals = 100;
    p = material(LIGHT, RHI_BLEND_ALPHA);
    IS("refused for good: plain first", draws(p, 0) == PLAIN && draws(light, 0) == 0x42, 1);
    rhi_rebuild_stats st = { 0 };
    (void)rhi_rebuild_request(&s_dev, whole(0x42), false);
    (void)work(0);
    (void)poll(&st);
    IS("the other keeps its filter till its plain object is there", draws(light, 0), 0x42);
    IS("which the pool builds and not the display owner", work(0), 1);
    (void)poll(&st);
    IS("the first create and two tries", 100 - s_refusals, 3);
    IS("one pair told, no filter", st.pairs_refused == 1 && !st.refused_own && st.ended, 1);
    IS("the whole material is plain", draws(p, 0) == PLAIN && draws(light, 0) == PLAIN, 1);
    IS("the engine is not", draws(e, 0), 0x42);
    IS("no rebuild is owed behind it", rhi_stage_twins_owed(&s_dev), 0);
    s_refusals = 0;
    show(table(0, 0, 0));
    rhi_destroy_pipeline(&s_dev, p);
}

/** @brief A change on the way stops what was asked for before: what waits is never run, what runs is waited for, and none of it is seen. */
static void case_halt(rhi_pipeline *e, rhi_pipeline *light)
{
    put(s_scene, 0x31); put(LIGHT, 0x31); put(HEAVY, 0x31);
    (void)rhi_rebuild_request(&s_dev, table(0x31, 0, 0), false);
    pool_item *running = job_take(s_scene);
    const uint32_t before = s_creates;
    IS("one runs", rhi_rebuild_halt(&s_dev), 0);
    IS("the others are dropped", s_dev.cpool->queued, 0);
    IS("still", rhi_rebuild_halt(&s_dev), 0);
    IS("nothing is taken", poll(NULL), 0);
    job_end(running);
    IS("it came back", rhi_rebuild_halt(&s_dev), 1);
    IS("and is not shown", poll(NULL) || draws(e, 0) != draws(e, 1), 0);
    put(s_scene, 0x32); put(LIGHT, 0x32); put(HEAVY, 0x32);
    show(table(0x32, 0, 0));
    IS("the third table", draws(e, 1) == 0x32 && draws(light, 1) == 0x32, 1);
    IS("one compile of the second, four of the third", s_creates - before, 5);
    /* Back to the one that was stopped. */
    put(s_scene, 0x33); put(LIGHT, 0x33); put(HEAVY, 0x33);
    (void)rhi_rebuild_request(&s_dev, table(0x33, 0, 0), false);
    IS("nothing runs", rhi_rebuild_halt(&s_dev), 1);
    show(table(0x33, 0, 0));
    IS("goes on", draws(e, 1) == 0x33 && draws(light, 1) == 0x33, 1);
    /* A, B, A with the results the other way round. */
    put(s_scene, 0x34); put(LIGHT, 0x34); put(HEAVY, 0x34);
    (void)rhi_rebuild_request(&s_dev, table(0x34, 0, 0), false);
    pool_item *late = job_take(s_scene);
    (void)rhi_rebuild_request(&s_dev, table(0x33, 0, 0), false);
    (void)work(0);
    (void)poll(NULL);
    job_end(late);
    (void)poll(NULL);
    IS("a late result is not shown", draws(e, 1), 0x33);
    IS("nor held", e->obj_n, 2);
    /* A result of the second that arrives while the third is built. */
    put(s_scene, 0x35); put(LIGHT, 0x35); put(HEAVY, 0x35);
    (void)rhi_rebuild_request(&s_dev, table(0x35, 0, 0), false);
    late = job_take(s_scene);
    put(s_scene, 0x36); put(LIGHT, 0x36); put(HEAVY, 0x36);
    (void)rhi_rebuild_request(&s_dev, table(0x36, 0, 0), false);
    job_end(late);
    IS("a result of the second shows nothing", poll(NULL), 0);
    show(table(0x36, 0, 0));
    IS("nor takes the third one's place", draws(e, 1), 0x36);
    show(table(0, 0, 0));
}

/** @brief Want of memory, at a pipeline's layout or at a module, belongs to the choice in which it happened: the next one, the same filter too, is tried anew while the first one's set is still active. */
static void case_memory(rhi_pipeline *light)
{
    rhi_rebuild_stats st = { 0 };
    for (int how = 0; how < 4; how++) {   /* another filter; the same; the same ahead of any poll; the same, short at the modules */
        const uint64_t one = 0x51u + 2u * (uint64_t)how, next = how ? one : one + 1u;
        put(s_scene, one); put(LIGHT, one); put(HEAVY, one);
        s_refusal = VK_ERROR_OUT_OF_DEVICE_MEMORY;
        (void)rhi_rebuild_request(&s_dev, table(one, 0, 0), false);
        (void)work(s_scene);
        s_modules_refused = how == 3 ? 4 : 0;   /* a try asks for the vertex and the fragment module before it looks at either */
        s_layouts_refused = how == 3 ? 0 : 2;
        IS("two tries of the material", work(LIGHT), 2);
        IS("both refused", s_layouts_refused + s_modules_refused, 0);
        pool_item *running = job_take(HEAVY);
        if (how != 2) (void)poll(&st);
        IS("memory is told of, and no refusal", (how == 2 || st.no_memory) && !st.pairs_refused && rhi_stage_twin_state(&s_dev, LIGHT, one) != RHI_TWIN_REFUSED, 1);
        s_refusal = VK_ERROR_UNKNOWN;
        (void)rhi_rebuild_halt(&s_dev);
        job_end(running);
        IS("the first choice is over", rhi_rebuild_halt(&s_dev), 1);
        put(s_scene, next); put(LIGHT, next); put(HEAVY, next);
        (void)rhi_rebuild_request(&s_dev, table(next, 0, 0), false);
        (void)work(0);
        st = (rhi_rebuild_stats){ 0 };
        (void)poll(&st);
        IS("the next choice has its memory", !st.no_memory && draws(light, 1) == next, 1);
        show(table(0, 0, 0));
    }
}

/** @brief Want of memory over a material that nobody was told of yet, since a pipeline of the engine is out, is not told of the next choice. */
static void case_memory_untold(rhi_pipeline *light)
{
    rhi_rebuild_stats st = { 0 };
    put(s_scene, 0x81); put(LIGHT, 0x81); put(HEAVY, 0x81);
    (void)rhi_rebuild_request(&s_dev, table(0x81, 0, 0), false);
    s_refusal = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    s_layouts_refused = 2;
    (void)work(LIGHT);
    s_refusal = VK_ERROR_UNKNOWN;
    IS("not told with the engine out", poll(&st), 0);
    put(s_scene, 0x82); put(LIGHT, 0x82); put(HEAVY, 0x82);
    (void)rhi_rebuild_request(&s_dev, table(0x82, 0, 0), false);
    (void)work(0);
    st = (rhi_rebuild_stats){ 0 };
    (void)poll(&st);
    IS("the next choice has its memory", !st.no_memory && draws(light, 1) == 0x82, 1);
    show(table(0, 0, 0));
}

/** @brief A stage counts as drawn with a filter once every pipeline of it has its object: not while one is out, and not when one found no memory. */
static void case_answered(void)
{
    enum { OWN = 0x91 };
    put(s_scene, OWN); put(LIGHT, OWN); put(HEAVY, OWN);
    (void)rhi_rebuild_request(&s_dev, table(OWN, 0, 0), false);
    IS("out", rhi_stage_twin_state(&s_dev, HEAVY, OWN), RHI_TWIN_HELD);
    (void)work(0);
    (void)poll(NULL);
    IS("answered", rhi_stage_twin_state(&s_dev, HEAVY, OWN), RHI_TWIN_DRAWN);
    s_refuse = OWN; s_refusals = 1;
    rhi_pipeline *p = material(HEAVY, RHI_BLEND_ADD);
    IS("one more, refused at first", rhi_stage_twin_state(&s_dev, HEAVY, OWN), RHI_TWIN_HELD);
    (void)rhi_rebuild_request(&s_dev, table(OWN, 0, 0), false);
    IS("and out for its second try", rhi_stage_twin_state(&s_dev, HEAVY, OWN), RHI_TWIN_HELD);
    (void)work(0);
    (void)poll(NULL);
    IS("answered again", rhi_stage_twin_state(&s_dev, HEAVY, OWN), RHI_TWIN_DRAWN);
    rhi_destroy_pipeline(&s_dev, p);
    s_refusal = VK_ERROR_OUT_OF_DEVICE_MEMORY; s_refusals = 3;
    p = material(HEAVY, RHI_BLEND_ADD);
    show(table(OWN, 0, 0));
    IS("all tries are used up", s_refusals, 0);
    IS("want of memory is no answer", rhi_stage_twin_state(&s_dev, HEAVY, OWN), RHI_TWIN_HELD);
    s_refusal = VK_ERROR_UNKNOWN;
    rhi_destroy_pipeline(&s_dev, p);
    IS("without that pipeline it is", rhi_stage_twin_state(&s_dev, HEAVY, OWN), RHI_TWIN_DRAWN);
    show(table(0, 0, 0));
}

/** @brief What a stage lacks counts under the table asked for, not only under the one shown, and neither another stage's nor another filter's want counts for it. */
static void case_answered_apart(void)
{
    enum { OWN = 0x93, NEXT = 0x94 };
    put(s_scene, OWN); put(LIGHT, OWN); put(HEAVY, OWN);
    show(table(OWN, 0, 0));
    rhi_pipe_variant view = table(OWN, 0, 0);
    view.affine = true;
    (void)rhi_rebuild_request(&s_dev, view, false);
    IS("what is shown has its objects, what is asked for has none", rhi_stage_twin_state(&s_dev, HEAVY, OWN), RHI_TWIN_HELD);
    (void)work(0);
    (void)poll(NULL);
    IS("until they are there", rhi_stage_twin_state(&s_dev, HEAVY, OWN), RHI_TWIN_DRAWN);
    show(table(OWN, 0, 0));
    s_refuse = OWN; s_refusals = 1;
    rhi_pipeline *p = material(LIGHT, RHI_BLEND_ADD);
    IS("another stage lacks one", rhi_stage_twin_state(&s_dev, LIGHT, OWN), RHI_TWIN_HELD);
    IS("this one does not", rhi_stage_twin_state(&s_dev, HEAVY, OWN), RHI_TWIN_DRAWN);
    show(table(OWN, 0, 0));
    rhi_destroy_pipeline(&s_dev, p);
    put(s_scene, NEXT); put(LIGHT, NEXT); put(HEAVY, NEXT);
    (void)rhi_rebuild_request(&s_dev, table(OWN, NEXT, 0), false);
    IS("another filter is out", rhi_stage_twin_state(&s_dev, HEAVY, NEXT), RHI_TWIN_HELD);
    IS("this one is not", rhi_stage_twin_state(&s_dev, HEAVY, OWN), RHI_TWIN_DRAWN);
    show(table(0, 0, 0));
}

/** @brief Once a table is shown, a material gets its filter while a pipeline of the engine that was made later is still out. */
static void case_no_wait(rhi_pipeline *light)
{
    const rhi_pipeline_desc d = { .vert_spv = "psx_scene.vert.spv", .frag_spv = "psx_scene.frag.spv", .filter_twin = true, .blend = RHI_BLEND_ALPHA };
    put(s_scene, 0x92); put(HEAVY, 0x92);
    (void)rhi_stage_twin_await(&s_dev, LIGHT, 0x92);
    show(table(0x92, 0, 0));
    s_refuse = 0x92; s_refusals = 1;
    rhi_pipeline *p = rhi_create_pipeline(&s_dev, &d);
    put(LIGHT, 0x92);
    (void)rhi_rebuild_request(&s_dev, table(0x92, 0, 0), false);
    IS("the material's is made", work(LIGHT), 1);
    (void)poll(NULL);
    IS("and drawn", draws(light, 1), 0x92);
    IS("with the engine's out", rhi_rebuild_pending(&s_dev) && draws(p, 1) != 0x92, 1);
    (void)work(0);
    (void)poll(NULL);
    IS("which follows", draws(p, 1), 0x92);
    show(table(0, 0, 0));
    rhi_destroy_pipeline(&s_dev, p);
}

/** @brief The background link of an object leaves its reach: a wide filter that a material still draws keeps the bounds wide. */
static void case_linked(rhi_pipeline *light)
{
    put(s_scene, A); put(LIGHT, A); put(HEAVY, A);
    show(table(A, 0, 0));
    pipe_obj *o = &light->obj[light->at[1]];
    o->c.link = PIPE_LINK_FAST;
    struct lto_ready *r = calloc(1, sizeof *r);
    *r = (struct lto_ready){ .serial = light->reg_serial, .c = o->c };
    r->c.link = PIPE_LINK_LTO;
    r->c.pipeline = (VkPipeline)(uintptr_t)handle(A);
    s_dev.lto.ready = r;
    lto_swap_ready(&s_dev);
    put(s_scene, D); put(HEAVY, D);
    (void)rhi_stage_twin_await(&s_dev, LIGHT, D);
    (void)rhi_rebuild_request(&s_dev, table(D, 0, 0), false);
    (void)work(0);
    (void)poll(NULL);
    IS("a linked object read two texels far", rhi_tex_filter_models_wanted(), 2);
    show(table(0, 0, 0));
}

/** @brief Surfaces that get a filter other surfaces have are shown when each engine pipeline has its object, and a refusal takes the filter down, for a pipeline made after it was shown too. */
static void case_surfaces(rhi_pipeline *e)
{
    rhi_rebuild_stats st = { 0 };
    rhi_pipe_variant more = table(0x61, 0, 0);
    show(more);   /* the engine's stage has no module yet: no surface names it */
    more.tex.map = 1;
    put(s_scene, 0x61);
    (void)rhi_rebuild_request(&s_dev, more, false);
    IS("not shown while a pipeline is out", poll(NULL) || rhi_tex_forms_same(rhi_pipe_variant_current().tex, more.tex), 0);
    (void)work(0);
    (void)poll(&st);
    IS("shown with it", rhi_tex_forms_same(rhi_pipe_variant_current().tex, more.tex) && draws(e, 1) == 0x61, 1);
    s_refuse = 0x61; s_refusals = 100;
    const rhi_pipeline_desc d = { .vert_spv = "psx_scene.vert.spv", .frag_spv = "psx_scene.frag.spv", .filter_twin = true, .blend = RHI_BLEND_ALPHA };
    rhi_pipeline *p = rhi_create_pipeline(&s_dev, &d);
    (void)rhi_rebuild_request(&s_dev, more, false);
    (void)work(0);
    (void)poll(&st);
    IS("one made later, refused twice", st.refused_own == 0x61 && st.ended, 1);
    s_refusals = 0;
    show(table(0, 0, 0));
    rhi_destroy_pipeline(&s_dev, p);
}

/** @brief The last material that is waited for goes: the rebuild ends, and the bounds are those of what is drawn. */
static void case_last_retired(void)
{
    put(s_scene, A); put(LIGHT, A); put(HEAVY, A);
    show(table(A, 0, 0));
    put(OTHER, A);
    rhi_pipeline *p = material(OTHER, RHI_BLEND_NONE);
    put(s_scene, B); put(LIGHT, B); put(HEAVY, B); put(OTHER, B);
    (void)rhi_rebuild_request(&s_dev, table(B, 0, 0), false);
    (void)work(s_scene); (void)work(LIGHT); (void)work(HEAVY);
    (void)poll(NULL);
    IS("one is waited for, drawn wide", rhi_rebuild_pending(&s_dev) && rhi_tex_filter_models_wanted() == 2, 1);
    rhi_destroy_pipeline(&s_dev, p);
    (void)poll(NULL);
    IS("over without it", rhi_rebuild_pending(&s_dev), 0);
    IS("narrow again", rhi_tex_filter_models_wanted(), 1);
    (void)work(0);
    show(table(0, 0, 0));
}

/** @brief A pipeline whose object reads farther than the filter shown goes while no rebuild is active: the bounds are narrow from the next poll on. */
static void case_wide_gone(void)
{
    rhi_rebuild_stats st = { 0 };
    put(OTHER, A);
    rhi_pipeline *p = material(OTHER, RHI_BLEND_NONE);
    put(s_scene, A); put(LIGHT, A); put(HEAVY, A);
    show(table(A, 0, 0));
    put(s_scene, D); put(LIGHT, D); put(HEAVY, D);
    (void)rhi_stage_twin_put(&s_dev, OTHER, D, module_words(0x997), WORDS, ~0u);
    s_refusal = VK_ERROR_OUT_OF_DEVICE_MEMORY; s_refuse = 0x997; s_refusals = 2;
    (void)rhi_rebuild_request(&s_dev, table(D, 0, 0), false);
    (void)work(0);
    (void)poll(&st);
    s_refusal = VK_ERROR_UNKNOWN;
    IS("one found no memory and draws the wide filter on", st.no_memory && draws(p, 1) == A && rhi_tex_filter_models_wanted() == 2, 1);
    IS("with no rebuild", rhi_rebuild_pending(&s_dev), 0);
    rhi_destroy_pipeline(&s_dev, p);
    (void)poll(NULL);
    IS("narrow without it", rhi_tex_filter_models_wanted(), 1);
    show(table(0, 0, 0));
}

/** @brief One material finds no memory and the last other one that is waited for goes: the rebuild ends, memory is told of once, and the same filter chosen again is tried anew. */
static void case_memory_retired(rhi_pipeline *light)
{
    enum { OWN = 0x5B };
    rhi_rebuild_stats st = { 0 };
    rhi_pipeline *p = material(OTHER, RHI_BLEND_NONE);
    put(s_scene, OWN); put(LIGHT, OWN); put(HEAVY, OWN); put(OTHER, OWN);
    (void)rhi_rebuild_request(&s_dev, table(OWN, 0, 0), false);
    (void)work(s_scene); (void)work(HEAVY);
    s_refusal = VK_ERROR_OUT_OF_DEVICE_MEMORY; s_layouts_refused = 2;
    (void)work(LIGHT);
    s_refusal = VK_ERROR_UNKNOWN;
    (void)poll(&st);
    IS("told, with one still waited for", st.no_memory && rhi_rebuild_pending(&s_dev), 1);
    rhi_destroy_pipeline(&s_dev, p);
    st = (rhi_rebuild_stats){ 0 };
    IS("its going ends the rebuild", poll(&st) && st.ended && !rhi_rebuild_pending(&s_dev), 1);
    IS("memory is not told of again", st.no_memory, 0);
    (void)work(0);
    show(table(0, 0, 0));
    put(s_scene, OWN); put(LIGHT, OWN); put(HEAVY, OWN);
    show(table(OWN, 0, 0));
    IS("chosen again", draws(light, 1), OWN);
    show(table(0, 0, 0));
}

/** @brief The forms before belong to the one switch: neither a second request of what is shown nor a result that comes later exchanges the objects of a material that waits. */
static void case_was_once(rhi_pipeline *light)
{
    put(s_scene, A); put(LIGHT, A); put(HEAVY, A); put(s_scene, B); put(LIGHT, B); put(HEAVY, B);
    show(table(A, B, 0));
    put(s_scene, B); put(s_scene, C); put(LIGHT, B); put(HEAVY, B); put(HEAVY, C);
    (void)rhi_stage_twin_await(&s_dev, LIGHT, C);
    (void)rhi_rebuild_request(&s_dev, table(B, C, 32), false);
    (void)work(0);
    (void)poll(NULL);
    IS("the form that waits", draws(light, 2), A);
    s_dev.twins_owed = true;   /* as when another material's module comes */
    (void)rhi_rebuild_request(&s_dev, table(B, C, 32), false);
    (void)work(0);
    (void)poll(NULL);
    IS("asked for again, the same", draws(light, 2), A);
    show(table(0, 0, 0));
    put(s_scene, A); put(LIGHT, A); put(HEAVY, A); put(s_scene, B); put(LIGHT, B); put(HEAVY, B);
    show(table(A, B, 0));
    put(s_scene, C); put(s_scene, D); put(HEAVY, C); put(HEAVY, D); put(LIGHT, C);
    (void)rhi_stage_twin_await(&s_dev, LIGHT, D);
    (void)rhi_rebuild_request(&s_dev, table(C, D, 32), false);
    (void)work(s_scene);
    (void)poll(NULL);
    IS("both wait", draws(light, 1) == B && draws(light, 2) == A, 1);
    (void)work(0);
    (void)poll(NULL);
    IS("one has come, the other is as it was", draws(light, 1) == C && draws(light, 2) == A, 1);
    show(table(0, 0, 0));
}

/** @brief Finish a request's work and return whether the log says that the forms were given out anew and nothing was compiled. */
static bool given_anew(void)
{
    char text[4096];
    FILE *const log = tmpfile();
    if (!log) return false;
    fflush(stderr);
    const int was = dup(2);
    dup2(fileno(log), 2);
    (void)work(0);
    (void)poll(NULL);
    fflush(stderr);
    dup2(was, 2);
    close(was);
    rewind(log);
    text[fread(text, 1, sizeof text - 1, log)] = '\0';
    fclose(log);
    return strstr(text, "given out anew, nothing compiled") != NULL;
}

/** @brief Two forms with one new filter keep the objects of the two before them apart while a material waits, also when the surfaces change with a pipeline of the engine out; put together, they need no compile. */
static void case_apart(rhi_pipeline *e, rhi_pipeline *light)
{
    put(s_scene, A); put(LIGHT, A); put(HEAVY, A); put(s_scene, B); put(LIGHT, B); put(HEAVY, B);
    show(table(A, B, 0));
    put(s_scene, C); put(HEAVY, C);
    (void)rhi_stage_twin_await(&s_dev, LIGHT, C);
    (void)rhi_rebuild_request(&s_dev, table(C, C, 0), false);
    (void)work(0);
    (void)poll(NULL);
    IS("the engine draws the new one in both", draws(e, 1) == C && draws(e, 2) == C, 1);
    IS("the material that waits each its own", draws(light, 1) == A && draws(light, 2) == B, 1);
    /* The surfaces change alone, with an engine pipeline that has to be tried again. */
    const rhi_pipeline_desc d = { .vert_spv = "psx_scene.vert.spv", .frag_spv = "psx_scene.frag.spv", .filter_twin = true, .blend = RHI_BLEND_ALPHA };
    s_refuse = C; s_refusals = 1;
    rhi_pipeline *p = rhi_create_pipeline(&s_dev, &d);
    IS("a new one of the engine's, refused at first", draws(p, 1) != C, 1);
    rhi_pipe_variant other = table(C, C, 0);
    other.tex.map = 1;
    (void)rhi_rebuild_request(&s_dev, other, false);
    (void)poll(NULL);
    IS("not shown ahead of it", rhi_tex_forms_same(rhi_pipe_variant_current().tex, other.tex), 0);
    IS("which is a compile", given_anew(), 0);
    IS("shown with it", rhi_tex_forms_same(rhi_pipe_variant_current().tex, other.tex) && draws(p, 1) == C, 1);
    IS("the material as before", draws(light, 1) == A && draws(light, 2) == B, 1);
    put(LIGHT, C);
    show(other);
    IS("then the new one in both", draws(light, 1) == C && draws(light, 2) == C, 1);
    const uint32_t before = s_creates;
    (void)rhi_rebuild_request(&s_dev, table(C, 0, 0), false);
    IS("told as no change of filter", given_anew(), 1);
    IS("together without a compile", s_creates == before && draws(light, 1) == C && draws(e, 1) == C, 1);
    put(s_scene, D); put(LIGHT, D); put(HEAVY, D);
    show(table(C, D, 0));
    const uint32_t both = s_creates;
    (void)rhi_rebuild_request(&s_dev, table(D, 0, 0), false);
    IS("another filter is one, without a compile too", given_anew() || s_creates != both || draws(e, 1) != D, 0);
    show(table(0, 0, 0));
    rhi_destroy_pipeline(&s_dev, p);
}

/** @brief Count a run of a host task. */
static void task_count(void *tag) { ++*(int *)tag; }

/** @brief The stop of a rebuild drops its own jobs alone: a host task in the same queue still runs. */
static void case_halt_task(void)
{
    int ran = 0;
    put(s_scene, 0x37); put(LIGHT, 0x37); put(HEAVY, 0x37);
    (void)rhi_rebuild_request(&s_dev, table(0x37, 0, 0), false);
    (void)rhi_compile_pool_submit_task(&s_dev, task_count, &ran);
    (void)rhi_rebuild_halt(&s_dev);
    IS("one item is left", s_dev.cpool->queued, 1);
    (void)work(0);
    IS("the task ran", ran, 1);
    show(table(0, 0, 0));
}

/** @brief An object that a frame may still read outlives the switch, until the frames in flight are over. */
static void case_in_flight(rhi_pipeline *e)
{
    put(s_scene, A); put(LIGHT, A); put(HEAVY, A);
    show(table(A, 0, 0));
    const VkPipeline drawn = e->obj[e->at[1]].c.pipeline;
    put(s_scene, B); put(LIGHT, B); put(HEAVY, B);
    show(table(B, 0, 0));
    IS("another is drawn", draws(e, 1), B);
    retired_reclaim(&s_dev, false);
    IS("the one before is there", s_word[(uintptr_t)drawn], A);
    s_frame_serial += RHI_FRAMES_IN_FLIGHT;
    retired_reclaim(&s_dev, false);
    IS("and goes with the last frame", s_word[(uintptr_t)drawn], 0xDEAD);
    show(table(0, 0, 0));
}

/** @brief A lost device says nothing of a filter, at a pipeline or at its layout. */
static void case_lost(void)
{
    rhi_rebuild_stats st = { 0 };
    for (int layout = 0; layout < 2; layout++) {
        const uint64_t own = 0x71u + (uint64_t)layout;
        put(s_scene, own); put(LIGHT, own); put(HEAVY, own);
        s_refusal = VK_ERROR_DEVICE_LOST;
        s_refuse = (uint32_t)own;
        s_refusals = layout ? 0 : 100;
        s_layouts_refused = layout ? 100 : 0;
        (void)rhi_rebuild_request(&s_dev, table(own, 0, 0), false);
        (void)work(0);
        (void)poll(&st);
        IS("the loss is signalled", s_device_lost, 1);
        IS("and no filter refused", st.refused_own || st.pairs_refused || st.no_memory || rhi_stage_twin_state(&s_dev, LIGHT, own) == RHI_TWIN_REFUSED, 0);
        s_refusals = s_layouts_refused = 0;
        s_device_lost = false;
        (void)rhi_rebuild_halt(&s_dev);
        show(table(0, 0, 0));
    }
    s_refusal = VK_ERROR_UNKNOWN;
}

/* ---- an image without a set ---- */

static VkResult s_set_refusal;      /* what an allocation of a descriptor set answers */
static VkDescriptorSet s_bound;     /* the set 0 recorded last */
static uint32_t s_draws;

/** @brief Allocate a set, or refuse it. */
static VKAPI_ATTR VkResult VKAPI_CALL set_alloc(VkDevice d, const VkDescriptorSetAllocateInfo *ai, VkDescriptorSet *out)
{
    (void)d; (void)ai;
    *out = s_set_refusal ? VK_NULL_HANDLE : (VkDescriptorSet)(uintptr_t)handle(0);
    return s_set_refusal;
}
/** @brief Write nothing. */
static VKAPI_ATTR void VKAPI_CALL set_write(VkDevice d, uint32_t n, const VkWriteDescriptorSet *w, uint32_t cn, const VkCopyDescriptorSet *c) { (void)d; (void)n; (void)w; (void)cn; (void)c; }
/** @brief Remember the set bound at 0. */
static VKAPI_ATTR void VKAPI_CALL set_bind(VkCommandBuffer cb, VkPipelineBindPoint at, VkPipelineLayout l, uint32_t first, uint32_t n, const VkDescriptorSet *set, uint32_t dn, const uint32_t *off)
{
    (void)cb; (void)at; (void)l; (void)n; (void)dn; (void)off;
    if (first == 0) s_bound = set[0];
}
/** @brief Count a draw. */
static VKAPI_ATTR void VKAPI_CALL draw(VkCommandBuffer cb, uint32_t n, uint32_t i, uint32_t v, uint32_t f) { (void)cb; (void)n; (void)i; (void)v; (void)f; s_draws++; }

/** @brief Draw once each way.
 * @return How many draws were recorded. */
static uint32_t drawn(void)
{
    s_draws = 0;
    rhi_draw(&s_dev, 3, 0);
    rhi_draw_instanced(&s_dev, 3, 2, 0, 0);
    return s_draws;
}

/** @brief Nothing is drawn with an image whose set could not be made, neither without one nor with the image bound before. */
static void case_no_set(void)
{
    vkAllocateDescriptorSets = set_alloc;
    vkUpdateDescriptorSets = set_write;
    vkCmdBindDescriptorSets = set_bind;
    vkCmdDraw = draw;
    rhi_buffer store = { 0 };
    uint8_t gen[RHI_FILTER_BLOCKS + 1] = { 0 }, bound[RHI_FILTER_BLOCKS + 1] = { 0 };
    rhi_ubo numbers = { .dev = &s_dev, .buf = &store, .blocks = RHI_FILTER_BLOCKS + 1, .gen = gen, .bound = bound };
    rhi_texture first = { .set = (VkDescriptorSet)(uintptr_t)handle(0) }, second = { .set = (VkDescriptorSet)(uintptr_t)handle(0) };
    s_dev.filter_numbers = &numbers;
    s_dev.desc_pool_n = 1;
    s_dev.frame_active = true;
    s_set_refusal = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    rhi_bind_vram(&s_dev, &first);
    IS("draws without a set", drawn(), 0);
    s_set_refusal = VK_SUCCESS;
    rhi_bind_vram(&s_dev, &first);
    IS("draws once it is made", drawn(), 2);
    const VkDescriptorSet was = s_bound;
    s_set_refusal = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    rhi_bind_vram(&s_dev, &second);
    IS("draws with the set of the image before", drawn(), 0);
    s_dev.cur_postfx = true;
    rhi_bind_vram(&s_dev, &second);
    IS("draws of a pass over the picture, whose set the image came with", drawn(), 2);
    s_dev.cur_postfx = false;
    IS("draws after it", drawn(), 0);
    rhi_bind_vram(&s_dev, &first);
    IS("draws with the image that has one", drawn(), 2);
    IS("with its set", s_bound == was, 1);
    s_dev.frame_active = false;
    s_dev.desc_pool_n = 0;
    s_dev.filter_numbers = NULL;
    s_dev.set0_tex = NULL;
}

/** @brief Run every case.
 * @return 0 when all hold. */
int main(void)
{
    driver_begin();
    s_scene = rhi_stage_of_spv("psx_scene.frag.spv");
    rhi_pipeline *e = engine(), *light = material(LIGHT, RHI_BLEND_NONE);
    rhi_pipeline *heavy[2] = { material(HEAVY, RHI_BLEND_NONE), material(HEAVY, RHI_BLEND_ALPHA) };
    if (!e || !light || !heavy[0] || !heavy[1]) { printf("rhi_rebuild_test: no pipelines: FAIL\n"); return 1; }
    case_groups(e, light, heavy);
    case_was(e, light);
    case_new();
    case_refused(e, light, heavy);
    case_late_refused(e, light);
    case_halt(e, light);
    case_memory(light);
    case_memory_untold(light);
    case_answered();
    case_answered_apart();
    case_no_wait(light);
    case_linked(light);
    case_surfaces(e);
    case_last_retired();
    case_wide_gone();
    case_memory_retired(light);
    case_was_once(light);
    case_apart(e, light);
    case_halt_task();
    case_in_flight(e);
    case_lost();
    case_no_set();
    printf("rhi_rebuild_test: %d checks, %d failed: %s\n", s_checked, s_failed, s_failed ? "FAIL" : "PASS");
    return s_failed != 0;
}
