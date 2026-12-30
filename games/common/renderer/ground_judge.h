/* ground_judge.h - the ground's tiles joined over a few ticks: the records'
 * edge colours read, every quad's edges judged and what its taps read named, a
 * slice a call, and the source groups that carry the names.
 *
 * The rule itself is ground_join.h. The caller owns the quads, the texels and
 * the table the groups' blocks stand in (terrain.c). One thread. */
#ifndef OPENPETE_GROUND_JUDGE_H
#define OPENPETE_GROUND_JUDGE_H

#include <stddef.h>

#include "ground_join.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GROUND_GROUPS     8192u  /* the most groups; the largest level of the three games takes under 4,700 */
#define GROUND_GROUP_BITS 15u    /* the size of the groups' hash as a power of two */

/* The source groups below n: key and the records it names, a bit each, per
 * group, no bit for a number that was given up; at is the hash of
 * ground_key_number, idle the nidle numbers given up, the next one to be given
 * out last. owed has a bit per group whose blocks are not made yet, nowed of
 * them. A record's own group, without an edge that joins, has the record's
 * number. A group keeps its number and its blocks for as long as it stands, so
 * a table drawn meanwhile never sees one change its meaning. */
typedef struct {
    ground_key_t* K;
    uint64_t    (*names)[2];
    uint32_t*     at;
    uint16_t*     idle;
    uint32_t      n, nidle, nowed;
    uint64_t      owed[GROUND_GROUPS / 64u];
} ground_groups_t;

/** @brief Allocate the groups' arrays, their pages written, unless they stand.
 * @param G The groups, zeroed or allocated before.
 * @return 1 when they stand, 0 when memory was refused. */
int ground_groups_alloc(ground_groups_t* G);

/** @brief Free the groups' arrays.
 * @param G The groups; zeroed. */
void ground_groups_free(ground_groups_t* G);

/** @brief Drop every group but the records' own.
 * @param G The groups; without arrays they stay empty.
 * @param nrec The record count. */
void ground_groups_reset(ground_groups_t* G, uint32_t nrec);

/** @brief The group of a key; a new one takes a number and owes its blocks.
 * @param G The groups.
 * @param key The key.
 * @return Its number, or GROUND_GROUPS when it is new and there is no room. */
uint32_t ground_group(ground_groups_t* G, const ground_key_t* key);

/** @brief The key of a quad that reads across to its own record alone.
 * @param rec The record.
 * @param edges A bit per edge across which it goes on.
 * @param K Receives the key. */
void ground_key_plain(uint32_t rec, uint32_t edges, ground_key_t* K);

/** @brief Give up the numbers of the groups not named.
 * @param G The groups.
 * @param named A bit per group that stays.
 * @return The count of groups given up. */
uint32_t ground_groups_drop(ground_groups_t* G, const uint64_t named[GROUND_GROUPS / 64u]);

/* What a judge does next. FLIP waits for the caller to show the groups. */
enum { GROUND_JUDGE_LIST, GROUND_JUDGE_READ, GROUND_JUDGE_LINK, GROUND_JUDGE_KEY, GROUND_JUDGE_FLIP, GROUND_JUDGE_DONE };

/* One scene's judging. F and grp hold cap quads, n in use: the quads and the
 * group each was given, 0 for none. Per record: its edges, the hash of the
 * texels they were read from (0 unread), how often its words or colours
 * changed, and whether it joins no other. at is the place in the phase. A bit a
 * record: unread, to be read before the quads are linked, and look, read before
 * and its texels written since, turn the record after the one looked at last. first is the count of large slices the scene may still have, work
 * what the slice under way has done, again whether the quads were listed since the last slice. */
typedef struct {
    ground_face_t* F;
    uint16_t*      grp;
    size_t         cap;
    int            n, phase, at, again;
    uint32_t       nrec, first, work, turn;
    uint64_t       unread[GROUND_RECS / 64u], look[GROUND_RECS / 64u];
    ground_sides_t S;
    uint64_t       seen[GROUND_RECS];
    uint8_t        moves[GROUND_RECS], closed[GROUND_RECS];
} ground_judge_t;

/* Reads a record's four edges as ground_side_make takes them; returns 0, the
 * words unwritten, for a record whose texels name no such edge. */
typedef int (*ground_read_fn)(void* ctx, uint32_t rec, uint16_t w[4][2][GROUND_SIDE_TEXELS]);

/** @brief Free a judge and its arrays.
 * @param J The judge, or NULL. */
void ground_judge_free(ground_judge_t* J);

/** @brief Start a scene with other records: what was read and counted of the last one's is forgotten, the quads are to be listed, and the next slices are large (ground_judge_step).
 * @param J The judge.
 * @param nrec The record count. */
void ground_judge_scene(ground_judge_t* J, uint32_t nrec);

/** @brief Give a scene's quads room, all without a partner and without a group; what is known of the records stays.
 * @param J The judge; the reading comes next, or the linking when every record is read.
 * @param n The count of quads.
 * @return 1, or 0 when memory was refused and nothing is judged. */
int ground_judge_list(ground_judge_t* J, int n);

/** @brief Take note that a record's texels lie elsewhere now, or scroll: the second time it is closed to other tiles, the first its edges are read again.
 * @param J The judge.
 * @param rec The record.
 * @param scrolls Whether it scrolls, which closes it at once. */
void ground_judge_moved(ground_judge_t* J, uint32_t rec, int scrolls);

/** @brief Take note that VRAM a record's texels are drawn from was written: it is read again once all is done.
 * @param J The judge.
 * @param rec The record. */
void ground_judge_written(ground_judge_t* J, uint32_t rec);

/** @brief Do one slice: 16 records read, 2048 quads linked, or 1024 quads or 256 new groups keyed; once all is done two of the records whose texels were written looked at, and nothing without one.
 *
 * A new scene's slices are large until its groups wait to be shown, 12 at the
 * most: they go on from phase to phase until they have done a fixed count of
 * work, by which the joins stand while the screen is still dark.
 *
 * A record whose colours changed counts as moved (ground_judge_moved), and
 * the quads are linked and keyed again. Nothing is done while the quads are to be listed
 * or the groups to be shown.
 * @param J The judge.
 * @param G The groups; new ones are numbered after those it holds.
 * @param read Reads a record's edges.
 * @param ctx Passed to read.
 * @return The texel edge sets taken anew. */
int ground_judge_step(ground_judge_t* J, ground_groups_t* G, ground_read_fn read, void* ctx);

/** @brief Do the slices left at once when only linking and keying is, which reads no texel; over 512 groups that owe their blocks, what is left stays for slices.
 *
 * Nothing is done for a new scene whose groups were never shown: it has no joins to keep, and its large slices follow.
 * @param J The judge.
 * @param G The groups. */
void ground_judge_rest(ground_judge_t* J, ground_groups_t* G);

/** @brief Go on in the build that listed the quads: what is left when no texel is to be read (ground_judge_rest), and a slice when the build before listed them too.
 *
 * A scene whose every build is whole has its joins that way, after 12 large
 * slices and one build per 512 groups at the latest.
 * @param J The judge, its quads just listed.
 * @param G The groups.
 * @param read Reads a record's edges.
 * @param ctx Passed to read. */
void ground_judge_listed(ground_judge_t* J, ground_groups_t* G, ground_read_fn read, void* ctx);

/** @brief Do everything that is left until the groups wait to be shown.
 * @param J The judge, its quads listed.
 * @param G The groups.
 * @param read Reads a record's edges.
 * @param ctx Passed to read. */
void ground_judge_finish(ground_judge_t* J, ground_groups_t* G, ground_read_fn read, void* ctx);

/** @brief Count the records whose texels are no longer those they were judged by, though no one told of a write (ground_judge_written): every one is read, a check and no part of the work.
 * @param J The judge.
 * @param read Reads a record's edges.
 * @param ctx Passed to read.
 * @return The count. */
int ground_judge_missed(const ground_judge_t* J, ground_read_fn read, void* ctx);

/** @brief Whether the scene's joins are not all shown yet.
 * @param J The judge, or NULL.
 * @return 1 while they are owed. */
static inline int ground_judge_owes(const ground_judge_t* J) { return J && J->phase != GROUND_JUDGE_DONE; }

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_GROUND_JUDGE_H */
