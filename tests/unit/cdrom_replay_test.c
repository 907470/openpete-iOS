/* tests/unit/cdrom_replay_test.c - which of the reference's recorded drive
 * commands answers a command of libcd's, when libcd on the reference started a
 * read a second time and openpete's does not. argv[1] is a path to write beside. */
#include "openpete_cdrom_mmio.h"

#include <stdio.h>
#include <string.h>

/* What cdrom_mmio.c asks of the program around it. */
int g_cdNumFrames = 0;
static uint32_t s_record = 7;
int openpete_sched_active(void) { return 1; }
uint32_t openpete_sched_current_record(void) { return s_record; }
void openpete_sched_fail(const char* fmt, ...) { (void)fmt; }

static int s_fail = 0;

/** @brief Print a failed check and mark the test failed.
 * @param ok The check's result.
 * @param what What was checked. */
static void check(int ok, const char* what) {
    if (ok) return;
    printf("FAIL: %s\n", what);
    s_fail = 1;
}

/** @brief Send a command and check the VBLANK of the answer it takes.
 * @param cmd The command.
 * @param n Its parameter count.
 * @param a Its first parameter byte.
 * @param b The second.
 * @param c The third.
 * @param vbl The VBLANK of its row's last interrupt, 0 for no answer.
 * @param what What was checked. */
static void sent(uint8_t cmd, uint8_t n, uint8_t a, uint8_t b, uint8_t c, uint32_t vbl, const char* what) {
    const openpete_libcd_command_t command = {cmd, n, {a, b, c, 0}};
    uint8_t out[16];
    uint32_t got = 0;
    const int hit = openpete_cdrom_mmio_libcd_response(&command, out, &got);
    const uint32_t at = hit ? openpete_cdrom_mmio_libcd_last_done_vbl() : 0u;
    if (at != vbl) printf("command %02X answered from VBLANK %u, expected %u\n", cmd, at, vbl);
    check(at == vbl, what);
}

/* Two reads of one record. The game pauses while the drive still seeks for the
 * first and the drive refuses, so libcd sets the position again and repeats the
 * mode and the read. Every response arrives one VBLANK after its command, a
 * read's first data two after. The first row is the BIOS's own, sent from ROM at
 * the boot. */
static const char ROWS[] =
    "psxtrace-cdirq 1 build=0\n"
    "C 0 7 90 0xBFC04D3C 0x0E 1 80\nI 0 7 91 3 1 02\n"
    "C 1 7 100 0x80064EA8 0x0E 1 80\nI 0 7 101 3 1 02\n"
    "C 2 7 101 0x80064EA8 0x02 3 01 21 07\nI 1 7 102 3 1 02\n"
    "C 3 7 102 0x80064EA8 0x0E 1 A0\nI 2 7 103 3 1 02\n"
    "C 4 7 103 0x80064EA8 0x06 0\nI 3 7 104 3 1 02\n"
    "C 5 7 104 0x80064EA8 0x09 0\nI 4 7 105 5 2 03 80\n"
    "C 6 7 105 0x80064EA8 0x09 0\nI 5 7 106 5 2 03 80\n"
    "C 7 7 106 0x80064EA8 0x02 3 01 21 07\nI 6 7 107 3 1 02\n"
    "C 8 7 107 0x80064EA8 0x0E 1 A0\nI 7 7 108 3 1 02\n"
    "C 9 7 108 0x80064EA8 0x06 0\nI 8 7 109 3 1 02\nI 9 7 110 1 1 22\n"
    "C 10 7 111 0x80064EA8 0x09 0\nI 10 7 112 3 1 22\n"
    "C 11 7 120 0x80064EA8 0x0E 1 80\nI 11 7 121 3 1 02\n"
    "C 12 7 121 0x80064EA8 0x02 3 01 24 71\nI 12 7 122 3 1 02\n"
    "C 13 7 122 0x80064EA8 0x0E 1 A0\nI 13 7 123 3 1 02\n"
    "C 14 7 123 0x80064EA8 0x06 0\nI 14 7 124 3 1 02\nI 15 7 125 1 1 22\n"
    "C 15 8 130 0x80064EA8 0x09 0\nI 16 8 131 3 1 22\n"
    "C 16 9 140 0x80064EA8 0x09 0\n"
    "C 17 9 140 0x80064EA8 0x0E 1 80\nI 17 9 141 3 1 02\n"
    "C 18 9 150 0x80064EA8 0x09 0\nI 18 9 151 3 1 22\n"
    "# commands=19 interrupts=20 reads=0 records=10\n";

/** @brief Run every case.
 *
 * The summary's count of the commands answered, passed over and left is
 * checked by the test's PASS_REGULAR_EXPRESSION: together they are the
 * library's eighteen.
 * @param argc Argument count.
 * @param argv argv[1] is the path the sidecar is written beside.
 * @return 0 when all hold. */
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    char path[4096];
    snprintf(path, sizeof(path), "%s.cdirq", argv[1]);
    FILE* f = fopen(path, "wb");
    if (!f) return 2;
    fputs(ROWS, f);
    fclose(f);
    openpete_cdrom_mmio_set_raw_pc_min(0xFFFFFFFFu);
    check(openpete_cdrom_mmio_open(argv[1]) == 1, "the sidecar is read");

    /* The first read as openpete sends it: once. */
    sent(0x0E, 1, 0x80, 0, 0, 101, "the game's mode");
    sent(0x02, 3, 0x01, 0x21, 0x07, 102, "the game's position");
    openpete_cdrom_mmio_libcd_pass_before(102);
    sent(0x0E, 1, 0xA0, 0, 0, 103, "the read's mode");
    sent(0x06, 0, 0, 0, 0, 104, "the read");
    /* The second. The repeated commands lie between them. */
    sent(0x0E, 1, 0x80, 0, 0, 121, "the next mode is the game's, not the repeated read's");
    sent(0x02, 3, 0x01, 0x24, 0x71, 122, "the next position is its own, not the repeated one");
    openpete_cdrom_mmio_libcd_pass_before(122);
    sent(0x0E, 1, 0xA0, 0, 0, 123, "the next read's mode is not the repeated one");
    sent(0x06, 0, 0, 0, 0, 125, "the next read is not the repeated one");
    sent(0x09, 0, 0, 0, 0, 0, "a passed pause answers nothing");
    sent(0x02, 3, 0x01, 0x24, 0x71, 0, "a row answers once");

    s_record = 8;
    openpete_cdrom_mmio_libcd_pass_before(130);
    sent(0x09, 1, 0x01, 0, 0, 0, "another count of parameters is another command");
    sent(0x09, 0, 0, 0, 0, 131, "a command sent at the VBLANK stays");

    s_record = 9;
    sent(0x09, 0, 0, 0, 0, 0, "a pause the drive never answered gives no response");
    sent(0x0E, 1, 0x80, 0, 0, 141, "the mode sent in its place is answered");
    sent(0x09, 0, 0, 0, 0, 151, "the next pause meets its own row");

    openpete_cdrom_mmio_summary();
    remove(path);
    if (!s_fail) printf("cdrom_replay_test: PASS\n");
    return s_fail;
}
