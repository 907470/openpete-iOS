/* openpete_text_bom.h - the byte order mark an editor may put in front of a
 * UTF-8 text file (Windows Notepad's "UTF-8 with BOM"). It is no part of the
 * text: a reader that takes a file's first line itself starts after it, and a
 * writer that carries a file's text over keeps it. toml_parse skips it for
 * every TOML file. */
#ifndef OPENPETE_TEXT_BOM_H
#define OPENPETE_TEXT_BOM_H

#include <stddef.h>
#include <string.h>

/** @brief The length of the UTF-8 byte order mark a text starts with.
 * @param text The NUL-terminated text.
 * @return 3, or 0 when it starts with none. */
static inline size_t op_text_bom(const char* text)
{
    return strncmp(text, "\xEF\xBB\xBF", 3) == 0 ? 3u : 0u;
}

#endif /* OPENPETE_TEXT_BOM_H */
