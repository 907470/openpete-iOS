/* games/common/psyq/cd_spin_poll.h - whether a guest spin on a deferred disc
 * read got its time from the reference's CdSync rows.
 *
 * A recorded CdSync poll passes the VBLANKs up to its own; a spin that asked
 * one of them must not be charged a VBLANK beside it. The poll vouches for its
 * own spin alone: for the read that was deferred when it was answered, and for
 * the dispatches since the last VBLANK or the last asked tick, whichever is
 * later. */
#ifndef OPENPETE_CD_SPIN_POLL_H
#define OPENPETE_CD_SPIN_POLL_H

#include <stdint.h>

typedef struct { uint32_t read, vbl; int answered; } cd_spin_poll_t;

/** @brief Note a poll answered from the reference's rows, after the VBLANKs it passed.
 * @param p The note.
 * @param read The deferred read's number, 0 when none is deferred any more.
 * @param vbl The VBL count now. */
static inline void cd_spin_poll_note(cd_spin_poll_t* p, uint32_t read, uint32_t vbl) {
    *p = (cd_spin_poll_t){ read, vbl, read != 0u };
}

/** @brief Take the note at a spin tick and return whether a poll of this read and this VBL answered in it.
 *
 * Every tick takes it, one that charges nothing for another reason included.
 * @param p The note; empty afterwards.
 * @param read The deferred read's number, 0 for none.
 * @param vbl The VBL count now.
 * @return 1 when the spin's time came with the poll, else 0. */
static inline int cd_spin_poll_take(cd_spin_poll_t* p, uint32_t read, uint32_t vbl) {
    const int own = p->answered && p->read == read && p->vbl == vbl;
    p->answered = 0;
    return own;
}

#endif /* OPENPETE_CD_SPIN_POLL_H */
