/* state_card.c - whether a savestate's card is the ordinary card of an
 * install that lay in another folder. See state_card.h. */

#include "state_card.h"
#include "openpete_paths.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

/** @brief Map a path byte to the one it compares as: on Windows a slash to a backslash and an ASCII capital to its small letter. */
static char fold(char c, int windows) {
    if (!windows) return c;
    if (c == '/') return '\\';
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

typedef char dir_size_check[STATE_CARD_DIR_ENTRIES * STATE_CARD_DIR_ENTRY == STATE_CARD_DIR_BYTES ? 1 : -1];

/** @brief Report whether two texts of n bytes compare equal as paths. */
static int same_bytes(const char* a, const char* b, size_t n, int windows) {
    for (size_t i = 0; i < n; i++)
        if (fold(a[i], windows) != fold(b[i], windows)) return 0;
    return 1;
}

int state_card_path_same(const char* a, const char* b, int windows) {
    const size_t n = strlen(a);
    if (n == strlen(b) && same_bytes(a, b, n, windows)) return 1;
#ifdef _WIN32
    if (windows) return openpete_paths_same_text(a, b);
#endif
    return 0;
}

int state_card_is_ordinary(const char* path, int slot, int windows) {
    char leaf[24];
    const int len = snprintf(leaf, sizeof leaf, "/cards/card%d.mcr", slot + 1);
    const size_t n = (size_t)len, have = strlen(path);
    return have > n && same_bytes(path + have - n, leaf, n, windows);
}

/** @brief Report whether the state's kernel RAM holds a directory: the card load marks every entry used or free, and neither mark is 0. */
static int dir_held(const uint8_t* dir) {
    for (int i = 0; i < (int)STATE_CARD_DIR_BYTES; i++)
        if (dir[i]) return 1;
    return 0;
}

/** @brief Report whether a directory entry's block belongs to a file: first, middle or last. */
static int entry_used(const uint8_t* e) { return e[0] >= 0x51 && e[0] <= 0x53; }

/** @brief Report whether two directory entries say the same: both free, or the same state, size, next block and name.
 *
 * A free entry keeps the size and name of the file deleted from it on the
 * card, and not always in the kernel's copy, so nothing else of it counts. */
static int entry_same(const uint8_t* a, const uint8_t* b) {
    if (!entry_used(a) || !entry_used(b)) return entry_used(a) == entry_used(b);
    return a[0] == b[0] && memcmp(a + 4, b + 4, 6) == 0 && strncmp((const char*)a + 10, (const char*)b + 10, 20) == 0;
}

/** @brief Return a card's directory entry; no image stands for a card with every block free. */
static const uint8_t* card_entry(const uint8_t* image, int i) {
    static const uint8_t k_free[STATE_CARD_DIR_ENTRY] = { 0xA0 };
    return image ? image + (i + 1) * 128 : k_free;
}

/** @brief Report whether a card holds a save file; one with no file on the host, unformatted or empty holds none. */
static int holds_saves(const uint8_t* image) {
    for (int i = 0; i < STATE_CARD_DIR_ENTRIES; i++)
        if (entry_used(card_entry(image, i))) return 1;
    return 0;
}

int state_card_dir_differs(const uint8_t* dir, const uint8_t* image) {
    if (!dir_held(dir)) return 0;
    for (int i = 0; i < STATE_CARD_DIR_ENTRIES; i++)
        if (!entry_same(dir + i * STATE_CARD_DIR_ENTRY, card_entry(image, i))) return 1;
    return 0;
}

/** @brief Report whether an open file is a card that equals an image outside the frame a card check writes, which holds no save. */
static int file_is(FILE* f, const uint8_t* image) {
    uint8_t frame[128];
    for (int i = 0; i < STATE_CARD_IMAGE_BYTES / 128; i++)
        if (fread(frame, 1, sizeof frame, f) != sizeof frame ||
            (i != 63 && memcmp(frame, image + i * 128, sizeof frame) != 0)) return 0;
    return fgetc(f) == EOF;
}

/** @brief Compare the file at the state's path with the live card.
 *
 * @param path The state's path.
 * @param image The live card, or NULL when it has no file.
 * @return STATE_CARD_SAME when the file is gone or is the same card, STATE_CARD_TWO when it is another, STATE_CARD_BLANK when it is another and the live card holds no save, STATE_CARD_OLD_NO_READ when it cannot be read. */
static state_card_verdict_t old_file(const char* path, const uint8_t* image) {
    errno = 0;
    FILE* f = fopen(path, "rb");
    if (!f) return (errno == ENOENT || errno == ENOTDIR) ? STATE_CARD_SAME : STATE_CARD_OLD_NO_READ;
    const int same = image && file_is(f, image);
    const int bad = ferror(f);
    fclose(f);
    if (bad) return STATE_CARD_OLD_NO_READ;
    if (same) return STATE_CARD_SAME;
    return holds_saves(image) ? STATE_CARD_TWO : STATE_CARD_BLANK;
}

state_card_verdict_t state_card_judge(const state_card_case_t* k) {
    if (!k->ordinary || !state_card_is_ordinary(k->old_path, k->slot, k->windows))
        return STATE_CARD_ELSEWHERE;
    if (k->live == OPENPETE_CARD_UNREADABLE) return STATE_CARD_NO_READ;
    const state_card_verdict_t old = old_file(k->old_path, k->image);
    if (old != STATE_CARD_SAME) return old;
    return !dir_held(k->dir) || state_card_dir_differs(k->dir, k->image) ? STATE_CARD_MAYBE_OTHER : STATE_CARD_SAME;
}
