/* main.c - prepare-probe's entry: log what the prepare step left, and the setting as the entry reads it.
 * Two settings are no inputs of the step: gen.refuse makes the entry fail, and gen.park = 1 keeps a call of the mod's
 * override on the stack at every tick boundary of Spyro 1, so that a reload of the mod waits until it is off. */
#include "prepare/gen.h"
#include "openpete_mod_api.h"

#include <stdio.h>
#include <string.h>

/** @brief Read a file of the step's result.
 * @return The bytes read. */
static size_t result_read(const char* dir, const char* name, void* buf, size_t cap) {
    char path[2048];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    const size_t n = fread(buf, 1, cap, f);
    fclose(f);
    return n;
}

static const openpete_mod_api_t* s_api;
static openpete_mod_t* s_self;
static const char* s_dir;
static char s_first[2048];

/** @brief Log whether the directory entry was given still reads the same when this object ends. */
static void at_shutdown(void) {
    s_api->log(s_self, 2, "probe: at the end the directory %s", strcmp(s_dir, s_first) == 0 ? "is the same" : "has changed");
}

/** @brief The drawing of a gameplay tick, inside which the game waits for the next one. */
static void parked(CPUState* cpu) { s_api->base(cpu); }

int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    static uint8_t made[PROBE_SECTORS * SECTOR], now[PROBE_SECTORS * SECTOR];
    const char* dir = api->prepared_dir(self);
    char text[2048] = "";
    if (api->config_int(self, "gen.refuse", 0)) return 1;
    s_api = api;
    s_self = self;
    if (dir) {
        s_dir = dir;
        snprintf(s_first, sizeof s_first, "%s", dir);
        api->register_shutdown_hook(self, at_shutdown);
        text[result_read(dir, "info.txt", text, sizeof text - 1)] = 0;
        const int same = api->read_sectors(self, api->game_id(self), PROBE_LBA, PROBE_SECTORS, now) == 0 &&
                         result_read(dir, "sectors.bin", made, sizeof made) == sizeof made &&
                         memcmp(made, now, sizeof now) == 0;
        api->log(self, 2, "probe: the disc's sectors are %s", same ? "the stored ones" : "others");
    }
    api->log(self, 2, "probe: scale at entry %d", (int)api->config_int(self, "gen.scale", 1));
    api->log(self, 2, "probe: entered, dir %s, info %s", dir ? dir : "NULL", text[0] ? text : "none");
    if (api->config_int(self, "gen.assets", 0)) {
        api->log(self, 2, "probe: shader %s", api->shader_register(self, "shaders/probe.frag") >= 0 ? "yes" : "no");
        (void)api->sfx_play(self, "probe", 1.0f);
    }
    probe_hold("entry");
    if (api->config_int(self, "gen.park", 0)) return api->override_name(self, "GamestateDraw", parked);
    return 0;
}
