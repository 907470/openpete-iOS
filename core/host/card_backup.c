/* card_backup.c - copies of a memory card, kept beside it. See
 * openpete_card_backup.h. */

#include "openpete_card_backup.h"
#include "openpete_atomic_file.h"
#include "openpete_error_ids.h"
#include "openpete_log.h"
#include "openpete_modsave.h"

#include <dirent.h>
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
  #include <direct.h>
  #define CB_MKDIR(path) _mkdir(path)
  #define CB_RMDIR(path) _rmdir(path)
#else
  #include <unistd.h>
  #define CB_MKDIR(path) mkdir((path), 0755)
  #define CB_RMDIR(path) rmdir(path)
#endif

#define CB_CARD_SIZE   OPENPETE_CARD_BYTES
#define CB_KEEP_NEWEST 64
#define CB_KEEP_DAYS   14
#define CB_KEEP_SHARED 8
#define CB_STAMP_LEN   17     /* YYYY-MM-DD-HHMMSS */
#define CB_DAY_LEN     10
#define CB_PATH_MAX    OP_ATOMIC_PATH_MAX
/* The part of CB_PATH_MAX kept free for what is appended to a folder's path. */
#define CB_PATH_ROOM   64

/* A card image and the save records that belong to it (openpete_modsave_path). */
typedef struct {
    const uint8_t* card;      /* CB_CARD_SIZE bytes */
    char*          rec;       /* malloc'd */
    size_t         rec_len;
    op_file_read_t rec_state;
} cb_image_t;

/* One backup of a card, as its folder's name gives it. */
typedef struct {
    char          stamp[CB_STAMP_LEN + 1];
    unsigned long n;
    int           whole;      /* its card file is there, or it cannot be told */
} cb_entry_t;

/* A folder of backups of one card and the backups in it, the newest first. */
typedef struct {
    char        dir[CB_PATH_MAX];
    const char* leaf;         /* the card file's name */
    int         newest, days; /* the backups kept: the newest, and the first of each of the latest days */
    cb_entry_t* e;
    size_t      count;
} cb_folder_t;

/* ---- files ---------------------------------------------------------------- */

/** @brief Read the save records beside a card file into an image, freeing the ones it held.
 * @param im The image.
 * @param card_path The card file, or the one of a backup. */
static void cb_read_records(cb_image_t* im, const char* card_path)
{
    char p[CB_PATH_MAX + 16];
    openpete_modsave_path(p, sizeof p, card_path);
    free(im->rec);
    im->rec_state = op_file_read_whole(p, &im->rec, &im->rec_len);
}

/** @brief Report whether a file holds exactly the CB_CARD_SIZE bytes of card, reading no further than the first difference. */
static int cb_file_equals(const char* path, const uint8_t* card)
{
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    uint8_t buf[4096];
    size_t at = 0, got;
    while ((got = fread(buf, 1, sizeof buf, f)) > 0) {
        if (got > CB_CARD_SIZE - at || memcmp(buf, card + at, got) != 0) break;
        at += got;
    }
    fclose(f);
    return got == 0 && at == CB_CARD_SIZE;
}

/* ---- the folder ------------------------------------------------------------ */

/** @brief Write the path of a backup's folder, or of its card file, into out (cb_open leaves room for both).
 * @param d The folder.
 * @param e The backup.
 * @param file Nonzero for the card file.
 * @param out Receives the path; CB_PATH_MAX bytes. */
static void cb_entry_path(const cb_folder_t* d, const cb_entry_t* e, int file, char* out)
{
    const int n = snprintf(out, CB_PATH_MAX, "%s/%s-%lu%s%s", d->dir, e->stamp, e->n,
                           file ? "/" : "", file ? d->leaf : "");
    if (n < 0 || n >= CB_PATH_MAX) out[0] = '\0';
}

/** @brief Parse a name as cb_entry_path composes it, so nothing the player put or renamed in the folder is taken for a backup.
 * @param name The name.
 * @param e Receives the entry.
 * @return 1 when the name is a backup's, else 0. */
static int cb_parse(const char* name, cb_entry_t* e)
{
    static const char form[] = "dddd-dd-dd-dddddd-";
    for (int i = 0; i <= CB_STAMP_LEN; i++) {
        const int digit = name[i] >= '0' && name[i] <= '9';
        if (form[i] == 'd' ? !digit : name[i] != form[i]) return 0;
    }
    memcpy(e->stamp, name, CB_STAMP_LEN);
    e->stamp[CB_STAMP_LEN] = '\0';
    name += CB_STAMP_LEN + 1;
    if (*name < '1' || *name > '9' || strlen(name) > 9) return 0;
    char* end = NULL;
    e->n = strtoul(name, &end, 10);
    return *end == '\0';
}

/** @brief Order two entries by their count, the newest first (qsort comparator). */
static int cb_newest_first(const void* a, const void* b)
{
    const unsigned long x = ((const cb_entry_t*)a)->n, y = ((const cb_entry_t*)b)->n;
    return (x < y) - (x > y);
}

/** @brief Read the folder's backups into d->e, the newest first.
 * @return 0, or -1 with errno set when the folder cannot be read whole. */
static int cb_scan(cb_folder_t* d)
{
    free(d->e);
    d->e = NULL;
    d->count = 0;
    DIR* dir = opendir(d->dir);
    if (!dir) return -1;
    size_t cap = 0;
    const struct dirent* f;
    for (errno = 0; (f = readdir(dir)) != NULL; errno = 0) {
        cb_entry_t e;
        if (!cb_parse(f->d_name, &e)) continue;
        char p[CB_PATH_MAX];
        struct stat st;
        cb_entry_path(d, &e, 1, p);
        e.whole = stat(p, &st) == 0 || errno != ENOENT;
        if (d->count == cap) {
            cap = cap ? cap * 2u : 64u;
            cb_entry_t* grown = (cb_entry_t*)realloc(d->e, cap * sizeof *grown);
            if (!grown) { errno = ENOMEM; break; }
            d->e = grown;
        }
        d->e[d->count++] = e;
    }
    const int err = errno;
    closedir(dir);
    if (d->count) qsort(d->e, d->count, sizeof *d->e, cb_newest_first);
    errno = err;
    return err ? -1 : 0;
}

/** @brief Compose the path of a card's folder of backups, create the folder and read it.
 * @param d Receives the folder; the caller frees d->e.
 * @param card_path The card file; outlives d.
 * @param shared Nonzero for the folder of the backups made on account of another program.
 * @return 0, or -1 with errno set. */
static int cb_open(cb_folder_t* d, const char* card_path, int shared)
{
    memset(d, 0, sizeof *d);
    d->newest = shared ? CB_KEEP_SHARED : CB_KEEP_NEWEST;
    d->days = shared ? 0 : CB_KEEP_DAYS;
    d->leaf = card_path;
    for (const char* p = card_path; *p; p++) {
#ifdef _WIN32
        if (*p == '\\' || *p == ':') d->leaf = p + 1;
#endif
        if (*p == '/') d->leaf = p + 1;
    }
    int n = snprintf(d->dir, sizeof d->dir, "%.*sbackups", (int)(d->leaf - card_path), card_path);
    if (n < 0 || (size_t)n + 2u * strlen(d->leaf) + CB_PATH_ROOM > sizeof d->dir) {
        errno = ENAMETOOLONG;
        return -1;
    }
    /* A folder that cannot be made fails the scan. */
    (void)CB_MKDIR(d->dir);
    n += snprintf(d->dir + n, sizeof d->dir - (size_t)n, "/%s", d->leaf);
    (void)CB_MKDIR(d->dir);
    if (shared) {
        snprintf(d->dir + n, sizeof d->dir - (size_t)n, "/shared");
        (void)CB_MKDIR(d->dir);
    }
    return cb_scan(d);
}

/** @brief Report whether a name is a file's own or that of a temporary a killed write of it left (openpete_atomic_file.h). */
static int cb_is_file(const char* name, const char* file)
{
    static const char tmp[] = ".tmp-", digits[] = "0123456789";
    const size_t n = strlen(file);
    if (strncmp(name, file, n) != 0) return 0;
    name += n;
    if (*name == '\0') return 1;
    if (strncmp(name, tmp, sizeof tmp - 1) != 0) return 0;
    name += sizeof tmp - 1;
    const size_t pid = strspn(name, digits);
    if (!pid || name[pid] != '-') return 0;
    name += pid + 1;
    const size_t serial = strspn(name, digits);
    return serial && name[serial] == '\0';
}

/** @brief Go through a backup's folder for the files a store writes: the card, its save records and their temporaries.
 * @param d The folder of backups.
 * @param dir The backup's folder.
 * @param del Nonzero to delete those files.
 * @return The number of other files in it, or -1 when it cannot be read. */
static int cb_sweep(const cb_folder_t* d, const char* dir, int del)
{
    char p[CB_PATH_MAX + 300], rec[CB_PATH_MAX + 16];
    int others = 0;
    openpete_modsave_path(rec, sizeof rec, d->leaf);
    DIR* in = opendir(dir);
    if (!in) return -1;
    const struct dirent* f;
    while ((f = readdir(in)) != NULL) {
        if (strcmp(f->d_name, ".") == 0 || strcmp(f->d_name, "..") == 0) continue;
        if (!cb_is_file(f->d_name, d->leaf) && !cb_is_file(f->d_name, rec)) { others++; continue; }
        if (!del) continue;
        snprintf(p, sizeof p, "%s/%s", dir, f->d_name);
        remove(p);
    }
    closedir(in);
    return others;
}

/** @brief Delete a backup's files, then its folder when nothing else is in it.
 *
 * A folder without the card that holds a file no store writes is left as it
 * is: the player renamed the card there, and the save records beside it
 * belong to it. */
static void cb_delete(const cb_folder_t* d, const cb_entry_t* e)
{
    char dir[CB_PATH_MAX];
    cb_entry_path(d, e, 0, dir);
    if (!e->whole && cb_sweep(d, dir, 0) != 0) return;
    (void)cb_sweep(d, dir, 1);
    (void)CB_RMDIR(dir);
}

/** @brief Delete the backups past the kept ones, and those a killed program left without a card. */
static void cb_thin(const cb_folder_t* d)
{
    int whole = 0, days = 0;
    for (size_t i = 0; i < d->count; i++) {
        const cb_entry_t* e = &d->e[i];
        size_t next = i + 1;
        while (next < d->count && !d->e[next].whole) next++;
        const int first_of_day =
            e->whole && (next == d->count || strncmp(e->stamp, d->e[next].stamp, CB_DAY_LEN) != 0);
        whole += e->whole;
        days += first_of_day;
        if (e->whole && (whole <= d->newest || (first_of_day && days <= d->days))) continue;
        cb_delete(d, e);
    }
}

/* ---- storing ---------------------------------------------------------------- */

/** @brief Report whether one of the newer half of the folder's kept backups holds an image and its save records.
 *
 * An older one does not count: later stores would delete it soon, and with
 * it the only copy of the card just found.
 * @param d The folder.
 * @param im The image; save records that could not be read match any. */
static int cb_kept(const cb_folder_t* d, const cb_image_t* im)
{
    for (size_t i = 0; i < d->count && i < (size_t)d->newest / 2u; i++) {
        char p[CB_PATH_MAX];
        cb_entry_path(d, &d->e[i], 1, p);
        if (!cb_file_equals(p, im->card)) continue;
        if (im->rec_state == OP_FILE_UNREADABLE) return 1;
        cb_image_t kept = { 0 };
        cb_read_records(&kept, p);
        const int same = kept.rec_state == im->rec_state && kept.rec_len == im->rec_len &&
                         (kept.rec_len == 0 || memcmp(kept.rec, im->rec, im->rec_len) == 0);
        free(kept.rec);
        if (same) return 1;
    }
    return 0;
}

/** @brief Make the folder of a new backup, under a name nothing holds.
 * @param d The folder; its newest entry gives the count.
 * @param e Receives the new entry.
 * @return 0, or -1 with errno set. */
static int cb_make_entry(const cb_folder_t* d, cb_entry_t* e)
{
    const time_t t = time(NULL);
    const struct tm* tm = localtime(&t);
    if (!tm || strftime(e->stamp, sizeof e->stamp, "%Y-%m-%d-%H%M%S", tm) != CB_STAMP_LEN) {
        errno = EINVAL;
        return -1;
    }
    e->n = d->count ? d->e[0].n : 0;
    for (int tries = 0; tries < 100; tries++) {
        char p[CB_PATH_MAX];
        e->n++;
        cb_entry_path(d, e, 0, p);
        if (CB_MKDIR(p) == 0) return 0;
        if (errno != EEXIST) return -1;
    }
    return -1;
}

/** @brief Store an image as a new backup, its save records first, and read the folder again.
 * @param d The folder.
 * @param im The image.
 * @param slot Card slot, for the log.
 * @return 0, or -1 with errno set and nothing left behind. */
static int cb_add(cb_folder_t* d, const cb_image_t* im, int slot)
{
    cb_entry_t e = { .n = 0 };
    if (cb_make_entry(d, &e) != 0) return -1;
    char p[CB_PATH_MAX], rec[CB_PATH_MAX + 16];
    cb_entry_path(d, &e, 1, p);
    openpete_modsave_path(rec, sizeof rec, p);
    int with = im->rec_state == OP_FILE_READ;
    if (with && op_atomic_write_file_ex(rec, im->rec, im->rec_len, OP_ATOMIC_QUIET) != 0) with = 0;
    if (op_atomic_write_file_ex(p, im->card, CB_CARD_SIZE, OP_ATOMIC_QUIET) != 0) {
        const int err = errno;
        cb_delete(d, &e);
        errno = err;
        return -1;
    }
    OPL_INFO_F("memcard", "card %d: backed up to %s%s", slot, p, with ? " with its save records" : "");
    if (!with && im->rec_state != OP_FILE_ABSENT)
        OPL_WARN_F("memcard", "card %d: the mods' save records could not be copied to %s; "
                   "the backup holds the card alone", slot, rec);
    return cb_scan(d);
}

/** @brief Keep an image: in the folder given last, unless one of the n folders holds it.
 * @return 0 when it is kept, else -1 with errno set. */
static int cb_keep(cb_folder_t* d, int n, const cb_image_t* im, int slot)
{
    for (int i = 0; i < n; i++)
        if (cb_kept(&d[i], im)) return 0;
    return cb_add(&d[n - 1], im, slot);
}

int openpete_card_backup_store(openpete_card_save_t* save, int slot, const char* path, const uint8_t* card,
                               int shared)
{
    if (!card && !save->running) return 0;
    cb_folder_t d[2] = { { .count = 0 }, { .count = 0 } };
    const cb_image_t before = { .card = save->card, .rec = save->records, .rec_len = save->records_len,
                                .rec_state = save->records_state };
    cb_image_t now = { .card = card };
    const int n = shared ? 2 : 1;
    int rc = cb_open(&d[0], path, 0);
    if (rc == 0 && shared) rc = cb_open(&d[1], path, 1);
    if (rc == 0 && save->running) rc = cb_keep(d, n, &before, slot);
    if (rc == 0 && card) {
        cb_read_records(&now, path);
        rc = cb_keep(d, n, &now, slot);
    }
    const int err = errno;
    if (rc == 0) cb_thin(&d[n - 1]);
    if (rc != 0 && !save->failed)
        OPL_ERROR_F("memcard", "card %d: no backup could be written to %s (%s); a save that needs one "
                    "is refused %s", slot, d[n - 1].dir[0] ? d[n - 1].dir : d[0].dir, strerror(err),
                    openpete_error_ref(OP_E_CARD_BACKUP));
    save->failed = rc != 0;
    free(d[0].e);
    free(d[1].e);
    free(now.rec);
    return rc;
}

/* ---- the running save ------------------------------------------------------- */

void openpete_card_backup_save_begin(openpete_card_save_t* save, const char* path, const uint8_t* card)
{
    if (save->running) return;
    cb_image_t im = { .rec = save->records };
    cb_read_records(&im, path);
    memcpy(save->card, card, CB_CARD_SIZE);
    save->records = im.rec;
    save->records_len = im.rec_len;
    save->records_state = im.rec_state;
    save->running = 1;
}

void openpete_card_backup_save_end(openpete_card_save_t* save)
{
    save->running = 0;
}
