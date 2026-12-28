/* mod_filter_mark.h - the mark against a texture filter that stops the
 * graphics card, and with it the game, at every start.
 *
 * Before the renderer makes anything of a filter for the first time in a run,
 * the filter's hash is written to a file of the state directory. After a
 * number of presents, when the filter is drawn no more, and at an orderly end
 * of the game, it goes again. A start that finds one takes it for the reason
 * why the last run did not end in order: the filter is held. A table with a
 * held filter draws nearest, and the choice is kept, until the player presses
 * the row that says so, which lets the filters of that mod draw for the run.
 * The hash stays in the file until they have drawn their presents, so a filter
 * that stops the game again is held again. A filter that changes has another
 * hash. No choice, whoever makes it, lets a held filter go.
 *
 * A game that still runs has stopped nothing. Each game keeps a lock beside
 * its file as long as it lives, and games that run at once have a file each:
 * the first the path given, the next ones the path with .2 to .4 behind it.
 *
 * The renderer's side is openpete_texture_filter_drawing, _presented and
 * _device_lost (openpete_texture_filter.h). A run whose renderer calls none of
 * them, such as a headless one, sets no mark. A game that is killed or that
 * crashes for another reason within those presents leaves the mark too. */
#ifndef OPENPETE_MOD_FILTER_MARK_H
#define OPENPETE_MOD_FILTER_MARK_H

#include "openpete_texture_filter.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Presents after which a filter counts as drawn: more than wait between the
 * engine and the screen, so that the card has finished some of them. */
#define OPENPETE_MOD_FILTER_MARK_PRESENTS 120

/** @brief Read the files of the runs before, and take one as this run's; before the first table is made.
 *
 * @param path The file, or NULL for a run that cannot have one, which sets no mark. */
void openpete_mod_filter_mark_boot(const char* path);

/** @brief Report whether a table draws with a held filter that the player has not let draw; any thread, and never waits for the disk.
 *
 * @param t The table.
 * @return 1 or 0. */
int openpete_mod_filter_mark_holds(const openpete_texture_filter_table_t* t);

/** @brief Take in what was presented, and take the filters out of the file that have enough presents or are drawn no more; the sim thread, at each tick boundary.
 *
 * Four atomic loads when there is nothing to do. While another thread writes
 * the file it is left to the next boundary. */
void openpete_mod_filter_mark_tick(void);

/** @brief Take this run's filters out of the file at an orderly end, unless the graphics device was lost; the held ones stay.
 *
 * The run sets no mark after it. */
void openpete_mod_filter_mark_close(void);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_FILTER_MARK_H */
