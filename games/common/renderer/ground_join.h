/* ground_join.h - which ground tiles a texel filter reads across: whether the
 * art goes on over an edge two quads of different texture records share, and
 * how the tile across, or the one past a corner, lies to the reading one.
 *
 * Pure functions of colour words and face lists; terrain.c owns the faces, the
 * records and the table the result goes into.
 *
 * A quad draws its record's 62 x 62 texels, x along its corners i0 to i1 and y
 * along i0 to i3. Edge e runs from corner e to corner e + 1: 0 top, 1 right,
 * 2 bottom (right to left), 3 left (bottom to top). */
#ifndef OPENPETE_GROUND_JOIN_H
#define OPENPETE_GROUND_JOIN_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GROUND_RECS        128u /* the records a table holds; a side is a record times 4 plus its edge */
#define GROUND_SIDE_TEXELS 62   /* drawn texels along an edge */
#define GROUND_SIDE_RUNS   8    /* the runs an edge is compared in */
#define GROUND_JOIN_OPAQUE 31   /* the least samples opaque on both sides */
#define GROUND_JOIN_LIMIT  8.5f /* the greatest root mean square Lab step */

/* One edge of a record as the comparison needs it, read in the edge's own
 * direction ([0]) and against it ([1]): the mean CIE Lab colour of each run, two
 * texels deep, a bit per run that has an opaque texel, and a bit per texel of
 * the outermost row that is opaque. */
typedef struct {
    float    lab[2][GROUND_SIDE_RUNS][3];
    uint64_t opaque[2];
    uint8_t  runs[2];
} ground_side_t;

/* The records' edges, and the answers given about two of them, a bit each: known
 * says one was given, joins what it was, at the turned bit, the lesser side and
 * the greater one (9 bits each). */
typedef struct {
    ground_side_t side[GROUND_RECS * 4u];
    uint32_t      known[1u << 14], joins[1u << 14];
} ground_sides_t;

/** @brief Take one edge's comparison data from its texels.
 * @param w The VRAM colour words of the outermost drawn row and the row inside it, in the edge's direction; 0 is the transparent texel.
 * @param S Receives the edge. */
void ground_side_make(const uint16_t w[2][GROUND_SIDE_TEXELS], ground_side_t* S);

/** @brief Decide whether the art goes on across an edge two tiles share.
 *
 * The edge is cut into eight runs along a's direction. Each run's step is the
 * Lab distance between the two sides' mean colours; a run without an opaque
 * texel on one side is left out. The art goes on when enough samples are opaque
 * on both sides and the root mean square of the steps is within the limit.
 * @param a One side.
 * @param b The other side.
 * @param turned Whether the two tiles run the edge in opposite directions.
 * @param e Receives the root mean square step, 0 when no run was compared; may be NULL.
 * @return 1 when the art goes on. */
int ground_side_joins(const ground_side_t* a, const ground_side_t* b, int turned, float* e);

/* A turn takes a direction in one quad's frame into another's: bit 0 exchanges x
 * and y, then bit 1 negates x and bit 2 negates y. 0 is the same frame. */

/** @brief Take a direction through a turn.
 * @param turn The turn.
 * @param v The direction.
 * @param out Receives it in the other frame. */
void ground_turn_dir(uint32_t turn, const int v[2], int out[2]);

/** @brief The turn from quad A's frame to quad B's, which meets A's edge ea with its edge eb.
 * @param ea A's edge.
 * @param eb B's edge.
 * @param turned Whether the two run the edge in opposite directions, as quads of one winding do.
 * @return The turn. */
uint32_t ground_turn_over(int ea, int eb, int turned);

/** @brief The turn that is one turn followed by another.
 * @param first The first.
 * @param then The second.
 * @return The turn. */
uint32_t ground_turn_then(uint32_t first, uint32_t then);

/** @brief The quadrant of a turned quad that lies at a place in the reading quad's frame.
 * @param turn The turn into the quad's frame.
 * @param q The place: bit 0 the right column, bit 1 the lower row.
 * @return The quadrant in the quad's own frame, coded alike. */
int ground_turn_quadrant(uint32_t turn, int q);

/* A tile a tap may cross into: 0 none, else bit 0 set, the turn in bits 1-3 and
 * the record in bits 4-10. */
#define GROUND_LINK(rec, turn) ((uint16_t)(1u | (turn) << 1 | (uint32_t)(rec) << 4))
#define GROUND_LINK_TURN(l)    ((uint32_t)(l) >> 1 & 7u)
#define GROUND_LINK_REC(l)     ((uint32_t)(l) >> 4 & 127u)

/* What the taps past a quad's edges read: its record, the tile across each edge
 * and the one past each corner (corner c lies between edges c - 1 and c). Quads
 * with equal keys share their source blocks. */
typedef struct {
    uint16_t rec;
    uint16_t side[4];
    uint16_t past[4];
} ground_key_t;

/* A quad of the scene: its record; a bit per edge across which the same record
 * goes on in the same frame; per edge the quad across, 0 for none, else
 * GROUND_TO; and the edges judged (ground_face_links). */
typedef struct {
    uint32_t to[4];
    uint16_t link[4];
    uint8_t  rec, plain;
} ground_face_t;

/* The quad across an edge: its index in the list, the edge it meets it with, and
 * whether the two run it in opposite directions. */
#define GROUND_TO(face, edge, turned) (1u + ((uint32_t)(face) << 3 | (uint32_t)(edge) << 1 | (uint32_t)((turned) != 0)))

/** @brief Judge a quad's four edges: link gets the tile across each edge the art goes over.
 *
 * An edge the same record continues in the same frame always joins. Any other
 * joins when neither record is closed and ground_side_joins says so, asked of
 * the lesser record and edge first, so both quads get the same answer. An
 * answer once given is kept: whoever writes a side clears S->known.
 * @param S The records' edges; the answers are written.
 * @param closed Per record nonzero when it joins no other tile.
 * @param F The quads.
 * @param f The quad; its link is written. */
void ground_face_links(ground_sides_t* S, const uint8_t* closed, ground_face_t* F, int f);

/** @brief Name what a quad's taps read, from the judged edges of the quad and of those beside it.
 *
 * The tile past a corner is known when both edges there join and the ways round
 * the corner over either one cross joined edges and end at one quad under one
 * turn. Without it, a corner between two edges the record itself continues reads
 * the record, and any other corner names none.
 * @param F The quads, every link written.
 * @param f The quad.
 * @param K Receives the key. */
void ground_face_key(const ground_face_t* F, int f, ground_key_t* K);

/** @brief Find a key among the numbered ones by open addressing, or give it a number.
 * @param at The hash, 0 for a free place, else the key's number plus 1; never full.
 * @param bits Its size as a power of two.
 * @param K The keys by number; K[next] receives a new one.
 * @param next The number a new key gets, which no key in the hash has.
 * @param cap The most keys K holds; with next at cap a new key gets none.
 * @param key The key.
 * @return Its number, next for a new one. */
uint32_t ground_key_number(uint32_t* at, uint32_t bits, ground_key_t* K, uint32_t next, uint32_t cap, const ground_key_t* key);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_GROUND_JOIN_H */
