/* tests/unit/mod_config_write_test.c - openpete_mods_config_write on disk: an
 * edit keeps every other byte of config.toml, an absent file is created, and
 * a file that exists and cannot be read (mode 0200) is left as it is. The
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

    FILE* f = fopen(s_path, "wb");
    if (!f || fputs(before, f) < 0 || fclose(f) != 0) { fprintf(stderr, "FAIL cannot write %s\n", s_path); return 1; }
    if (geteuid() == 0) printf("running as root: an unreadable file is not tested\n");
    else {
        (void)chmod(s_path, 0200);
        apply("unreadable", dir, -1);
        (void)chmod(s_path, 0600);
        expect("unreadable", before);
    }
    apply("readable", dir, 0);
    expect("readable", after);
    (void)remove(s_path);
    if (s_fail) return 1;
    printf("mod_config_write_test: OK\n");
    return 0;
}
