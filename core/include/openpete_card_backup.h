/* openpete_card_backup.h - copies of a memory card, kept beside it.
 *
 * A savestate restores the kernel's copy of the card's directory, its open
 * files and its queued commands, while the card file keeps what every game
 * saved on it since. The writes that follow a load go by the older
 * directory and can land in a block another game's save holds now. The card
 * and its save records are therefore stored when a state is loaded, and
 * before a write into a block another program changed:
 *
 *   backups/<card file>/<YYYY-MM-DD>-<HHMMSS>-<n>/           at a load
 *   backups/<card file>/shared/<YYYY-MM-DD>-<HHMMSS>-<n>/    another program's changes
 *
 * "backups" lies in the card's folder. Each backup is a folder of its own
 * holding the card file and its save-record file (openpete_modsave_path)
 * under their own names, so neither can be taken for a part of another
 * backup, and putting both back is a plain copy. n counts up per folder
 * and orders the backups; the local time in the name only informs, and may
 * run backwards.
 *
 * openpete_memcard.h's module decides when a backup is due and calls this
 * one under the card's lock. Nothing here reads or writes guest state.
 */
#ifndef OPENPETE_CARD_BACKUP_H
#define OPENPETE_CARD_BACKUP_H

#include "openpete_atomic_file.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The bytes of a card. */
#define OPENPETE_CARD_BYTES 131072

/* A slot's save being written, and the card from before it. All zero for
 * none. The slot's owner holds it; only this module writes it. */
typedef struct {
    int      running;
    int      failed;           /* a failed backup is logged and none succeeded since */
    op_file_read_t records_state;   /* the save records from before the save */
    size_t   records_len;
    char*    records;
    uint8_t  card[OPENPETE_CARD_BYTES];
} openpete_card_save_t;

/** @brief Note that a save starts writing a slot's card, remembering the card and its save records from before it.
 *
 * Does nothing while a save is running.
 * @param save The slot's save.
 * @param path The card's file.
 * @param card The OPENPETE_CARD_BYTES the file holds before the save's first write. */
void openpete_card_backup_save_begin(openpete_card_save_t* save, const char* path, const uint8_t* card);

/** @brief Note that the slot's running save is complete, dropping the remembered card.
 * @param save The slot's save. */
void openpete_card_backup_save_end(openpete_card_save_t* save);

/** @brief Store the card from before the running save, when there is one, and then the card as it is.
 *
 * Called under the card's lock: it deletes what another program's unfinished
 * store leaves. An image that one of the newer half of the kept backups holds, save
 * records included, is not stored again. A folder keeps its newest 64
 * backups and the first of each of the 14 latest days that have one, the
 * shared folder its newest 8; the rest is deleted after a store. An
 * operation stores at most two images, so none it stored or found is
 * deleted by it. Only files of the names a store writes are deleted, and none
 * in a folder without a card that holds another file. Save records that cannot be read or written are logged and
 * left out. A failure is logged once until a store succeeds.
 * @param save The slot's save.
 * @param slot Card slot, 0 or 1, for the log.
 * @param path The card's file.
 * @param card The card's bytes, or NULL to store the remembered card alone.
 * @param shared Nonzero for a backup made on account of another program's changes.
 * @return 0 when every image is kept, else -1. */
int openpete_card_backup_store(openpete_card_save_t* save, int slot, const char* path, const uint8_t* card,
                               int shared);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_CARD_BACKUP_H */
