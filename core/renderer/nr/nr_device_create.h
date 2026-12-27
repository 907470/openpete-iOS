/* core/renderer/nr/nr_device_create.h - what a device is created with, for
 * the launcher's device and a headless run's; defined in native_render.c. */
#ifndef OPENPETE_NR_DEVICE_CREATE_H
#define OPENPETE_NR_DEVICE_CREATE_H

#include "openpete_native_render.h"
#include <stdbool.h>

/** @brief Return the physical device the game-neutral tiers request: --gpu, else OPENPETE_VK_DEVICE, else NULL.
 *
 * Read with openpete_config_device_value, so the launcher's device and a
 * headless run's take the same value; the two spellings share one winner,
 * so the higher tier's spelling answers and the flag beats the variable.
 * @return The value, or NULL for the automatic pick. */
const char *nr_device_gpu_choice(void);

/** @brief Install what a device is created with: the RHI's knobs, the pipeline cache's directory and the create hooks.
 *
 * Runs before each rhi_create and rhi_create_headless.
 * @return The present preference to create the device with (nr_device_knobs_install). */
int nr_device_prepare(void);

/** @brief Report whether this run compiles its pipelines synchronously at first draw.
 *
 * A headless run and a run that captures intermediate presents are
 * synchronous: no compile worker races the captured image, and their
 * pipelines go to the headless class of the pipeline cache.
 * @param headless The run has no window.
 * @param opts The parsed options; reads the intermediate-screenshot count.
 * @return true for a synchronous run. */
bool nr_run_is_synchronous(bool headless, const openpete_options_t *opts);

#endif /* OPENPETE_NR_DEVICE_CREATE_H */
