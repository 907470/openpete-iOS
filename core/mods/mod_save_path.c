/* mod_save_path.c - the names of a card image's save-record files. See
 * openpete_modsave.h. */
#include "openpete_modsave.h"

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
  #define MS_ENDS_CMP _stricmp   /* names that differ by case are one file there */
#else
  #define MS_ENDS_CMP strcmp
#endif

/* What tells the files of the other images from "<stem>.modsave". */
#define MS_OTHER ".card"

/** @brief 1 when the first @p n bytes of a path end with @p end behind at least one character of the file's name. */
static int name_ends(const char* path, size_t n, const char* end) {
    const size_t e = strlen(end);
    char tail[16];
    if (n <= e || e >= sizeof tail || path[n - e - 1] == '/' || path[n - e - 1] == '\\') return 0;
    memcpy(tail, path + n - e, e);
    tail[e] = '\0';
    return MS_ENDS_CMP(tail, end) == 0;
}

void openpete_modsave_path(char* out, size_t cap, const char* image) {
    const size_t n = strlen(image);
    if (name_ends(image, n, ".mcr") && !name_ends(image, n - 4, MS_OTHER) && !name_ends(image, n - 4, ".mcr"))
        snprintf(out, cap, "%.*s.modsave", (int)(n - 4), image);
    else
        snprintf(out, cap, "%s" MS_OTHER ".modsave", image);
}

void openpete_modsave_earlier_path(char* out, size_t cap, const char* image) {
    snprintf(out, cap, "%s.modsave", image);
}
