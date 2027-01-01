/* core/mods/mod_unpack.h - a zip mod's unpacked tree.
 *
 * `<mods_dir>/<id>.zip` is unpacked to `<mods_dir>/.unpacked/<id>/` and loads
 * from there as a folder does. The stamp `.unpacked/<id>.hash` is
 *
 *   <64 hex digits of the zip's SHA-256>
 *   config <hash of the config.toml the zip ships, or ->
 *   checked
 *
 * The stamp is flushed to the device and the files are not, so a stamp can
 * outlive files a power loss emptied, cut or left zero in part. Until the
 * stamp has its last line each start looks at the tree's short files; the
 * first one two minutes or more after the unpack, when the bytes come from the
 * device and not from the memory they were written to, holds every file
 * against the zip's CRC-32, and writes that line. A file with such damage is
 * written again from the zip, alone; every other difference is an edit and
 * stays.
 *
 * A new zip is unpacked to `.unpacked/.<id>.new/`, and the previous tree stands
 * at `.unpacked/.<id>.old/` while the two change places. A process holds
 * `.unpacked/.<id>.lock` from its first look at the tree to its last change; a
 * second one waits for it. Engine-internal
 * (mod_loader.c). */
#ifndef OPENPETE_MOD_UNPACK_H
#define OPENPETE_MOD_UNPACK_H

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Unpack `<mods_dir>/<id>.zip` to `<mods_dir>/.unpacked/<id>/` so a zipped mod loads like a folder.
 *
 * A tree that is stamped with the zip's hash and has a mod.toml is kept, its
 * damaged files written again (the file comment), one log line each. data/ and
 * config.toml are the player's and are not looked at, nor is what the loader
 * writes to .build/ beside the objects. mod.toml sits at the zip root, or inside
 * a single top-level directory that wraps every entry (the layout zipping
 * the folder produces); that wrapper is stripped on extraction. The zip is
 * extracted beside the previous tree, which the new one then replaces whole
 * (op_atomic_replace_dir), so a file the new version dropped (a source, a
 * texture, a shader) does not survive, and a failed extraction or swap leaves
 * the previous tree in place. An edited config.toml is copied into the new tree
 * before the swap and the player's data/ moves into it after, so they survive
 * it at the same paths; a call finishes the swap of a process that stopped in
 * it. A config.toml that cannot be read holds the previous tree and fails the
 * call. The stamp's config line tells a player's edit from the shipped copy.
 * An entry path that is absolute or contains ".." aborts the archive. One that declares more than 100000 entries, or more than 8 GiB
 * and 20 times its own size, is not extracted.
 * @param mods_dir The mods root.
 * @param id The mod id, the zip's name without its extension.
 * @return 0 when unpacked or already current; -1 when the zip is
 *         missing or unreadable, an entry is unsafe or fails to extract, no
 *         mod.toml results, a damaged file cannot be written, the previous
 *         tree cannot be replaced with the player's files kept, or another
 *         process held the lock for a minute. */
int openpete_mod_unpack_zip(const char* mods_dir, const char* id);

/** @brief Unpack or check a zip as openpete_mod_unpack_zip does, once in the process.
 *
 * A start lists the mods twice, to compile them and to load them; the second
 * listing takes the first one's answer and neither hashes the zip nor looks
 * at the tree. A zip that failed is tried again.
 * @param mods_dir The mods root.
 * @param id The mod id.
 * @return As openpete_mod_unpack_zip. */
int openpete_mod_unpack_zip_once(const char* mods_dir, const char* id);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MOD_UNPACK_H */
