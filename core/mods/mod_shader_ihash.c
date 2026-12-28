/* mod_shader_ihash.c - the shader interface hash a prebuilt module must
 * match (see mod_shader_ihash.h).
 *
 * The digest runs over a stream of records, each ended by a NUL:
 *
 *     \f<file name>       a file, then its tokens, or \v when it is absent
 *     <token>             one per token, a directive's among them
 *     \t                  after the name in `#define F(`
 *     \n                  the end of a directive
 *
 * Files follow in the order they are first reached, the contract file
 * first; behind a material contract's stands the engine's block, as a file
 * of its name. No GLSL token holds a control character, so two token sequences
 * never give one stream. */

#include "mod_shader_ihash.h"
#include "mod_shader_released.h"
#include "mod_glsl.h"
#include "mod_glsl_tokens.h"
#include "mod_spv_reflect.h"
#include "mod_twin.h"
#include "../host/sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Files followed and conditionals nested in one file; an include past the
 * first bound counts by its name alone, a conditional past the second with
 * all its groups. */
#define IHASH_FILES_MAX 64
#define IHASH_NEST_MAX  32

/* The post-process contract, which declares the engine's block. */
static const char k_api[] = "openpete_shader_api.glsl";

typedef struct {
    openpete_sha256_ctx hc;
    char names[IHASH_FILES_MAX][128];   /* files reached, in order */
    int  n;
} ihash_t;

/* The groups of one conditional. An undecided one is hashed whole, its
 * directives included; of a decided one only the live group is. */
enum { GROUPS_UNDECIDED, GROUP_LIVE, GROUP_DEAD, GROUPS_DONE };

typedef struct {
    unsigned char level[IHASH_NEST_MAX];
    int depth;
} cond_t;

/* One directive line: its keyword and first argument. */
typedef struct {
    tok_t word, arg;
    int   n;            /* tokens after the `#` */
} dir_t;

/** @brief Feed one record to the digest: the bytes and a NUL. */
static void feed(ihash_t* h, const char* s, size_t n) {
    openpete_sha256_update(&h->hc, s, n);
    openpete_sha256_update(&h->hc, "", 1);
}

/** @brief Join continued lines in place: a backslash before a line ending goes with it. */
static void join_lines(char* text) {
    char* w = text;
    for (const char* p = text; *p;) {
        const size_t eol = p[0] != '\\' ? 0 : p[1] == '\n' ? 2 : p[1] == '\r' && p[2] == '\n' ? 3 : 0;
        if (eol) p += eol;
        else *w++ = *p++;
    }
    *w = '\0';
}

/** @brief Return the length of the quoted string or comment at a position, 0 when neither starts there.
 *
 * A string ends at its closing quote or before the line's end, a line
 * comment before the line's end, a block comment after its closing mark or
 * at the text's end.
 * @param p The position.
 * @param comment Receives whether it is a comment. */
static size_t span_len(const char* p, int* comment) {
    *comment = p[0] == '/' && (p[1] == '/' || p[1] == '*');
    if (*p == '"') {
        const size_t n = 1 + strcspn(p + 1, "\"\n");
        return n + (p[n] == '"');
    }
    if (!*comment) return 0;
    if (p[1] == '/') return strcspn(p, "\n");
    const char* end = strstr(p + 2, "*/");
    return end ? (size_t)(end + 2 - p) : strlen(p);
}

/** @brief Take the comments out of a text in place, each replaced by one space; strings keep their bytes. */
static void drop_comments(char* text) {
    char* w = text;
    for (const char* p = text; *p;) {
        int comment;
        const size_t n = span_len(p, &comment);
        if (comment) {
            *w++ = ' ';
        } else {
            memmove(w, p, n ? n : 1);
            w += n ? n : 1;
        }
        p += n ? n : 1;
    }
    *w = '\0';
}

/** @brief Read the token at or after a position of a directive line.
 *
 * @param p The position; moved past the token.
 * @param end The line's end.
 * @param t Receives the token.
 * @return 1, or 0 when none is left. */
static int dir_next(const char** p, const char* end, tok_t* t) {
    while (*p < end) {
        t->s = *p;
        t->kind = tok_at(*p, 0, &t->len);
        *p += t->len;
        if (t->kind != TK_WS) return 1;
    }
    return 0;
}

/** @brief Read a directive line's keyword, first argument and token count. */
static dir_t dir_read(const tok_t* line) {
    dir_t d;
    memset(&d, 0, sizeof d);
    const char* p = line->s + 1;
    const char* const end = line->s + line->len;
    for (tok_t t; dir_next(&p, end, &t); d.n++) {
        if (d.n == 0) d.word = t;
        else if (d.n == 1) d.arg = t;
    }
    return d;
}

/** @brief Return whether a token names a macro only the engine defines, in a compile that never makes a stock module. */
static int engine_macro(const tok_t* t) {
    static const char k_define[] = "#define ";
    static const char* const k_preambles[] = {
        OPENPETE_MOD_GLSL_TERRAIN_PREAMBLE, OPENPETE_MOD_GLSL_PORTAL_PREAMBLE,
        OPENPETE_MOD_GLSL_ACTOR_PREAMBLE, OPENPETE_MOD_TWIN_PREAMBLE,
        "#define OP_FILTER_FORM 1\n",   /* ahead of a mod's texture filter (psx_tap_form.glsl) */
    };
    for (size_t i = 0; i < sizeof k_preambles / sizeof *k_preambles; i++) {
        const char* const name = k_preambles[i] + sizeof k_define - 1;
        if (t->len == strcspn(name, " ") && memcmp(t->s, name, t->len) == 0) return 1;
    }
    return 0;
}

/** @brief Return whether the text at the current position is dead: some enclosing conditional is in a group the stock profile never compiles. */
static int cond_dead(const cond_t* c) {
    for (int i = 0; i < c->depth && i < IHASH_NEST_MAX; i++)
        if (c->level[i] == GROUP_DEAD || c->level[i] == GROUPS_DONE) return 1;
    return 0;
}

/** @brief Enter a conditional: decided for a plain `#ifdef` or `#ifndef` of an engine macro, else undecided.
 *
 * @return 1 when decided. */
static int cond_open(cond_t* c, const dir_t* d) {
    int level = GROUPS_UNDECIDED;
    if (d->n == 2 && engine_macro(&d->arg))
        level = tok_is(&d->word, "ifdef") ? GROUP_DEAD : tok_is(&d->word, "ifndef") ? GROUP_LIVE : level;
    if (c->depth < IHASH_NEST_MAX) c->level[c->depth] = (unsigned char)level;
    c->depth++;
    return level != GROUPS_UNDECIDED && c->depth <= IHASH_NEST_MAX;
}

/** @brief Pass an `#else` or `#elif` of the innermost conditional.
 *
 * An `#elif` after a dead group leaves an undecided rest.
 * @return 1 when the directive belongs to a decided conditional and is not hashed. */
static int cond_next(cond_t* c, int is_else) {
    if (c->depth == 0 || c->depth > IHASH_NEST_MAX) return 0;
    unsigned char* const level = &c->level[c->depth - 1];
    if (*level == GROUP_DEAD) *level = is_else ? GROUP_LIVE : GROUPS_UNDECIDED;
    else if (*level == GROUP_LIVE) *level = GROUPS_DONE;
    return *level != GROUPS_UNDECIDED;
}

/** @brief Leave the innermost conditional; returns 1 when it was decided. */
static int cond_close(cond_t* c) {
    if (c->depth == 0) return 0;
    c->depth--;
    return c->depth < IHASH_NEST_MAX && c->level[c->depth] != GROUPS_UNDECIDED;
}

/** @brief Pass a conditional directive; any other changes nothing.
 *
 * @return 1 when the directive itself is not hashed. */
static int cond_pass(cond_t* c, const dir_t* d) {
    if (tok_is(&d->word, "if") || tok_is(&d->word, "ifdef") || tok_is(&d->word, "ifndef"))
        return cond_open(c, d);
    if (tok_is(&d->word, "else") || tok_is(&d->word, "elif"))
        return cond_next(c, tok_is(&d->word, "else"));
    return tok_is(&d->word, "endif") ? cond_close(c) : 0;
}

/** @brief Add a file to those reached, once. */
static void reach(ihash_t* h, const char* name, size_t len) {
    if (len >= sizeof h->names[0]) return;
    for (int i = 0; i < h->n; i++)
        if (strncmp(h->names[i], name, len) == 0 && h->names[i][len] == '\0') return;
    if (h->n == IHASH_FILES_MAX) return;
    memcpy(h->names[h->n], name, len);
    h->names[h->n++][len] = '\0';
}

/** @brief Hash one live directive line and follow its include. */
static void hash_directive(ihash_t* h, const tok_t* line, const dir_t* d) {
    const char* p = line->s;
    const char* const end = line->s + line->len;
    const int is_define = tok_is(&d->word, "define");
    for (tok_t t; dir_next(&p, end, &t);) {
        feed(h, t.s, t.len);
        if (is_define && t.s == d->arg.s && p < end && *p == '(') feed(h, "\t", 1);
    }
    feed(h, "\n", 1);
    if (!tok_is(&d->word, "include") || !d->arg.s) return;
    const char close = *d->arg.s == '<' ? '>' : '"';
    const char* const name = d->arg.s + 1;
    const char* const stop = name < end ? (const char*)memchr(name, close, (size_t)(end - name)) : NULL;
    if (stop) reach(h, name, (size_t)(stop - name));
}

/** @brief Read one staged shader and split it into tokens.
 *
 * @param sdk_dir The staged SDK root.
 * @param name The file's name.
 * @param text Receives the malloc'd text the tokens point into, NULL when the file does not read.
 * @param tk Receives the tokens; none without a text.
 * @return 0, or -1 when an allocation fails. */
static int file_tokens(const char* sdk_dir, const char* name, char** text, toks_t* tk) {
    char path[OPENPETE_MOD_GLSL_PATH_MAX * 2 + 130];
    snprintf(path, sizeof path, "%.1000s/shaders/%.127s", sdk_dir, name);
    memset(tk, 0, sizeof *tk);
    *text = openpete_mod_glsl_read_file(path, NULL);
    if (!*text) return 0;
    join_lines(*text);
    drop_comments(*text);
    return tokenise(*text, tk);
}

/** @brief Hash the declaration of the engine's block, which a material declares itself: its text from `layout` to the `;` behind its members.
 *
 * @return 0, or -1 when an allocation fails. */
static int hash_engine_block(ihash_t* h, const char* sdk_dir) {
    static const char k_block[] = "op_engine_ubo";
    char* text;
    toks_t tk;
    const int rc = file_tokens(sdk_dir, k_api, &text, &tk);
    int from = 0, at = 0;
    while (rc == 0 && at < tk.n && !tok_is(&tk.v[at], k_block)) {
        if (tok_is(&tk.v[at], "layout")) from = at;
        at++;
    }
    openpete_sha256_update(&h->hc, "\f", 1);
    feed(h, k_block, sizeof k_block - 1);
    if (at == tk.n) feed(h, "\v", 1);
    for (int i = from, closed = 0; at < tk.n && i < tk.n; i++) {
        if (tk.v[i].kind == TK_WS) continue;
        feed(h, tk.v[i].s, tk.v[i].len);
        closed |= tok_is(&tk.v[i], "}");
        if (closed && tok_is(&tk.v[i], ";")) break;
    }
    free(tk.v);
    free(text);
    return rc;
}

/** @brief Hash one file of the interface by name and live tokens, and add the files it includes.
 *
 * @return 0, or -1 when an allocation fails. */
static int hash_file(ihash_t* h, const char* sdk_dir, const char* name) {
    char* text;
    toks_t tk;
    const int rc = file_tokens(sdk_dir, name, &text, &tk);
    openpete_sha256_update(&h->hc, "\f", 1);
    feed(h, name, strlen(name));
    if (!text) feed(h, "\v", 1);
    cond_t cond = { { 0 }, 0 };
    for (int i = 0; rc == 0 && i < tk.n; i++) {
        const tok_t* t = &tk.v[i];
        if (t->kind == TK_WS) continue;
        if (t->kind != TK_DIR) {
            if (!cond_dead(&cond)) feed(h, t->s, t->len);
            continue;
        }
        const dir_t d = dir_read(t);
        if (!cond_pass(&cond, &d) && !cond_dead(&cond)) hash_directive(h, t, &d);
    }
    free(tk.v);
    free(text);
    return rc;
}

int openpete_mod_shader_interface_of(int stage, const uint32_t* words, size_t n) {
    static const char k_decal_block[] = "OP_DECAL_PC";
    if (openpete_mod_spv_has_name(words, n, k_decal_block, sizeof k_decal_block)) return OPENPETE_MOD_IFACE_DECAL;
    return stage == OPENPETE_MOD_GLSL_STAGE_VERT || openpete_mod_spv_has_push_constants(words, n)
        ? OPENPETE_MOD_IFACE_MATERIAL : OPENPETE_MOD_IFACE_POSTFX;
}

int openpete_mod_shader_interface_hash(const char* sdk_dir, int iface, char out_hex[65]) {
    static const char* const k_contract[OPENPETE_MOD_IFACE_N] = {
        [OPENPETE_MOD_IFACE_POSTFX] = k_api,
        [OPENPETE_MOD_IFACE_MATERIAL] = "openpete_psx_material.glsl",
        [OPENPETE_MOD_IFACE_DECAL] = "openpete_psx_decal.glsl",
    };
    out_hex[0] = '\0';
    ihash_t* h = (ihash_t*)malloc(sizeof *h);
    if (!h) return -1;
    h->n = 0;
    openpete_sha256_init(&h->hc);
    const uint32_t revision = OPENPETE_MOD_IFACE_REVISION;
    openpete_sha256_update(&h->hc, &revision, sizeof revision);
    reach(h, k_contract[iface], strlen(k_contract[iface]));
    int rc = 0;
    for (int i = 0; i < h->n && rc == 0; i++) rc = hash_file(h, sdk_dir, h->names[i]);
    if (rc == 0 && iface != OPENPETE_MOD_IFACE_POSTFX) rc = hash_engine_block(h, sdk_dir);
    if (rc == 0) {
        uint8_t digest[32];
        openpete_sha256_final(&h->hc, digest);
        openpete_sha256_hex(digest, out_hex);
    }
    free(h);
    return rc;
}

int openpete_mod_shader_interface_serves(const char* sidecar, const char* now) {
    if (strcmp(sidecar, now) == 0) return 1;
    for (size_t i = 0; i < sizeof k_released / sizeof *k_released; i++)
        if (strcmp(sidecar, k_released[i].sidecar) == 0 && strcmp(now, k_released[i].now) == 0) return 1;
    return 0;
}
