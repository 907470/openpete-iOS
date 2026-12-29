/* openpete_mod_id.h - which texts can be a mod's id. Header alone: the
 * manifest's reader and the option parser share it. */
#ifndef OPENPETE_MOD_ID_H
#define OPENPETE_MOD_ID_H

#include <string.h>

/** @brief Report whether an id's stem (the text before its first dot) is a Windows reserved device name.
 *
 * CON, PRN, AUX, NUL, COM1-COM9 and LPT1-LPT9 name devices in every
 * directory on Windows, with or without an extension, in any case.
 * @param id The id.
 * @return 1 when reserved, else 0. */
static inline int openpete_mod_id_reserved_stem(const char* id) {
    static const char* const names[] = {"CON", "PRN", "AUX", "NUL"};
    size_t n = strcspn(id, ".");
    char stem[5];
    if (n < 3 || n > 4) return 0;
    for (size_t i = 0; i < n; i++)
        stem[i] = (char)((id[i] >= 'a' && id[i] <= 'z') ? id[i] - 32 : id[i]);
    stem[n] = '\0';
    if (n == 4)
        return (!strncmp(stem, "COM", 3) || !strncmp(stem, "LPT", 3)) &&
               stem[3] >= '1' && stem[3] <= '9';
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (!strcmp(stem, names[i])) return 1;
    return 0;
}

/** @brief Report whether a manifest id is usable as a single file name component on every host.
 *
 * The id names files and directories (.build/<id>, .unpacked/<id>) and
 * reaches the compiler's output path through an argv, never a shell, so
 * spaces and shell metacharacters are legal. Refused: an empty id, a leading
 * dot, a "..", a path separator (/ or \), a character Windows file names cannot
 * hold (< > : " | ? * and control bytes), a trailing dot or space, and a
 * reserved device stem (openpete_mod_id_reserved_stem). Any of these either leaves
 * the mod's own directory or names a file Windows cannot create.
 * @param id The id.
 * @return 1 when safe, else 0. */
static inline int openpete_mod_id_valid(const char* id) {
    size_t n = strlen(id);
    if (!n || id[0] == '.' || strstr(id, "..")) return 0;
    if (id[n - 1] == '.' || id[n - 1] == ' ') return 0;
    for (const char* p = id; *p; p++)
        if ((unsigned char)*p < 0x20 || strchr("/\\<>:\"|?*", *p)) return 0;
    return !openpete_mod_id_reserved_stem(id);
}

#endif /* OPENPETE_MOD_ID_H */
