/* mod_filter_mark.h - the mark against a texture filter that stops the
 * graphics card, and with it the game, at every start.
 *
 * Before the renderer makes anything of a filter for the first time in a run,
 * the filter's hash is written to a file of the state directory. After a
 * number of presents and of ticks, when the filter is drawn no more, and at an
 * orderly end of the game, it goes again. A start that finds one takes it for
 * the reason why the last run did not end in order: the filter is held. A table
 * with a held filter draws nearest, and the choice is kept, until the player
 * presses the row that says so, which lets the filters of that mod draw for the
 * run. The hash stays in the file until they have been drawn for as long, so a
 * filter that stops the game again is held again. A filter that changes has another
 * hash. No choice, whoever makes it, lets a held filter go.
 *
 * A game that still runs has stopped nothing. Each game keeps a lock beside
 * its file as long as it lives, and games that run at once have a file each:
 * the first the path given, the next ones the path with .2 to .4 behind it.
 *
 * The renderer's side is openpete_texture_filter_drawing, _presented and
 * _device_lost (openpete_texture_filter.h). A run whose renderer calls none of
 * them, such as a headless one, sets no mark. A game that is killed or that
 * crashes for another reason before the line goes leaves the mark too. */
#ifndef OPENPETE_MOD_FILTER_MARK_H
#define OPENPETE_MOD_FILTER_MARK_H

#include "openpete_texture_filter.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Presents after which a filter counts as drawn: more than wait between the
 * engine and the screen, so that the card has finished some of them. */
#define OPENPETE_MOD_FILTER_MARK_PRESENTS 120
/* Ticks of the game that have to pass with it as well, two seconds: at 480
 * presents a second the presents alone are a quarter of one. */
#define OPENPETE_MOD_FILTER_MARK_TICKS 60

/** @brief Read the files of the runs before, and take one as this run's; before the first table is made.
 *
 * @param path The file, or NULL for a run that cannot have one, which sets no mark. */
void openpete_mod_filter_mark_boot(const char* path);

/** @brief Report whether a table draws with a held filter that the player has not let draw; any thread, and never waits for the disk.
 *
 * @param t The table.
 * @return 1 or 0. */
int openpete_mod_filter_mark_holds(const openpete_texture_filter_table_t* t);

/** @brief Take in what was presented, and take the filters out of the file that have enough presents and ticks or are drawn no more; the sim thread, at each tick boundary and in each pass of the host loop while the game is paused.
 *
 * Six atomic loads at most when there is nothing to do. While another thread
 * writes the file it is left to the next boundary. */
void openpete_mod_filter_mark_tick(void);

/** @brief Count a tick of the game, ahead of the tick boundary's openpete_mod_filter_mark_tick; the sim thread.
 *
 * While the game is paused none pass, and a line stays however much is presented. */
void openpete_mod_filter_mark_ticked(void);

/** @brief Set the mark of a filter and a material that is drawn with it, ahead of the first pipeline of the two; any thread, and it may wait for the disk.
 *
 * The line goes after OPENPETE_MOD_FILTER_MARK_PRESENTS presents and
 * OPENPETE_MOD_FILTER_MARK_TICKS ticks, whichever takes longer, from
 * openpete_mod_filter_mark_pair_shown on, and when no table has the filter any
 * more. A game that crashes for another reason before that blames
 * the two once, a pair that the driver refused too, and the player can let
 * them draw. A pipeline of the pair first answered after the line went is not
 * named. A material that goes ahead of the answers begins the count too
 * (mod_twin_release). A filter that is taken off the ground alone before the
 * driver has answered the ground's pipeline keeps the pair's line until no
 * table has the filter, or the game ends in order.
 * @param filter The filter's key.
 * @param pair The hash of the module the two make, 64 hex digits.
 * @return 1, or 0 when there is no memory for the mark: the two must then not be drawn together. */
int openpete_mod_filter_mark_pair(const char* filter, const char* pair);

/** @brief Take a filter as new again, because a number of its settings changes how long its loops run; the sim thread, ahead of the first picture with the number, and it may wait for the disk.
 *
 * What it was drawn for before proves nothing for the new number, so its
 * presents and ticks are counted from here on. A filter that has left the
 * tables gets no line, and a material whose next pipelines are not built yet
 * may still be drawn with it: its number has to wait until a table has it again.
 * @param filter The filter's key.
 * @return 1 when it has its line, or was in no table of this run and gets one
 *         with its first; 0 when the number must not be drawn now, which is to
 *         be asked again: it has left the tables, or there is no memory. */
int openpete_mod_filter_mark_again(const char* filter);

/** @brief Tell that the driver has answered every pipeline of a pair that was out, made or refused; never waits for the disk.
 *
 * Its presents and ticks are counted from there, whenever that is: a filter that has long had its own is no longer looked at for them.
 * @param pair Its hash. */
void openpete_mod_filter_mark_pair_shown(const char* pair);

/** @brief Report whether the player let what is held of a mod draw in this run; any thread.
 *
 * @param id The mod.
 * @return 1 or 0. */
int openpete_mod_filter_mark_tried(const char* id);

/** @brief Report whether a pair stopped an earlier run, so that its material is drawn without the filter; any thread.
 *
 * A player who lets a mod's held filters draw lets its pairs draw too.
 * @param pair Its hash.
 * @param id The filter's mod.
 * @return 1 or 0. */
int openpete_mod_filter_mark_pair_holds(const char* pair, const char* id);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_FILTER_MARK_H */
