/* tests/unit/rhi_fake_driver.h - rhi_vulkan.c with a graphics driver that is a
 * table of functions, for tests of what is drawn when, and with which object.
 *
 * No device and no worker: the driver remembers which fragment module each
 * pipeline was made of, and the compile pool has a worker that is the test,
 * which runs the queued jobs it chooses in the order it chooses. So each step
 * between two presents is a call, and a job that is late is one that was not
 * run yet. Include it in one file of a test. */
#ifndef RHI_FAKE_DRIVER_H
#define RHI_FAKE_DRIVER_H

#include "../../core/rhi/rhi_vulkan.c"

static int s_failed, s_checked;

/** @brief Count one comparison and print it when it differs.
 * @param line The line of the case.
 * @param what What is compared.
 * @param got What was found.
 * @param want What it has to be. */
static void is(int line, const char *what, uint64_t got, uint64_t want)
{
    s_checked++;
    if (got == want) return;
    s_failed++;
    printf("FAIL: line %d, %s: %#llx, not %#llx\n", line, what, (unsigned long long)got, (unsigned long long)want);
}
#define IS(what, got, want) is(__LINE__, what, (uint64_t)(got), (uint64_t)(want))

/* ---- the driver ---- */

/* A module's third word names it: PLAIN for a material's own, else the filter
 * it was put together with. The engine's modules have a large one. */
enum { PLAIN = 0x100, WORDS = 8, HANDLES = 4096 };
static uint32_t s_word[HANDLES], s_next = 1, s_creates;
static uint32_t s_refuse, s_refusals;   /* the module whose pipelines are refused, and how many more */
static VkResult s_refusal = VK_ERROR_UNKNOWN;
static uint32_t s_layouts_refused;   /* how many layouts more are refused, as s_refusal says */
static uint32_t s_modules_refused;   /* and how many modules */

/** @brief Return a new handle that stands for a module's name. */
static uint64_t handle(uint32_t word)
{
    if (s_next == HANDLES) { printf("FAIL: too many handles\n"); exit(1); }
    s_word[s_next] = word;
    return s_next++;
}

/** @brief Make a module: remember its third word. */
static VKAPI_ATTR VkResult VKAPI_CALL shader_create(VkDevice d, const VkShaderModuleCreateInfo *ci, const VkAllocationCallbacks *a, VkShaderModule *m)
{
    (void)d; (void)a;
    if (s_modules_refused) { s_modules_refused--; return s_refusal; }
    *m = (VkShaderModule)(uintptr_t)handle(ci->pCode[2]);
    return VK_SUCCESS;
}
/** @brief Forget nothing. */
static VKAPI_ATTR void VKAPI_CALL shader_destroy(VkDevice d, VkShaderModule m, const VkAllocationCallbacks *a) { (void)d; (void)m; (void)a; }
/** @brief Make a layout. */
static VKAPI_ATTR VkResult VKAPI_CALL layout_create(VkDevice d, const VkPipelineLayoutCreateInfo *ci, const VkAllocationCallbacks *a, VkPipelineLayout *l)
{
    (void)d; (void)ci; (void)a;
    if (s_layouts_refused) { s_layouts_refused--; return s_refusal; }
    *l = (VkPipelineLayout)(uintptr_t)handle(0);
    return VK_SUCCESS;
}
/** @brief Forget nothing. */
static VKAPI_ATTR void VKAPI_CALL layout_destroy(VkDevice d, VkPipelineLayout l, const VkAllocationCallbacks *a) { (void)d; (void)l; (void)a; }
/** @brief Make a pipeline of its fragment stage, or refuse it. */
static VKAPI_ATTR VkResult VKAPI_CALL pipes_create(VkDevice d, VkPipelineCache c, uint32_t n, const VkGraphicsPipelineCreateInfo *ci, const VkAllocationCallbacks *a, VkPipeline *p)
{
    (void)d; (void)c; (void)n; (void)a;
    const uint32_t word = s_word[(uintptr_t)ci->pStages[ci->stageCount - 1].module];
    s_creates++;
    *p = VK_NULL_HANDLE;
    if (word == s_refuse && s_refusals) { s_refusals--; return s_refusal; }
    *p = (VkPipeline)(uintptr_t)handle(word);
    return VK_SUCCESS;
}
/** @brief Say that a frame's work is over, to the report of a lost device. */
static VKAPI_ATTR VkResult VKAPI_CALL fence_status(VkDevice d, VkFence f) { (void)d; (void)f; return VK_SUCCESS; }
/** @brief Mark a pipeline as gone, so that one drawn with is found out. */
static VKAPI_ATTR void VKAPI_CALL pipe_destroy(VkDevice d, VkPipeline p, const VkAllocationCallbacks *a) { (void)d; (void)a; s_word[(uintptr_t)p] = 0xDEAD; }

/* ---- the device, its pool and the worker ---- */

static rhi_device s_dev;

/** @brief Give the device a pool with one worker, which is the test. */
static void pool_begin(void)
{
    struct compile_pool *pl = calloc(1, sizeof *pl);
    pl->mx = SDL_CreateMutex();
    pl->work = SDL_CreateCondition();
    pl->lo_work = SDL_CreateCondition();
    pl->done = SDL_CreateCondition();
    pl->n = 1;
    s_dev.cpool = pl;
}

/** @brief Take the first queued job that draws a stage, as a worker does.
 * @param stage The stage's id, 0 for any.
 * @return The item, or NULL. */
static pool_item *job_take(uint64_t stage)
{
    struct compile_pool *pl = s_dev.cpool;
    pool_item *prev = NULL, *it = pl->q_head;
    while (it && stage && it->job->desc.frag_stage != stage) { prev = it; it = it->next; }
    if (!it) return NULL;
    if (prev) prev->next = it->next; else pl->q_head = it->next;
    if (pl->q_tail == it) pl->q_tail = prev;
    pl->queued--;
    pl->running++;
    return it;
}

/** @brief Finish a job that was taken; one that was never queued is a failure. */
static void job_end(pool_item *it)
{
    IS("there is a job to end", it != NULL, 1);
    if (!it) return;
    pool_run_item(&s_dev, it);
    s_dev.cpool->running--;
    pool_finish_locked(s_dev.cpool, it);
}

/** @brief Run every queued job that draws a stage.
 * @param stage The stage's id, 0 for all, those too that a result brings.
 * @return How many. */
static int work(uint64_t stage)
{
    int n = 0;
    for (pool_item *it; (it = job_take(stage)) != NULL; n++) {
        job_end(it);
        rhi_compile_pool_drain(&s_dev);
    }
    return n;
}

/* ---- pipelines, filters and tables ---- */

static uint32_t s_words[WORDS] = { 0x07230203u, 0x10000u, 0u, 8u, 0u, 0x0001002Bu, 0u, 0u };

/** @brief Return a module's words by its name. */
static const uint32_t *module_words(uint32_t name)
{
    s_words[2] = name;
    return s_words;
}

/** @brief Register a pipeline of a material.
 * @param stage The material's id.
 * @param blend Its blend mode, so that two of one material differ. */
static rhi_pipeline *material(uint64_t stage, rhi_blend_mode blend)
{
    const rhi_pipeline_desc d = { .vert_spv = "psx_scene.vert.spv", .material_pipeline = true, .filter_twin = true, .frag_stage = stage, .blend = blend };
    return rhi_create_pipeline_spv(&s_dev, &d, NULL, 0, module_words(PLAIN), WORDS);
}

/** @brief Register the engine's pipeline. */
static rhi_pipeline *engine(void)
{
    const rhi_pipeline_desc d = { .vert_spv = "psx_scene.vert.spv", .frag_spv = "psx_scene.frag.spv", .filter_twin = true };
    return rhi_create_pipeline(&s_dev, &d);
}

/** @brief Return the name of the module a pipeline draws a form with, 0 without a pipeline. */
static uint32_t draws(const rhi_pipeline *p, int form) { return !p ? 0u : s_word[(uintptr_t)p->obj[p->at[form]].c.pipeline]; }

/** @brief Poll, as a present does.
 * @param st Receives the counts of a change.
 * @return rhi_rebuild_poll's. */
static int poll(rhi_rebuild_stats *st)
{
    s_frame_serial++;
    return rhi_rebuild_poll(&s_dev, st);
}

/** @brief Put the driver and the pool in place, ahead of the first pipeline. */
static void driver_begin(void)
{
    vkCreateShaderModule = shader_create;
    vkDestroyShaderModule = shader_destroy;
    vkCreatePipelineLayout = layout_create;
    vkDestroyPipelineLayout = layout_destroy;
    vkCreateGraphicsPipelines = pipes_create;
    vkDestroyPipeline = pipe_destroy;
    vkGetFenceStatus = fence_status;
    s_dev.max_desc_sets = 8;
    pool_begin();
}

#endif
