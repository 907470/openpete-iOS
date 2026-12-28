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
 * outlive files a power loss emptied or cut. A tree is therefore held against
 * the zip's own directory: its files' sizes at every start, and their CRC-32
 * once, at the first start two minutes or more after the unpack, when the
 * bytes come from the device and not from the memory they were written to. A
 * tree that passes gets the last line and is not read again. Engine-internal
 * (mod_loader.c). */
#ifndef OPENPETE_MOD_UNPACK_H
#define OPENPETE_MOD_UNPACK_H

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Unpack `<mods_dir>/<id>.zip` to `<mods_dir>/.unpacked/<id>/` so a zipped mod loads like a folder.
 *
 * A tree stamped with the zip's hash is kept when every file is there, none
 * is shorter than in the zip, and at the one start that reads them (the file
 * comment) the bytes are the zip's. data/ and config.toml, the player's, are
 * not held to that, a longer file is taken for an edit, and of .build/ only
 * the objects are checked, by openpete_mod_object_damaged. A damaged file is
 * named in one log line and
 * the zip unpacked again. mod.toml sits at the zip root, or inside
 * a single top-level directory that wraps every entry (the layout zipping
 * the folder produces); that wrapper is stripped on extraction. The zip is
 * extracted into `.unpacked/<id>.new/`, which then replaces the previous tree whole by renaming it aside
 * (op_atomic_replace_dir), so a file the new version dropped (a source, a
 * texture, a shader) does not survive, and a failed extraction or swap
 * leaves the previous tree in place. The player's data/ and an edited
 * config.toml move into the new tree before the swap, so they survive it at
 * the same paths; the stamp's config line tells a player's edit from the
 * shipped copy. An entry path that is absolute or contains ".." aborts the
 * archive. One that declares more than 100000 entries, or more than 8 GiB
 * and 20 times its own size, is not extracted.
 * @param mods_dir The mods root.
 * @param id The mod id, the zip's name without its extension.
 * @return 0 when unpacked or already current; -1 when the zip is
 *         missing or unreadable, an entry is unsafe or fails to extract, no
 *         mod.toml results, or the previous tree cannot be replaced. */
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
