/* core/renderer/nr/nr_launcher.h - the launcher's window and device, as
 * the renderer's bring-up takes them over.
 *
 * What the launcher itself calls stands in openpete_native_render.h. All of
 * it runs on the thread that brings the renderer up. */
#ifndef OPENPETE_NR_LAUNCHER_H
#define OPENPETE_NR_LAUNCHER_H

#include "openpete_native_render.h"
#include "rhi.h"
#include <SDL3/SDL.h>

/** @brief Return the launcher's device.
 *
 * @return The device, or NULL before openpete_native_launcher_open and once bring-up adopted it. */
rhi_device *nr_launcher_device(void);

/** @brief Destroy imgui's backend objects, then the device, then its window.
 *
 * What was drawn with the device is released already. Ends the launcher's
 * host and a failed bring-up; the renderer's shutdown destroys its own
 * objects between imgui's and the device.
 * @param dev The device.
 * @param win The window, or NULL for a headless run. */
void nr_launcher_host_destroy(rhi_device *dev, SDL_Window *win);

/** @brief Apply the --fullscreen launch state and the --background placement to the game's window once bring-up has compiled its pipelines.
 *
 * Runs after the pipeline precompile, so the compile stage's progress
 * screen draws in the launcher's window. --fullscreen 1 enters
 * borderless-desktop fullscreen, the state openpete_native_toggle_fullscreen
 * switches into: a black frame is shown at the windowed size first
 * (nr_present_black_shown), so the image the compositor holds through the
 * swapchain rebuild is black, then the swapchain is rebuilt at the
 * fullscreen size with a black frame presented at once
 * (nr_present_at_window_size), so the window never shows the launcher image
 * pinned at its old size; the renderer's window size is set to
 * the window's pixel size for the first scene. A window minimized by then
 * takes the switch when its owner restores it (nr_set_fullscreen). --background wins over
 * --fullscreen and keeps the window windowed and behind the others. Ends with
 * a black present when the last launcher present drew anything
 * (nr_present_black_last). Logs the window state for a harness. A headless
 * run has no window and applies nothing.
 * @param win The window, or NULL.
 * @param dev The device presenting to it.
 * @param opts The session options. */
void nr_apply_game_window_placement(SDL_Window *win, rhi_device *dev,
                                    const openpete_options_t *opts);

/** @brief Take the launcher's window and device for the game, creating them first when no launcher did.
 *
 * The device is the one the launcher created and drew on (one device per
 * run); a run that reached bring-up without a launcher device creates it
 * here through the same openpete_native_launcher_open. The game's title,
 * size, icon, fullscreen and background state then apply to the live
 * window, a game or disc scope's present mode applies through the live
 * swapchain path, and the dev overlay attaches to the imgui context the
 * launcher created. A run whose launcher could not create a device
 * (opts->native_unavailable) brings nothing up.
 * @param opts The session options, from the full resolution.
 * @param w The game window's width.
 * @param h The game window's height.
 * @param out_win Receives the window.
 * @param out_dev Receives the device.
 * @return 0 on success, 1 when no device is available. */
int nr_adopt_launcher(const openpete_options_t *opts, int w, int h,
                      SDL_Window **out_win, rhi_device **out_dev);

#endif /* OPENPETE_NR_LAUNCHER_H */
