/* openpete_fs_path.h - narrow strings to and from std::filesystem::path.
 *
 * A narrow path in this program is in the encoding fopen takes: the bytes
 * themselves on POSIX, the process's active code page on Windows (UTF-8
 * under the executables' manifest). std::filesystem::path's own char
 * constructors decode in the C locale on Windows, one byte to one wide
 * character, so a path built through them names another file as soon as it
 * holds a character outside ASCII. Every narrow string other than an ASCII
 * literal becomes a path through op_fs_path (scripts/fences/fs_path_guard.py).
 *
 * path::string() gives UTF-8 and throws on a Windows name that is not valid
 * UTF-16; a name read from a player's folder goes through op_fs_text. */
#ifndef OPENPETE_FS_PATH_H
#define OPENPETE_FS_PATH_H

#include <filesystem>
#include <string>

/** @brief Build a path from a narrow string in the encoding fopen takes.
 *
 * On Windows the bytes are decoded in the active code page; bytes invalid
 * there (a cue sheet an older tool wrote) are decoded in the system's ANSI
 * code page. Never throws a conversion error.
 * @param text The string.
 * @return The path. */
std::filesystem::path op_fs_path(const std::string& text);

/** @brief Write a path as a narrow string in the encoding fopen takes.
 *
 * On Windows a character the active code page lacks, or a unit that is not
 * valid UTF-16, becomes the code page's replacement character. Never throws
 * a conversion error.
 * @param path The path.
 * @return The string. */
std::string op_fs_text(const std::filesystem::path& path);

#endif
