/* core/mods/mod_deps.c - the dependency list of a mod's compile. See
 * mod_deps.h. */

#include "mod_deps.h"

#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* A mod directory and a path below it. */
#define DEPS_PATH_MAX 2304
#define DEPS_MOD_TAG  "<mod>"
/* The deepest directory below src/ that the key reads; ends a link that leads back up. */
#define DEPS_DEPTH_MAX 16

/** @brief A growing text; `s` stays NUL-terminated and is NULL after a failed allocation. */
typedef struct {
    char*  s;
    size_t len, cap;
} deps_text;

/** @brief Append bytes to a text; a failed allocation frees it and makes every later call do nothing. */
static void text_add(deps_text* t, const char* s, size_t n) {
    if (!t->s) return;
    if (t->len + n + 1 > t->cap) {
        const size_t cap = (t->len + n + 1) * 2;
        char* grown = (char*)realloc(t->s, cap);
        if (!grown) {
            free(t->s);
            t->s = NULL;
            return;
        }
        t->s = grown;
        t->cap = cap;
    }
    memcpy(t->s + t->len, s, n);
    t->len += n;
    t->s[t->len] = '\0';
}

/** @brief Report whether a text of newline-terminated names holds a name. */
static int text_has_line(const deps_text* t, const char* name) {
    const size_t n = strlen(name);
    for (const char* p = t->s; p && *p; p = strchr(p, '\n') + 1)
        if (!strncmp(p, name, n) && p[n] == '\n') return 1;
    return 0;
}

/** @brief Return a path past any leading "./", which clang drops from the names it prints. */
static const char* skip_dot(const char* p) {
    while (p[0] == '.' && (p[1] == '/' || p[1] == '\\')) p += 2;
    return p;
}

/** @brief Return the part of a path below a directory, or NULL when it is not below it.
 *
 * @param path The path, with forward slashes.
 * @param dir The directory, with either slash. */
static const char* below(const char* path, const char* dir) {
    dir = skip_dot(dir);
    for (; *dir; dir++, path++)
        if (*path != (*dir == '\\' ? '/' : *dir)) return NULL;
    return *path == '/' ? path + 1 : NULL;
}

/** @brief Read one character of a make rule, undoing the escapes both compilers write.
 *
 * They are a backslash before a space or a `#`, a doubled `$`, and a
 * backslash at the line's end that continues the rule. Any other backslash
 * is a path separator and becomes a slash.
 * @param p The position in the rule; moved past the character.
 * @param c Receives the character.
 * @return 1 when it is part of a name, 0 when it separates two. */
static int rule_char(const char** p, char* c) {
    const char* s = *p;
    *c = *s;
    *p = s + 1;
    if (*s == '$' && s[1] == '$') *p = s + 2;
    if (*s != '\\') return !strchr(" \t\r", *s);
    if (s[1] == ' ' || s[1] == '#') {
        *c = s[1];
        *p = s + 2;
        return 1;
    }
    const char* end = s + 1 + (s[1] == '\r');
    if (*end == '\n') {
        *p = end + 1;
        return 0;
    }
    *c = '/';
    return 1;
}

/** @brief Read the next name of a make rule.
 *
 * @param p The position in the rule.
 * @param out Receives the name; one too long for @p cap is cut.
 * @param cap Size of @p out.
 * @return The position after the name, or NULL when the rule ended without one. */
static const char* rule_name(const char* p, char* out, size_t cap) {
    size_t n = 0;
    while (*p && *p != '\n') {
        char c;
        if (rule_char(&p, &c)) {
            if (n + 1 < cap) out[n++] = c;
        } else if (n) {
            break;
        }
    }
    out[n] = '\0';
    return n ? p : NULL;
}

/** @brief Report whether a path below the mod names a source the build key hashes: src/<name>.c. */
static int is_listed_source(const char* tail) {
    const size_t n = strlen(tail);
    return !strncmp(tail, "src/", 4) && !strchr(tail + 4, '/') && n > 6 && !strcmp(tail + n - 2, ".c");
}

/** @brief Report whether a path starts at a root or a drive. */
static int is_absolute(const char* path) { return path[0] == '/' || (path[0] && path[1] == ':'); }

/** @brief Add a name to a list unless the list holds it or the name is longer than a path can be. */
static void add_name(deps_text* names, const char* name) {
    if (strlen(name) >= DEPS_PATH_MAX || text_has_line(names, name)) return;
    text_add(names, name, strlen(name));
    text_add(names, "\n", 1);
}

/** @brief Sort one file of a rule into the list or into the headers to look for.
 *
 * @param path The file, with forward slashes.
 * @param mod_dir The mod's directory.
 * @param sdk_dir The SDK directory.
 * @param names Receives a file the build key does not hash yet, under its listed name.
 * @param sought Receives, as the include line can spell it, a header that a
 *        file beside its includer would replace: one of the SDK, or one the
 *        scan did not find. */
static void sort_file(const char* path, const char* mod_dir, const char* sdk_dir, deps_text* names,
                      deps_text* sought) {
    char name[DEPS_PATH_MAX + 16];
    const char* tail = below(path, mod_dir);
    if (tail) {
        snprintf(name, sizeof name, DEPS_MOD_TAG "/%s", tail);
        if (!is_listed_source(tail)) add_name(names, name);
        return;
    }
    tail = below(path, sdk_dir);
    if (!tail) {
        add_name(is_absolute(path) ? names : sought, path);
        return;
    }
    /* The SDK's own source is on the command line, not looked up. */
    if (!strcmp(tail, "openpete_mod_abi.c")) return;
    /* games/<game>/ is an include directory of its own. */
    const char* game = strncmp(tail, "games/", 6) ? NULL : strchr(tail + 6, '/');
    add_name(sought, game ? game + 1 : tail);
}

/** @brief List each sought header in src/ and beside every file already listed.
 *
 * @param names The list; its files give the directories.
 * @param sought The headers. */
static void add_sought(deps_text* names, const deps_text* sought) {
    const size_t listed = names->len;
    char dir[DEPS_PATH_MAX + 16] = DEPS_MOD_TAG "/src/", name[2 * DEPS_PATH_MAX + 32];
    size_t at = 0;
    for (;;) {
        for (const char* h = sought->s; h && *h; h = strchr(h, '\n') + 1) {
            snprintf(name, sizeof name, "%s%.*s", dir, (int)strcspn(h, "\n"), h);
            add_name(names, name);
        }
        if (!names->s || at >= listed) return;
        const size_t n = strcspn(names->s + at, "\n");
        snprintf(dir, sizeof dir, "%.*s", (int)n, names->s + at);
        char* slash = strrchr(dir, '/');
        if (slash) slash[1] = '\0';
        at += n + 1;
    }
}

char* openpete_mod_deps_parse(const char* text, const char* mod_dir, const char* sdk_dir, int* rules) {
    static const char k_rule[] = OPENPETE_MOD_DEPS_TARGET ":";
    deps_text names = { (char*)calloc(1, 1), 0, 1 }, sought = { (char*)calloc(1, 1), 0, 1 };
    *rules = 0;
    for (const char* line = text; line && *line; line = strchr(line, '\n'), line = line ? line + 1 : NULL) {
        if (strncmp(line, k_rule, sizeof k_rule - 1)) continue;
        (*rules)++;
        char path[DEPS_PATH_MAX];
        const char* p = line + sizeof k_rule - 1;
        while ((p = rule_name(p, path, sizeof path)) != NULL) {
            line = p;
            sort_file(skip_dot(path), mod_dir, sdk_dir, &names, &sought);
        }
    }
    if (sought.s) add_sought(&names, &sought);
    char head[32];
    int n = 0;
    for (const char* p = names.s; p && *p; p = strchr(p, '\n') + 1) n++;
    deps_text out = { names.s && sought.s ? (char*)calloc(1, 1) : NULL, 0, 1 };
    text_add(&out, head, (size_t)snprintf(head, sizeof head, "files %d\n", n));
    text_add(&out, names.s ? names.s : "", names.len);
    free(names.s);
    free(sought.s);
    return out.s;
}

int openpete_mod_file_digest(const char* path, uint8_t digest[32]) {
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    openpete_sha256_ctx hc;
    openpete_sha256_init(&hc);
    uint8_t buf[4096];
    size_t got;
    while ((got = fread(buf, 1, sizeof buf, f)) > 0) openpete_sha256_update(&hc, buf, got);
    const int whole = !ferror(f);
    fclose(f);
    openpete_sha256_final(&hc, digest);
    return whole;
}

int openpete_mod_deps_hash(const char* deps_path, const char* mod_dir, openpete_sha256_ctx* hc) {
    FILE* f = fopen(deps_path, "rb");
    if (!f) return -1;
    openpete_sha256_ctx h = *hc;
    char line[DEPS_PATH_MAX + 16], path[2 * DEPS_PATH_MAX];
    int want = -1, n = 0;
    if (!fgets(line, sizeof line, f) || sscanf(line, "files %d", &want) != 1) want = -1;
    for (; n < want && fgets(line, sizeof line, f); n++) {
        line[strcspn(line, "\r\n")] = '\0';
        const char* tail = below(line, DEPS_MOD_TAG);
        if (tail) snprintf(path, sizeof path, "%s/%s", mod_dir, tail);
        else snprintf(path, sizeof path, "%s", line);
        uint8_t digest[32];
        const uint8_t opens = (uint8_t)openpete_mod_file_digest(path, digest);
        openpete_sha256_update(&h, line, strlen(line) + 1);
        openpete_sha256_update(&h, &opens, 1);
        if (opens) openpete_sha256_update(&h, digest, sizeof digest);
    }
    fclose(f);
    if (want < 0 || n != want) return -1;
    *hc = h;
    return n;
}

/** @brief Report whether a name below src/ counts as content.
 *
 * Editors keep swap, lock and backup files beside a file (`.a.c.swp`, `.#a.h`,
 * `a.h~`), which come and go without an edit. A `.c` name always counts, since
 * the loader compiles each one it finds. */
static int src_name_counts(const char* name) {
    const size_t n = strlen(name);
    if (!strcmp(name, ".") || !strcmp(name, "..")) return 0;
    if (n > 2 && !strcmp(name + n - 2, ".c")) return 1;
    return name[0] != '.' && name[n - 1] != '~';
}

/** @brief Order two names of a directory listing by their bytes. */
static int cmp_name(const void* a, const void* b) {
    return strcmp(*(char* const*)a, *(char* const*)b);
}

/** @brief List the names of a directory that count, sorted.
 *
 * @param dir The directory.
 * @param n_out Receives the number of names.
 * @return The names, each and the array for the caller to free; NULL when
 *         there are none. A failed allocation ends the list early. */
static char** src_names(const char* dir, size_t* n_out) {
    char** names = NULL;
    size_t n = 0, cap = 0;
    DIR* d = opendir(dir);
    const struct dirent* e;
    while (d && (e = readdir(d)) != NULL) {
        if (!src_name_counts(e->d_name)) continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 16;
            char** grown = (char**)realloc(names, cap * sizeof *names);
            if (!grown) break;
            names = grown;
        }
        names[n] = strdup(e->d_name);
        if (!names[n]) break;
        n++;
    }
    if (d) closedir(d);
    if (n > 1) qsort(names, n, sizeof *names, cmp_name);
    *n_out = n;
    return names;
}

/** @brief Visit the files of one directory below a mod, and of those under it (openpete_mod_walk).
 *
 * @param mod_dir The mod's directory.
 * @param rel The directory, relative to it; "" for the mod's directory.
 * @param depth Directories between it and the walk's first.
 * @param visit Called for each file.
 * @param user Passed to @p visit. */
static void walk_dir(const char* mod_dir, const char* rel, int depth, openpete_mod_walk_fn visit, void* user) {
    char path[2 * DEPS_PATH_MAX], sub[DEPS_PATH_MAX];
    snprintf(path, sizeof path, "%s/%s", mod_dir, rel);
    size_t n = 0;
    char** names = src_names(path, &n);
    for (size_t i = 0; i < n; i++) {
        struct stat st;
        const int cut = snprintf(sub, sizeof sub, "%s%s%s", rel, rel[0] ? "/" : "", names[i]) >= (int)sizeof sub;
        free(names[i]);
        if (cut) continue;
        snprintf(path, sizeof path, "%s/%s", mod_dir, sub);
        if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
            if (depth < DEPS_DEPTH_MAX) walk_dir(mod_dir, sub, depth + 1, visit, user);
            continue;
        }
        visit(sub, user);
    }
    free(names);
}

void openpete_mod_walk(const char* mod_dir, const char* rel, openpete_mod_walk_fn visit, void* user) {
    walk_dir(mod_dir, rel, 0, visit, user);
}

/** @brief What fold_file works on. */
typedef struct {
    const char*         mod_dir;
    openpete_sha256_ctx* hc;
} src_fold;

/** @brief Fold one file's name, whether it opens and its digest into a key (an openpete_mod_walk_fn). */
static void fold_file(const char* rel, void* user) {
    const src_fold* to = (const src_fold*)user;
    char path[2 * DEPS_PATH_MAX];
    uint8_t digest[32];
    snprintf(path, sizeof path, "%s/%s", to->mod_dir, rel);
    const uint8_t opens = (uint8_t)openpete_mod_file_digest(path, digest);
    openpete_sha256_update(to->hc, rel, strlen(rel) + 1);
    openpete_sha256_update(to->hc, &opens, 1);
    if (opens) openpete_sha256_update(to->hc, digest, sizeof digest);
}

void openpete_mod_src_hash(const char* mod_dir, openpete_sha256_ctx* hc) {
    src_fold to = { mod_dir, hc };
    openpete_mod_walk(mod_dir, "src", fold_file, &to);
}
