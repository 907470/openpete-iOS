/* riff_walk.h - the step from one RIFF chunk to the next, shared by the WAV
 * readers (wav_loader.c, sfx_pack.c).
 *
 * A chunk header names its body's size in 32 bits, and a damaged one can
 * name any. Positions are kept in 64 bits from the start of the file and a
 * reader seeks to them absolutely, so a walk only ever moves forward: a
 * relative fseek by a size near 2^32 moves backward where long has 32 bits
 * (Windows) and reads the same header again for ever. */
#ifndef OPENPETE_RIFF_WALK_H
#define OPENPETE_RIFF_WALK_H

#include <limits.h>
#include <stdint.h>
#include <stdio.h>

/* The position of the first chunk header, after "RIFF", the size and the form type. */
#define OP_RIFF_FIRST_CHUNK 12u

/** @brief The position of the chunk header after a chunk.
 *
 * The body is padded to an even size. The result is above @p at whatever the
 * size, so repeated steps end.
 * @param at The chunk header's position in the file.
 * @param size The body size the header names.
 * @param file_size The file's size in bytes.
 * @param seek_max The largest position a seek can take (LONG_MAX for fseek).
 * @param next Receives the position; untouched on 0.
 * @return 1, or 0 when it lies past the end of the file or past @p seek_max. */
static inline int op_riff_next(uint64_t at, uint32_t size, uint64_t file_size, uint64_t seek_max,
                               uint64_t* next)
{
    const uint64_t to = at + 8u + (((uint64_t)size + 1u) & ~(uint64_t)1u);
    if (to > file_size || to > seek_max) return 0;
    *next = to;
    return 1;
}

/** @brief Move a stream from one chunk header to the next (op_riff_next).
 * @param f The stream, at any position.
 * @param at The chunk header's position; receives the next one's on 1.
 * @param size The body size the header names.
 * @param file_size The file's size in bytes.
 * @return 1 with the stream at the next header, 0 when there is none. */
static inline int op_riff_seek_next(FILE* f, uint64_t* at, uint32_t size, uint64_t file_size)
{
    return op_riff_next(*at, size, file_size, (uint64_t)LONG_MAX, at) &&
           fseek(f, (long)*at, SEEK_SET) == 0;
}

/** @brief The size of an open file in bytes, or 0 when it cannot be measured; the stream is left at its end. */
static inline uint64_t op_riff_file_size(FILE* f)
{
    if (fseek(f, 0, SEEK_END) != 0) return 0;
    const long e = ftell(f);
    return e > 0 ? (uint64_t)e : 0u;
}

#endif /* OPENPETE_RIFF_WALK_H */
