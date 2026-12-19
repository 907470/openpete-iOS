/* openpete_fatal.h - tell the player why the program is about to exit. */
#ifndef OPENPETE_FATAL_H
#define OPENPETE_FATAL_H

#include "openpete_error_ids.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Allow or forbid the message box openpete_fatal_message shows.
 *
 * The game's main sets it from the options (on unless --headless), so an
 * unattended run never blocks on a modal box. Off until called.
 * @param on Nonzero allows the box. */
void openpete_fatal_set_interactive(int on);

/** @brief Report whether OPENPETE_MSGBOX_SKIP suppresses every modal message box.
 *
 * Set, non-empty and not starting with '0', the variable keeps a harness
 * launch from blocking on a dialog; the launcher's Vulkan-failure box and
 * openpete_fatal_message read it here. Read through op_envrow_get per call.
 * @return 1 when message boxes are suppressed, else 0. */
int openpete_msgbox_skip(void);

/** @brief Report whether openpete_fatal_message shows its box on a platform that has one.
 *
 * True when openpete_fatal_set_interactive allowed the box and
 * openpete_msgbox_skip does not suppress it.
 * @return 1 when the box is shown, else 0. */
int openpete_fatal_box_wanted(void);

/** @brief Report a fatal condition: one line on stderr (and so in the log file), and on Windows, when interactive, a message box.
 *
 * The Windows distribution build has no console, so without the box the
 * window closes or never opens with no explanation. The box shows when
 * openpete_fatal_box_wanted. An interactive run
 * whose box OPENPETE_MSGBOX_SKIP suppresses logs that it skipped it; the
 * stderr line is written in every case. The stderr line ends
 * with the error's reference (openpete_error_ref: its id and the URL of its
 * troubleshooting row). The box text is the message, the error's id with
 * that URL, and the log file's path when the file sink is active. Other
 * platforms print only; their launchers keep a terminal or journal.
 * @param err The error's id.
 * @param title Box title and stderr line prefix.
 * @param msg The message, one or more sentences. */
void openpete_fatal_message(openpete_error_t err, const char* title, const char* msg);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_FATAL_H */
