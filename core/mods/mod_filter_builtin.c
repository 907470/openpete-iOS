/* mod_filter_builtin.c - the texture filters the engine brings beside nearest
 * and bilinear (mod_filter_builtin.h). */

#include "mod_filter_builtin.h"

#include <string.h>

/* The text of a filter is an include of its file in the SDK's shaders: a mod's
 * material is compiled with it, and the cache of such a module knows the files
 * that were included. */
#define TEXT(file) .text = "#include \"" file "\"\n", .len = sizeof "#include \"" file "\"\n" - 1

/* The values of a row stand once more in core/rhi/CMakeLists.txt, which compiles
 * the engine's stages with them. A key is 64 digits that nothing else has; it
 * gets others when the filter is to count as a new one for the mark against a
 * filter that stops the graphics card. */
static const struct {
    const char*       id;
    openpete_filter_t filter;
} k_rows[] = {
    { "built-in:sharp-bilinear",
      { TEXT("openpete_filter_sharp_bilinear.glsl"), .builtin = "sharp-bilinear", .footprint = OPENPETE_FILTER_2X2, .picks = 4,
        .sees = OPENPETE_FILTER_NOTHING, .key = "120c56c6a02b6ca94c321eed29e335910194e327eee3d5aa2ecdf98d710cbfbf" } },
    { "built-in:jinc2",
      { TEXT("openpete_filter_jinc2.glsl"), .builtin = "jinc2", .footprint = OPENPETE_FILTER_4X4, .picks = 16,
        .sees = OPENPETE_FILTER_TEXELS, .hold = 0.8f, .key = "8f3a7d5340297fc28520051e59dda2ab9efd411d4a11e1e930c4e3d7ecd98d9d" } },
    { "built-in:xbr",
      { TEXT("openpete_filter_xbr.glsl"), .builtin = "xbr", .footprint = OPENPETE_FILTER_5X5, .picks = 3,
        .sees = OPENPETE_FILTER_TEXELS, .key = "5e13491f817b8fbe171a935ab0c955b68442908d04533eaa17a071ccd043f1ce" } },
};
#define ROWS (int)(sizeof k_rows / sizeof *k_rows)

const openpete_filter_t* openpete_mod_filter_builtin_at(int i) { return i >= 0 && i < ROWS ? &k_rows[i].filter : NULL; }

const openpete_filter_t* openpete_mod_filter_builtin(const char* choice) {
    for (int i = 0; i < ROWS; i++)
        if (strcmp(k_rows[i].filter.builtin, choice) == 0) return &k_rows[i].filter;
    return NULL;
}

const char* openpete_mod_filter_choice_id(const char* choice) {
    for (int i = 0; i < ROWS; i++)
        if (strcmp(k_rows[i].filter.builtin, choice) == 0) return k_rows[i].id;
    return openpete_texture_filter_mod_of(choice);
}
