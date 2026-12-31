/* tests/unit/mod_config_write_test.c - openpete_mods_config_write on disk: an
 * edit keeps every other byte of config.toml, an absent file is created, a
 * file that exists and cannot be read (mode 0200) is left as it is, and so is
 * one the edit would leave unparsable or without its value. The
 * argument names the directory to work in. POSIX only: chmod. */
#include "openpete_mods.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char s_path[600];
static int  s_fail;

/** @brief Check that config.toml holds exactly a text.
 * @param what The case, for the message.
 * @param want The text. */
static void expect(const char* what, const char* want)
{
    char got[512];
    FILE* f = fopen(s_path, "rb");
    const size_t n = f ? fread(got, 1, sizeof got - 1, f) : 0;
    if (f) fclose(f);
    got[n] = '\0';
    if (!strcmp(got, want)) return;
    fprintf(stderr, "FAIL %s: config.toml holds:\n%s\n", what, got);
    s_fail++;
}

/** @brief Apply one integer edit and check the result code.
 * @param what The case, for the message.
 * @param dir The mod directory.
 * @param rc The code expected. */
static void apply(const char* what, const char* dir, int rc)
{
    const openpete_mods_cfg_edit_t e = { .key = "chests.count", .type = 'i', .ival = 7 };
    const int got = openpete_mods_config_write(dir, "test", 1, &e);
    if (got == rc) return;
    fprintf(stderr, "FAIL %s: returned %d, expected %d\n", what, got, rc);
    s_fail++;
}

/** @brief Replace config.toml.
 * @param text Its new content. */
static void put(const char* text)
{
    FILE* f = fopen(s_path, "wb");
    if (f && fputs(text, f) >= 0 && fclose(f) == 0) return;
    fprintf(stderr, "FAIL cannot write %s\n", s_path);
    s_fail++;
}

/** @brief Files that spell the table or the key another way than the editor does: the value lands in the player's own line, or nothing changes. */
static void case_spellings(const char* dir)
{
    static const struct { const char *what, *before, *after; } rows[] = {   /* after NULL: refused */
        { "no final newline", "[chests]\nshut = true", "[chests]\nshut = true\ncount = 7\n" },
        { "no final newline, root table only", "shut = true", "shut = true\n\n[chests]\ncount = 7\n" },
        { "blanks in the header", "[ chests ]  # mine\ncount = 3\n", "[ chests ]  # mine\ncount = 7\n" },
        { "quoted header", "[\"chests\"]\ncount = 3\n", "[\"chests\"]\ncount = 7\n" },
        { "byte order mark", "\xEF\xBB\xBF[chests]\ncount = 3\n", "\xEF\xBB\xBF[chests]\ncount = 7\n" },
        { "inline table", "chests = { count = 3 }\n", NULL },
        { "dotted key", "chests.count = 3\n", NULL },
        { "quoted key", "[chests]\n\"count\" = 3\n", NULL },
        { "already broken", "[chests]\ncount = 3\ncount = 4\n", NULL },
        { "header text in a string", "note = \"\"\"\n[chests]\ncount = 3\n\"\"\"\n", NULL },
    };
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
        put(rows[i].before);
        apply(rows[i].what, dir, rows[i].after ? 0 : -1);
        expect(rows[i].what, rows[i].after ? rows[i].after : rows[i].before);
    }
}

/** @brief A float is written with as few digits as bring the same float back, so that a slider lets go of the value it had. */
static void case_floats(const char* dir)
{
    static const struct { float v; const char* text; } rows[] = {
        { 0.5f, "0.5" }, { 0.1f, "0.1" }, { 1.0f, "1.0" }, { 0.12345679f, "0.12345679" }, { 1.0f / 3.0f, "0.33333334" }, { 16777215.0f, "16777215.0" }, { 1e-7f, "1e-07" },
    };
    for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
        const openpete_mods_cfg_edit_t e = { .key = "look.soft", .type = 'd', .fval = (double)rows[i].v };
        char want[64];
        snprintf(want, sizeof want, "[look]\nsoft = %s\n", rows[i].text);
        put("[look]\nsoft = 0.0\n");
        if (openpete_mods_config_write(dir, "test", 1, &e) != 0) { fprintf(stderr, "FAIL %s is not written\n", rows[i].text); s_fail++; }
        expect(rows[i].text, want);
    }
}

/** @brief Runs the cases.
 * @param argc Two: the program and the directory.
 * @param argv The arguments.
 * @return 0 when all pass. */
int main(int argc, char** argv)
{
    const char* dir = argc > 1 ? argv[1] : "/tmp/mod_config_write_test.d";
    static const char before[] = "# mine\n[chests]\ncount = 3   # three\nshut = true\n";
    static const char after[]  = "# mine\n[chests]\ncount = 7   # three\nshut = true\n";
    (void)mkdir(dir, 0755);
    snprintf(s_path, sizeof s_path, "%s/config.toml", dir);
    (void)remove(s_path);

    apply("absent", dir, 0);
    expect("absent", "[chests]\ncount = 7\n");

    put(before);
    if (geteuid() == 0) printf("running as root: an unreadable file is not tested\n");
    else {
        (void)chmod(s_path, 0200);
        apply("unreadable", dir, -1);
        (void)chmod(s_path, 0600);
        expect("unreadable", before);
    }
    apply("readable", dir, 0);
    expect("readable", after);
    case_spellings(dir);
    case_floats(dir);
    (void)remove(s_path);
    if (s_fail) return 1;
    printf("mod_config_write_test: OK\n");
    return 0;
}
