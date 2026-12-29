/* state_card_test - whether a savestate's card counts as the ordinary card of
 * an install in another folder (core/record/state_card.c).
 *
 * One case admits a state; each further row changes one condition of it and
 * must get the verdict of that condition alone.
 *
 * Usage: state_card_test DIR   (an existing folder the test may write in) */

#include "state_card.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#define MKDIR(p) mkdir(p, 0755)
#endif

static int s_failed = 0;

/** @brief Count and print a verdict that is not the wanted one. */
static void want(const char* what, int got, int wanted) {
    if (got == wanted) return;
    printf("FAIL: %s: %d, wanted %d\n", what, got, wanted);
    s_failed++;
}

/** @brief Write a file of n bytes, or remove it when image is NULL. */
static void put(const char* path, const uint8_t* image, size_t n) {
    remove(path);
    if (!image) return;
    FILE* f = fopen(path, "wb");
    if (!f || fwrite(image, 1, n, f) != n) want(path, 0, 1);
    if (f) fclose(f);
}

/** @brief Fill a card image: one two-block file, one deleted file, the rest free. */
static void card(uint8_t* c) {
    memset(c, 0, STATE_CARD_IMAGE_BYTES);
    c[0] = 'M'; c[1] = 'C';
    for (int i = 1; i <= 15; i++) { c[i * 128] = 0xA0; c[i * 128 + 8] = c[i * 128 + 9] = 0xFF; }
    c[128] = 0x51; c[128 + 5] = 0x40; c[128 + 8] = 1; c[128 + 9] = 0;
    memcpy(c + 128 + 10, "BASCUS-94425SP2RR", 18);
    c[256] = 0x53;
    c[384] = 0xA1; c[384 + 5] = 0x20;
    memcpy(c + 384 + 10, "BASCUS-DELETED", 15);
}

/** @brief Copy a card's directory as the kernel caches it: a deleted file's block is free. */
static void cache(uint8_t* dir, const uint8_t* c) {
    for (int i = 0; i < STATE_CARD_DIR_ENTRIES; i++)
        memcpy(dir + i * STATE_CARD_DIR_ENTRY, c + (i + 1) * 128, STATE_CARD_DIR_ENTRY);
    dir[2 * STATE_CARD_DIR_ENTRY] = 0xA0;
}

/** @brief Paths: equal text, the case and separators of Windows, and which path is an ordinary card. */
static void paths(void) {
    want("same text", state_card_path_same("/a/cards/card1.mcr", "/a/cards/card1.mcr", 0), 1);
    want("case, Linux", state_card_path_same("/a/Cards/card1.mcr", "/a/cards/card1.mcr", 0), 0);
    want("case, Windows", state_card_path_same("C:\\Games\\cards\\card1.mcr", "c:\\games\\Cards\\CARD1.mcr", 1), 1);
    want("separators, Windows", state_card_path_same("C:/g/cards/card1.mcr", "C:\\g\\cards\\card1.mcr", 1), 1);
    want("separators, Linux", state_card_path_same("a\\b", "a/b", 0), 0);
    want("a longer path", state_card_path_same("C:\\g", "C:\\g\\h", 1), 0);
    want("ordinary", state_card_is_ordinary("/a/cards/card1.mcr", 0, 0), 1);
    want("ordinary, slot 2", state_card_is_ordinary("/a/cards/card2.mcr", 1, 0), 1);
    want("the other slot's", state_card_is_ordinary("/a/cards/card2.mcr", 0, 0), 0);
    want("another folder's name", state_card_is_ordinary("/a/mycards/card1.mcr", 0, 0), 0);
    want("another file's name", state_card_is_ordinary("/a/cards/mycard1.mcr", 0, 0), 0);
    want("ordinary, Windows", state_card_is_ordinary("D:\\x\\Cards/Card1.MCR", 0, 1), 1);
    want("a Windows path, Linux", state_card_is_ordinary("D:\\x\\cards\\card1.mcr", 0, 0), 0);
    want("no path", state_card_is_ordinary("", 0, 0), 0);
}

/** @brief The old file: each part of it that counts, one byte apart, and the one that does not. */
static void old_files(const state_card_case_t* ok, const char* root, const char* old) {
    static uint8_t file[STATE_CARD_IMAGE_BYTES + 1], blank[STATE_CARD_IMAGE_BYTES];
    static const struct { int frame, verdict; const char* what; } k_rows[] = {
        { 0, STATE_CARD_TWO, "frame 0 differs" },     { 1, STATE_CARD_TWO, "a directory frame differs" },
        { 62, STATE_CARD_TWO, "frame 62 differs" },   { 63, STATE_CARD_SAME, "the frame a card check writes differs" },
        { 64, STATE_CARD_TWO, "frame 64 differs" },   { 1023, STATE_CARD_TWO, "the last frame differs" },
    };
    state_card_case_t k = *ok;
    k.old_path = old;
    memcpy(file, ok->image, STATE_CARD_IMAGE_BYTES);
    put(old, file, STATE_CARD_IMAGE_BYTES);
    want("copied, both files equal", state_card_judge(&k), STATE_CARD_SAME);
    for (size_t i = 0; i < sizeof k_rows / sizeof k_rows[0]; i++) {
        file[k_rows[i].frame * 128 + 100] ^= 1;
        put(old, file, STATE_CARD_IMAGE_BYTES);
        want(k_rows[i].what, state_card_judge(&k), k_rows[i].verdict);
        file[k_rows[i].frame * 128 + 100] ^= 1;
    }
    put(old, file, STATE_CARD_IMAGE_BYTES - 1);
    want("the old file is shorter", state_card_judge(&k), STATE_CARD_TWO);
    put(old, file, STATE_CARD_IMAGE_BYTES + 1);
    want("the old file is longer", state_card_judge(&k), STATE_CARD_TWO);

    put(old, file, STATE_CARD_IMAGE_BYTES);
    k.live = OPENPETE_CARD_NO_FILE; k.image = NULL;
    want("the old card exists, the new has no file", state_card_judge(&k), STATE_CARD_BLANK);
    k.live = OPENPETE_CARD_IMAGE; k.image = blank;
    want("the new is not formatted", state_card_judge(&k), STATE_CARD_BLANK);
    for (int i = 1; i <= 15; i++) blank[i * 128] = i == 3 ? 0xA1 : 0xA0;
    want("the new holds no save, one deleted", state_card_judge(&k), STATE_CARD_BLANK);
    blank[15 * 128] = 0x51;
    want("the new holds one save", state_card_judge(&k), STATE_CARD_TWO);
    put(old, NULL, 0);
#ifndef _WIN32
    char deep[700];
    k = *ok; k.old_path = deep;
    snprintf(deep, sizeof deep, "%s/%0300d/cards/card1.mcr", root, 0);
    want("the old file cannot be opened", state_card_judge(&k), STATE_CARD_OLD_NO_READ);
    k.old_path = old;
    (void)MKDIR(old);
    want("the old file cannot be read", state_card_judge(&k), STATE_CARD_OLD_NO_READ);
    remove(old);
#else
    (void)root;
#endif
}

/** @brief The state's directory against the card's: each part of an entry that counts, and the leftovers that do not. */
static void directories(const state_card_case_t* ok) {
    static const struct { int entry, at; uint8_t value; int differs; const char* what; } k_rows[] = {
        { 0, 10, 'X', 1, "another name" },            { 0, 5, 0x20, 1, "another size" },
        { 0, 8, 2, 1, "another block chain" },        { 0, 0, 0x52, 1, "another state of a used block" },
        { 5, 0, 0x51, 1, "a file more" },             { 14, 0, 0x51, 1, "a file more in the last block" },
        { 0, 0, 0xA0, 1, "a file less" },             { 3, 12, 'x', 0, "a free entry's leftover name" },
    };
    uint8_t dir[STATE_CARD_DIR_BYTES];
    state_card_case_t k = *ok;
    k.dir = dir;
    for (size_t i = 0; i < sizeof k_rows / sizeof k_rows[0]; i++) {
        memcpy(dir, ok->dir, sizeof dir);
        dir[k_rows[i].entry * STATE_CARD_DIR_ENTRY + k_rows[i].at] = k_rows[i].value;
        want(k_rows[i].what, state_card_dir_differs(dir, ok->image), k_rows[i].differs);
        want(k_rows[i].what, state_card_judge(&k), k_rows[i].differs ? STATE_CARD_MAYBE_OTHER : STATE_CARD_SAME);
    }
    want("saves in the state, no file here", state_card_dir_differs(ok->dir, NULL), 1);
    memset(dir, 0, sizeof dir);
    want("no directory in the state", state_card_dir_differs(dir, ok->image), 0);
    want("no directory in a moved state", state_card_judge(&k), STATE_CARD_MAYBE_OTHER);
    for (int i = 0; i < STATE_CARD_DIR_ENTRIES; i++) dir[i * STATE_CARD_DIR_ENTRY] = 0xA0;
    want("an empty card in the state, no file here", state_card_dir_differs(dir, NULL), 0);
}

/** @brief The rule: the case that is admitted, and each condition alone false. */
static void rule(const char* root) {
    static uint8_t live[STATE_CARD_IMAGE_BYTES];
    uint8_t dir[STATE_CARD_DIR_BYTES];
    char folder[600], old[700], gone[700], named[700];
    snprintf(folder, sizeof folder, "%s/cards", root);
    (void)MKDIR(folder);
    snprintf(old, sizeof old, "%s/card1.mcr", folder);
    snprintf(named, sizeof named, "%s/mine.mcr", folder);
    snprintf(gone, sizeof gone, "%s/no-such-folder/cards/card1.mcr", root);
    card(live);
    cache(dir, live);
    const state_card_case_t ok = { .old_path = gone, .slot = 0, .ordinary = 1, .live = OPENPETE_CARD_IMAGE, .image = live, .dir = dir };
    state_card_case_t k = ok;
    want("moved, the old file gone", state_card_judge(&k), STATE_CARD_SAME);

    k.ordinary = 0;
    want("the live card is named by --card1", state_card_judge(&k), STATE_CARD_ELSEWHERE);
    k = ok; k.old_path = named;
    want("the state's card has a name of its own", state_card_judge(&k), STATE_CARD_ELSEWHERE);
    k = ok; k.slot = 1;
    want("the state's card is the other slot's", state_card_judge(&k), STATE_CARD_ELSEWHERE);
    k = ok; k.live = OPENPETE_CARD_UNREADABLE; k.image = NULL;
    want("the live file is no card", state_card_judge(&k), STATE_CARD_NO_READ);

    old_files(&ok, root, old);
    directories(&ok);
}

int main(int argc, char** argv) {
    if (argc != 2) return 64;
    (void)MKDIR(argv[1]);
    paths();
    rule(argv[1]);
    if (!s_failed) printf("state_card_test: PASS\n");
    return s_failed ? 1 : 0;
}
