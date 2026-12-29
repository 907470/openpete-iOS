/* core/record/state_ident.h - the content identity in a state file's header.
 *
 * A state is the guest machine at one VSync wait: registers, RAM, scratchpad,
 * VRAM, SPU, drive, and the host latches that mirror them. It holds no host
 * address, no address in the recompiled module and no host call stack, and a
 * load applies only while the running fiber waits at the guest call site the
 * state was saved at. What makes one readable is therefore
 *   - the layout and meaning of its sections (OPENPETE_STATE_ABI),
 *   - the register file the module and the host share
 *     (OPENPETE_RECOMP_ABI_VERSION), and
 *   - the code it stands in: the executable and overlays carved from the disc
 *     (the module's ROM stamp).
 * The module's codegen stamp is not among them. It keys the compiled module
 * and turns with the recompiler's bytes, the forced-entry lists and the host
 * compiler, none of which changes what a guest address or register means.
 * What the recompiler can change about that meaning is held by
 * scripts/fences/state_meaning.py, which asks for a new OPENPETE_STATE_ABI. */
#ifndef OPENPETE_STATE_IDENT_H
#define OPENPETE_STATE_IDENT_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bytes of the header's identity field: 30 hex digits, then zeros. */
#define OPENPETE_STATE_HASH_LEN 32

/* Curated state-layout ABI. Bump on any change to a section's layout or to
 * the meaning of a value in it (header fields, SPUALVoiceState packing,
 * cd_state_t, mods-section framing, arena ledger, the latch pack, ...) except
 * one: a field that takes padding older files hold as zero, moves no other
 * field and whose zero reads as the old behaviour. Part of the ident hash, so
 * a bump cleanly orphans older files; no other term of the hash turns with a
 * build. scripts/fences/state_meaning.py refuses a changed layout without a
 * bump or a stated reason.
 * 4 = arena section, MSv2 mods framing.
 * 5 = virtual XA music-head anchor joined the CD section.
 * 6 = arena section v2: high-arena ledger + the arena's used bytes.
 * 7 = arena section v3: one ledger with allocation + stream-handle rows;
 *     the low-park ledger is gone with the low allocator.
 * 8 = SPUALVoiceState carries the voice head (consumed_dec_fp).
 * 9 = header v4 carries the device VBL count; the PSYQ latch pack v9 the
 *     critical-section flag, the latched VBLANK and the dropped count.
 * 10 = the CD section carries the CD-ROM controller model (registers,
 *     response FIFO, interrupt queue, VBL count).
 * 11 = the card section (port FLAG bytes, the card each port held).
 * 12 = SPUALVoiceState and the SPU common block hold the envelope and
 *     sweep generators of PsyX_SPUEnvelope.h and a latched key-off. */
#define OPENPETE_STATE_ABI 12u

/** @brief Fill an identity field for a state of the given ROM under this build's layout.
 *
 * The field holds the first 15 bytes, as 30 lowercase hex digits, of the
 * SHA-256 of "state:2|abi:<ABI>|module:<module ABI>|rom:<rom>", then zeros.
 * @param out Receives the field.
 * @param rom The ROM stamp; NULL reads as "?". */
void state_ident_fill(char out[OPENPETE_STATE_HASH_LEN], const char* rom);

/** @brief Fill an identity field in the form that also named the codegen stamp.
 *
 * Hashes "stateabi:<ABI>|cg:<codegen stamp>|rom:<rom>", which files written
 * before state_ident_fill's form carry.
 * @param out Receives the field.
 * @param cg The codegen stamp; NULL reads as "?".
 * @param rom The ROM stamp; NULL reads as "?". */
void state_ident_fill_stamped(char out[OPENPETE_STATE_HASH_LEN], const char* cg, const char* rom);

/** @brief Decide whether a file's identity is one the running module can load.
 *
 * Either form is admitted: the current one, or the one naming the codegen
 * stamp when that stamp is the running module's or a released package's
 * whose states this layout reads.
 * @param have The file's identity field.
 * @param cg The running module's codegen stamp, or NULL.
 * @param rom The running module's ROM stamp, or NULL.
 * @return What the identity is, for the log, or NULL when it is none of these. */
const char* state_ident_admit(const char have[OPENPETE_STATE_HASH_LEN], const char* cg, const char* rom);

#ifdef __cplusplus
}
#endif

#endif
