/* gen.c - prepare-probe's prepare step.
 *
 * gen.mode picks what it does; "" makes the files. "fail" (or gen.fail = 1),
 * "later" and "seven" return a failure, "tardy" makes the files, sleeps 5 s, deaf to a cancel, and returns well, "late-fail" fails once all but one file is made, "wait" runs until it is cancelled and "hang" runs
 * on after that, "lock" does so with a stream locked, "late" makes a call after it was given up, "crash" and "exit"
 * end the game, "exithang" leaves an exit handler that does not return.
 * "file", "key", "disc", "info", "installed", "path", "null", "past", "case"
 * and "flood" make a call that fails, and "reread" reads a file it has
 * changed; these return 0. "threads" makes its calls from four threads of its
 * own, and "strays" does so for refused ones; "dot" and "tilde" read a file with
 * a name that is no input. "vary" makes the files and two more: one with other content in each run, and one with another name. */
#include "prepare/gen.h"
#include "openpete_mod_prepare.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <process.h>
#define getpid _getpid
#else
#include <pthread.h>
#include <unistd.h>
#endif

#define SECTORS 28000u
#define BATCH 256u

/** @brief Sleep for some milliseconds. */
static void nap(int ms) {
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    const struct timespec t = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&t, NULL);
#endif
}

void probe_hold(const char* point) {
    const char* e = getenv("PREPARE_PROBE_HOLD");
    const size_t n = strlen(point);
    if (!e || strncmp(e, point, n) != 0 || e[n] != ':') return;
    char path[1024];
    snprintf(path, sizeof path, "%s/%s-started-%d", e + n + 1, point, (int)getpid());
    FILE* f = fopen(path, "w");
    if (f) fclose(f);
    snprintf(path, sizeof path, "%s/go", e + n + 1);
    for (int i = 0; i < 6000; i++) {
        if ((f = fopen(path, "r")) != NULL) {
            fclose(f);
            return;
        }
        nap(20);
    }
}

/** @brief Wait until the process ends, as an exit handler. */
static void never(void) {
    for (;;) nap(1000);
}

/** @brief Write a text over data/extra.txt, behind the engine's back. */
static void extra_put(const char* dir, const char* text) {
    char path[2048];
    snprintf(path, sizeof path, "%s/data/extra.txt", dir);
    FILE* f = fopen(path, "wb");
    if (!f) return;
    fputs(text, f);
    fclose(f);
}

/** @brief Run the mode that ends in a call the run cannot survive, or none for another mode. */
static void failed_call(const openpete_mod_prepare_api_t* api, openpete_mod_t* self, const char* mode) {
    openpete_mod_disc_info_t info = { .struct_size = sizeof info };
    uint8_t sector[SECTOR];
    char text[64];
    if (strcmp(mode, "null") == 0) (void)api->output_write(self, "lost.bin", NULL, 8);
    if (strcmp(mode, "past") == 0 && api->disc_info(self, api->game_id(self), &info) == 0)
        (void)api->read_sector(self, api->game_id(self), info.sector_count, sector);
    if (strcmp(mode, "case") == 0) {
        (void)api->output_write(self, "Tex/a.txt", "x", 1);
        (void)api->output_write(self, "tex/a.txt", "x", 1);
    }
    for (int i = 0; strcmp(mode, "flood") == 0 && i < 1000; i++) (void)api->read_sector(self, "spyro-3", 16, sector);
    if (strcmp(mode, "reread") == 0) {
        const char* const dir = api->mod_dir(self);
        extra_put(dir, "other\n");
        const int64_t got = api->file_read(self, "data/extra.txt", text, sizeof text);
        extra_put(dir, "first\n");
        api->log(self, 2, "probe: the changed file reads as %d", (int)got);
    }
}

/** @brief Run the modes that end the game or outlive a cancel, or none for another mode. */
static void bad_end(const openpete_mod_prepare_api_t* api, openpete_mod_t* self, const char* mode) {
    if (strcmp(mode, "crash") == 0) *(volatile int*)(uintptr_t)16 = 1;
    if (strcmp(mode, "exit") == 0) exit(3);
    if (strcmp(mode, "lock") == 0) {
        FILE* f = tmpfile();
#ifdef _WIN32
        if (f) _lock_file(f);
#else
        if (f) flockfile(f);
#endif
        never();
    }
    if (strcmp(mode, "exithang") == 0) {
        atexit(never);
        never();
    }
    if (strcmp(mode, "late") != 0) return;
    while (!api->cancelled(self)) nap(20);
    nap(3500);
    fprintf(stderr, "probe: a call after the end of the wait\n");
    (void)api->config_int(self, "gen.scale", 1);
    fprintf(stderr, "probe: that call came back\n");
}

/** @brief Ask for the disc's facts with a struct as a later header may have it.
 * @return 1 when the engine names what it filled and leaves zeros behind it. */
static int info_grown(const openpete_mod_prepare_api_t* api, openpete_mod_t* self) {
    struct { openpete_mod_disc_info_t info; uint8_t more[16]; } out;
    int sum = 0;
    memset(&out, 0xAA, sizeof out);
    out.info.struct_size = sizeof out;
    if (api->disc_info(self, api->game_id(self), &out.info) != 0) return 0;
    for (size_t i = 0; i < sizeof out.more; i++) sum += out.more[i];
    return sum == 0 && out.info.struct_size == sizeof out.info;
}

/** @brief Run the mode that makes one refused call, or none for another mode. */
static void refused_call(const openpete_mod_prepare_api_t* api, openpete_mod_t* self, const char* mode) {
    openpete_mod_disc_info_t info = { .struct_size = sizeof info };
    const char* const other = strcmp(api->game_id(self), "spyro-3") == 0 ? "spyro-2" : "spyro-3";
    uint8_t sector[SECTOR];
    if (strcmp(mode, "file") == 0) (void)api->file_read(self, "mod.toml", NULL, 0);
    if (strcmp(mode, "dot") == 0) (void)api->file_read(self, "src/.table", NULL, 0);
    if (strcmp(mode, "tilde") == 0) (void)api->file_read(self, "src/table~", NULL, 0);
    if (strcmp(mode, "key") == 0) (void)api->config_int(self, "gen.other", 0);
    if (strcmp(mode, "disc") == 0) (void)api->read_sector(self, other, 16, sector);
    if (strcmp(mode, "info") == 0) (void)api->disc_info(self, other, &info);
    if (strcmp(mode, "installed") == 0) (void)api->game_installed(self, other);
    if (strcmp(mode, "path") == 0) (void)api->output_write(self, "../escape.txt", "x", 1);
}

#define THREADS 4

/* One of the step's own threads. */
typedef struct {
    const openpete_mod_prepare_api_t* api;
    openpete_mod_t*                   self;
    int                               n;
    int                               stray; /* make refused calls */
    int                               ok;
} worker_t;

/** @brief Make each kind of call over and over on one of the step's threads, and write what it read. */
static void work(worker_t* w) {
    const openpete_mod_prepare_api_t* const api = w->api;
    openpete_mod_t* const self = w->self;
    openpete_mod_disc_info_t info = { .struct_size = sizeof info };
    uint8_t a[SECTOR], b[SECTOR];
    char name[32], text[8];
    w->ok = 1;
    for (int i = 0; i < 200 && !api->cancelled(self); i++) {
        if (w->stray) {
            (void)api->config_int(self, "gen.other", 0);
            api->fail(self, "thread %d", w->n);
            continue;
        }
        const uint32_t lba = PROBE_LBA + (uint32_t)(i * THREADS + w->n);
        w->ok &= api->read_sectors(self, api->game_id(self), lba, 1, a) == 0;
        w->ok &= api->read_sector(self, api->game_id(self), lba, b) == 0 && memcmp(a, b, sizeof a) == 0;
        w->ok &= api->disc_info(self, api->game_id(self), &info) == 0 && info.sector_count > lba;
        w->ok &= api->file_read(self, "src/prepare/gen.h", text, sizeof text) > 0;
        w->ok &= api->config_int(self, "gen.scale", 7) == 7;
        snprintf(name, sizeof name, "threads/%d-%d.bin", w->n, i);
        w->ok &= api->output_write(self, name, a, sizeof a) == 0;
        api->progress(self, (uint64_t)i, 200, name);
    }
}

#ifdef _WIN32
/** @brief Thread entry of a worker. */
static unsigned __stdcall work_main(void* w) {
    work((worker_t*)w);
    return 0;
}
#else
/** @brief Thread entry of a worker. */
static void* work_main(void* w) {
    work((worker_t*)w);
    return NULL;
}
#endif

/** @brief Run the modes whose calls come from the step's own threads, or none for another mode. */
static void threaded(const openpete_mod_prepare_api_t* api, openpete_mod_t* self, const char* mode) {
    const int stray = strcmp(mode, "strays") == 0;
    worker_t w[THREADS];
    int ok = 1;
    if (!stray && strcmp(mode, "threads") != 0) return;
#ifdef _WIN32
    HANDLE t[THREADS];
#else
    pthread_t t[THREADS];
#endif
    for (int i = 0; i < THREADS; i++) {
        w[i] = (worker_t){ .api = api, .self = self, .n = i, .stray = stray };
#ifdef _WIN32
        t[i] = (HANDLE)_beginthreadex(NULL, 0, work_main, &w[i], 0, NULL);
#else
        pthread_create(&t[i], NULL, work_main, &w[i]);
#endif
    }
    for (int i = 0; i < THREADS; i++) {
#ifdef _WIN32
        WaitForSingleObject(t[i], INFINITE);
        CloseHandle(t[i]);
#else
        pthread_join(t[i], NULL);
#endif
        ok &= w[i].ok;
    }
    api->log(self, 2, "probe: the calls of %d threads are %s", THREADS, ok ? "right" : "wrong");
}

/** @brief Write the files of the mode "vary", or none for another mode.
 * @return 0, or output_write's result. */
static int varying(const openpete_mod_prepare_api_t* api, openpete_mod_t* self, const char* mode) {
    char now[32], name[48];
    if (strcmp(mode, "vary") != 0) return 0;
    const int n = snprintf(now, sizeof now, "%010lld-%010d", (long long)time(NULL), (int)getpid());
    snprintf(name, sizeof name, "vary/%s.txt", now);
    const int rc = api->output_write(self, "vary/same-name.txt", now, (uint64_t)n);
    return rc == 0 ? api->output_write(self, name, "x", 1) : rc;
}

/** @brief Fold the disc's first sectors into one batch.
 * @return 0, or -1 when a read fails or the run is cancelled. */
static int fold(const openpete_mod_prepare_api_t* api, openpete_mod_t* self, uint8_t* sum, uint8_t* raw) {
    memset(sum, 0, BATCH * SECTOR);
    for (uint32_t lba = 0; lba + BATCH <= SECTORS; lba += BATCH) {
        if (api->cancelled(self) || api->read_sectors(self, api->game_id(self), lba, BATCH, raw) != 0) return -1;
        for (uint32_t i = 0; i < BATCH * SECTOR; i++) sum[i] = (uint8_t)(sum[i] * 31u + raw[i]);
        api->progress(self, lba + BATCH, SECTORS, "reading the disc");
        if (lba / BATCH == SECTORS / BATCH / 2) probe_hold("half");
    }
    return 0;
}

int openpete_mod_prepare(const openpete_mod_prepare_api_t* api, openpete_mod_t* self) {
    char mode[32], extra[64] = "", text[512];
    api->config_str(self, "gen.mode", "", mode, sizeof mode);
    api->log(self, 2, "probe: step runs, mode \"%s\", mod_dir %s", mode, api->mod_dir(self));
    if (strcmp(mode, "fail") == 0 || api->config_int(self, "gen.fail", 0)) {
        api->fail(self, "the probe was told to fail");
        api->fail(self, "a second reason");
        return OPENPETE_MOD_PREPARE_FAILED;
    }
    if (strcmp(mode, "later") == 0) return OPENPETE_MOD_PREPARE_RETRY;
    if (strcmp(mode, "seven") == 0) return 7;
    bad_end(api, self, mode);
    for (int ms = 0; strcmp(mode, "hang") == 0 || (strcmp(mode, "wait") == 0 && !api->cancelled(self)); ms += 20) {
        api->progress(self, 0, 0, mode);
        nap(20);
    }
    if (strcmp(mode, "wait") == 0) return 1;
    refused_call(api, self, mode);
    failed_call(api, self, mode);
    threaded(api, self, mode);

    openpete_mod_disc_info_t info = { .struct_size = sizeof info };
    if (api->disc_info(self, api->game_id(self), &info) != 0) return 1;
    const int64_t got = api->file_read(self, "data/extra.txt", extra, sizeof extra - 1);
    if (got == OPENPETE_MOD_PREPARE_ABSENT) snprintf(extra, sizeof extra, "absent");
    extra[strcspn(extra, "\r\n")] = 0;

    uint8_t* buf = (uint8_t*)malloc(2u * BATCH * SECTOR);
    if (!buf) return OPENPETE_MOD_PREPARE_RETRY;
    int rc = fold(api, self, buf, buf + BATCH * SECTOR);
    if (rc == 0) rc = api->output_write(self, "big/fold.bin", buf, BATCH * SECTOR);
    if (rc == 0) rc = api->read_sectors(self, api->game_id(self), PROBE_LBA, PROBE_SECTORS, buf);
    if (rc == 0) rc = api->output_write(self, "sectors.bin", buf, PROBE_SECTORS * SECTOR);
    free(buf);
    if (rc == 0 && api->config_int(self, "gen.assets", 0)) rc = probe_assets_make(api, self);
    if (rc == 0) rc = varying(api, self, mode);
    probe_hold("step");
    if (strcmp(mode, "late-fail") == 0) {
        api->fail(self, "the probe failed at the end");
        return OPENPETE_MOD_PREPARE_FAILED;
    }
    if (rc != 0) return 1;
    const int n = snprintf(text, sizeof text, "note=%s scale=%d extra=%s sectors=%u sha256=%s grown=%d", GEN_NOTE,
                           (int)api->config_int(self, "gen.scale", 1), extra, info.sector_count, info.sha256,
                           info_grown(api, self));
    rc = api->output_write(self, "info.txt", text, (uint64_t)n);
    if (strcmp(mode, "tardy") == 0) nap(5000);
    return rc;
}
