/* state_card.h - whether the card a savestate held is the ordinary card of
 * an install that lay in another folder.
 *
 * A state's card section names each card by the path of its file. An install
 * moved or unpacked into another folder has its cards at other paths, so the
 * same card is not found by name. The live card stands in for it when the
 * state's path and the live slot are both the ordinary card of that slot
 * (<folder>/cards/card<N>.mcr) and the old file is gone or holds the same
 * bytes outside frame 63, which the card check of Spyro 2 and 3 writes.
 *
 * The directory the state's kernel RAM caches refuses nothing: a card changes
 * after a state is made, in a moved install as in one that stays, and the
 * card is copied to its backups folder before the load. Where that directory
 * is not the live card's, or a moved state holds none, the card may be
 * another, which the caller tells the player.
 *
 * Reads host files; reads and writes no guest state.
 */
#ifndef OPENPETE_STATE_CARD_H
#define OPENPETE_STATE_CARD_H

#include "openpete_memcard.h"

#include <stdint.h>

/* The bu device's directory cache of one port in kernel RAM: 15 entries, each
 * the first 32 bytes of the card's directory frame of that block. */
#define STATE_CARD_DIR_ENTRIES 15
#define STATE_CARD_DIR_ENTRY   32
#define STATE_CARD_DIR_BYTES   OPENPETE_PSX_BIOS_CARD_DIR_PORT
#define STATE_CARD_IMAGE_BYTES 131072

typedef enum {
    STATE_CARD_SAME = 0,        /* the ordinary card, its directory the state's */
    STATE_CARD_MAYBE_OTHER,     /* the ordinary card; the state holds another directory or none */
    STATE_CARD_ELSEWHERE,       /* the state's path or the live slot is no ordinary card */
    STATE_CARD_NO_READ,         /* the live file cannot be read */
    STATE_CARD_OLD_NO_READ,     /* the old file is there and cannot be read */
    STATE_CARD_TWO,             /* the old file is there and is another card */
    STATE_CARD_BLANK            /* the old file is there; the live card has no file or holds no save */
} state_card_verdict_t;

/* One port of a state against the live slot of the same number. */
typedef struct {
    const char*       old_path;  /* the card's path in the state */
    int               slot;      /* 0 or 1 */
    int               windows;   /* nonzero: paths compare as on Windows */
    int               ordinary;  /* openpete_memcard_is_ordinary of the slot */
    openpete_card_file_t live;   /* openpete_memcard_card_file of the slot, and its image */
    const uint8_t*    image;
    const uint8_t*    dir;       /* STATE_CARD_DIR_BYTES of the state's kernel RAM */
} state_card_case_t;

/** @brief Report whether two paths name one file by their text.
 *
 * On Windows upper and lower case are equal, as are the two separators.
 * @param a A path.
 * @param b A path.
 * @param windows Nonzero to compare as on Windows.
 * @return 1 when they do, else 0. */
int state_card_path_same(const char* a, const char* b, int windows);

/** @brief Report whether a path ends in cards/card<slot+1>.mcr, the ordinary card of a slot.
 *
 * @param path The path.
 * @param slot Card slot, 0 or 1.
 * @param windows Nonzero to compare as on Windows.
 * @return 1 when it does, else 0. */
int state_card_is_ordinary(const char* path, int slot, int windows);

/** @brief Report whether the directory a state caches is another than a card's.
 *
 * Free entries compare equal whatever they hold.
 * @param dir STATE_CARD_DIR_BYTES of the state's kernel RAM.
 * @param image The card, or NULL for one with no file, which has every block free.
 * @return 1 when it is, 0 when they agree or the state caches none. */
int state_card_dir_differs(const uint8_t* dir, const uint8_t* image);

/** @brief Judge whether a state's card, not found by its path, is the live slot's ordinary card.
 *
 * Reads the file at the state's path when there is one.
 * @param k The port.
 * @return The verdict; STATE_CARD_SAME and STATE_CARD_MAYBE_OTHER admit the state. */
state_card_verdict_t state_card_judge(const state_card_case_t* k);

#endif /* OPENPETE_STATE_CARD_H */
