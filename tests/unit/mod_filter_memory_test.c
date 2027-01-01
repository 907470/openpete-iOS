/* tests/unit/mod_filter_memory_test.c - a texture filter's file checked while
 * one allocation after another fails (core/mods/mod_filter_source.c).
 *
 * The linker sends malloc, calloc and realloc here (--wrap). Whichever
 * allocation of the check fails, a good file comes to the text it always comes
 * to, or to a refusal that does not say it names a cause in the file, since
 * such a refusal is kept for the next start. */
#include "mod_filter.h"
#include "mod_filter_source.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static long s_left = -1;   /* allocations until one fails, below 0 for never */

void* __real_malloc(size_t n);
void* __real_calloc(size_t n, size_t size);
void* __real_realloc(void* p, size_t n);
void* __wrap_malloc(size_t n);
void* __wrap_calloc(size_t n, size_t size);
void* __wrap_realloc(void* p, size_t n);

/** @brief Count an allocation and return whether it is the one that fails. */
static int fails(void) { return s_left >= 0 && s_left-- == 0; }
/** @brief malloc, unless this one fails. */
void* __wrap_malloc(size_t n) { return fails() ? NULL : __real_malloc(n); }
/** @brief calloc, unless this one fails. */
void* __wrap_calloc(size_t n, size_t size) { return fails() ? NULL : __real_calloc(n, size); }
/** @brief realloc, unless this one fails. */
void* __wrap_realloc(void* p, size_t n) { return fails() ? NULL : __real_realloc(p, n); }

/* A macro, a name of GLSL's, a loop that needs a counter and indices: every step of the check has something to do. */
static const char k_file[] =
    "#define HALF 0.5\n"
    "float max(float a, float b, float c) { return max(max(a, b), c); }\n"
    "void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])\n{\n"
    "    for (int i = 0; i < OP_PICKS; i++) w[i] = max(f.x, f.y, HALF);\n"
    "    while (f.x < 0.9) f.x += 0.3;\n"
    "    w[0] = f.x;\n}\n";

/** @brief Check the file with one allocation failing.
 *
 * @param n Which one, -1 for none.
 * @param o Receives the result.
 * @return Whether so many were made. */
static int checked(long n, openpete_mod_filter_source_t* o) {
    s_left = n;
    (void)openpete_mod_filter_source_check(k_file, strlen(k_file), OPENPETE_MOD_FILTER_2X2, 4, OPENPETE_MOD_FILTER_NOTHING, NULL, 0, o);
    const int met = s_left < 0;
    s_left = -1;
    return met;
}

/** @brief Fail each allocation of a check in turn. */
int main(void) {
    openpete_mod_filter_source_t good, o;
    int wrong = 0, refused = 0;
    long n = 0;
    (void)checked(-1, &good);
    if (!good.text || !good.spent) {
        printf("FAIL the good file: %d: %s\n", good.line, good.why);
        return 1;
    }
    for (; checked(n, &o); n++) {
        const int same = o.text && strcmp(o.text, good.text) == 0 && memcmp(&o.notes, &good.notes, sizeof o.notes) == 0;
        if (!same && (o.text || o.in_file || !o.why[0])) {
            printf("FAIL allocation %ld: %s\n", n, o.text ? "another text" : o.why);
            wrong++;
        }
        refused += !o.text;
        free(o.text);
    }
    free(o.text);
    free(good.text);
    printf("mod_filter_memory_test: %ld allocations, %d refusals, %d wrong\n", n, refused, wrong);
    return wrong || !refused;
}
