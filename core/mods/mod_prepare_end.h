/* core/mods/mod_prepare_end.h - a request from outside to end the process while a
 * mod's prepare step runs.
 *
 * SIGINT, SIGTERM and SIGHUP, and on Windows the events of the console and the
 * end of the Windows session, end a process that does not handle them at once. The mark of the run would then stand
 * for a crash of the mod. While the watch is on, the request is taken instead: the
 * step is cancelled, its mark goes, and the process ends: before the session as the request asked, in
 * it by an ordinary quit.
 * A signal another part of the process handles or ignores is left to it.
 * Windows tells a process that has windows of a logoff or a shutdown by messages
 * to them and not by a console event, so the watch has a window of its own.
 * Engine-internal. */
#ifndef OPENPETE_MODS_MOD_PREPARE_END_H
#define OPENPETE_MODS_MOD_PREPARE_END_H

/** @brief Start or stop taking the requests; the one owner of steps calls it around each, on one thread.
 * @param on 1 before the step starts, 0 once its mark is gone. */
void openpete_prep_end_watch(int on);

/** @brief Report whether a request was taken; the watching thread asks a few times in a second while a step runs.
 * @return 1 from the first one on. */
int openpete_prep_end_asked(void);

/** @brief Take over the request that was taken, so that nothing of it is left; the caller ends the game.
 * @return 1 when there was one. */
int openpete_prep_end_take(void);

/** @brief End the process as the request that was taken asked; returns when there was none.
 *
 * For a process that has no session yet. The watch is off. POSIX raises the signal again, so that the parent reads its status. */
void openpete_prep_end_now(void);

#endif /* OPENPETE_MODS_MOD_PREPARE_END_H */
