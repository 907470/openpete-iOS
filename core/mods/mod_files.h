/* core/mods/mod_files.h - where a mod's files are looked for.
 *
 * A mod has its own folder and, with a prepare step, the directory of files
 * the step made. One rule holds for every file the engine looks up for a mod:
 * a path names the file in the mod's own folder, and the made one only when
 * the folder has none. An asset's path starts below `assets/<game id>/` or
 * `assets/`, whichever holds it, so for assets the folder's two forms both
 * stand before the made files.
 *
 * A mod without a prepare step has one asset directory: `assets/<game id>/`
 * when it exists, else `assets/`.
 * Engine-internal; plain file tests, any thread. */
#ifndef OPENPETE_MODS_MOD_FILES_H
#define OPENPETE_MODS_MOD_FILES_H

#include "openpete_paths.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** A mod's directories. The texts are the caller's. */
typedef struct openpete_mod_files {
    const char* dir;      /**< The mod's folder. */
    const char* made;     /**< The directory of the files its prepare step made; NULL or "" for none. */
    int         prepares; /**< The mod has a prepare step, with a result or without. */
} openpete_mod_files_t;

/* The folder's two asset forms and the made files' one. */
#define OPENPETE_MOD_ASSET_DIRS 3

/** A mod's asset directories, the one that wins first. */
typedef struct openpete_mod_asset_dirs {
    char dir[OPENPETE_MOD_ASSET_DIRS][OPENPETE_PATH_MAX];
    int  n;
} openpete_mod_asset_dirs_t;

/** @brief Find the file a mod-relative path names: the folder's, else the made one.
 * @param f The mod's directories.
 * @param rel The path, `/` between names.
 * @param out Receives the file's path; the folder's when there is neither.
 * @param cap Size of @p out.
 * @return 0 for the folder's file, 1 for a made one, -1 when there is neither. */
int openpete_mod_files_find(const openpete_mod_files_t* f, const char* rel, char* out, size_t cap);

/** @brief List the asset directories of a mod that exist, the one that wins first.
 * @param f The mod's directories.
 * @param game The running game's id.
 * @param out Receives them. */
void openpete_mod_files_asset_dirs(const openpete_mod_files_t* f, const char* game, openpete_mod_asset_dirs_t* out);

/** @brief Find the file an asset path names in a mod's asset directories.
 * @param dirs The directories.
 * @param rel The path below them.
 * @param out Receives the file's path; that in the first directory when none has it.
 * @param cap Size of @p out.
 * @return The directory's index, or -1 when none has it. */
int openpete_mod_files_asset_find(const openpete_mod_asset_dirs_t* dirs, const char* rel, char* out, size_t cap);

/** @brief Test whether the mod's folder holds a file that is served in place of a made one.
 *
 * Only what the engine looks up can be overridden: a made asset, tested in both
 * asset forms of the folder, and a shader file, whose source a prebuilt module
 * of the folder (`<path>.spv`) also stands before. Any other made file is opened
 * by the mod itself.
 * @param dir The mod's folder.
 * @param rel The made file, relative to the made files' directory.
 * @param game The running game's id.
 * @param by Receives the folder's file, relative to the folder, on 1.
 * @param cap Size of @p by.
 * @return 1 when it does, else 0. */
int openpete_mod_files_overridden(const char* dir, const char* rel, const char* game, char* by, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* OPENPETE_MODS_MOD_FILES_H */
