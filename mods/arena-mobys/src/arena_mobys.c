/* arena-mobys - mobys and models drawn from mod memory (see mod.toml).
 *
 * The moby array is 0x58-byte records ending at the record whose state byte
 * (+0x48) is -1; the class halfword is at +0x36. The model table holds one
 * word per class; a KSEG0 word is an animated model, whose pointers are all
 * absolute, so a copy of its head draws the same. Spyro 1's player is the
 * table's row 0. Spyro 2 and 3 read the player through a pointer to 256
 * animation headers, each 0x20 bytes and up to 256 keyframe records of 0x14
 * bytes with absolute pointers. */
#include <openpete_mod_api.h>
#include <openpete_sdk_symbols.h>
#include <openpete_sdk_wrappers.h>
#include <string.h>

#if OPENPETE_GAME_SPYRO1
#define MOBY_HEAD   OP_GADDR_g_LevelMobys
#define MODEL_TABLE OP_GADDR_g_Models
#elif OPENPETE_GAME_SPYRO2
#define MOBY_HEAD    0x80066F14u
#define MODEL_TABLE  0x80068C94u
#define PLAYER_ANIMS 0x80066F24u
#define TICK_FN      0x8001B140u  /* the game-state update, once per tick */
#elif OPENPETE_GAME_SPYRO3
#define MOBY_HEAD    0x8006C550u
#define MODEL_TABLE  0x8006EE2Cu
#define PLAYER_ANIMS 0x8006C558u
#define TICK_FN      0x80055400u  /* the game-state update, once per tick */
#else
#error "arena-mobys: no moby layout for this game"
#endif

#define MOBY_STRIDE 0x58u
#define MOBY_CLASS  0x36u
#define MOBY_STATE  0x48u
#define MOBY_MAX    1024u
#define LIST_BYTES  (MOBY_MAX * MOBY_STRIDE)
#define MODEL_ROWS  768u
#define MODEL_BYTES 0x400u    /* the head: its counts and animation pointers */
#define MODEL_MAX   128u
#define ANIMS       256u
#define ANIM_BYTES  0x1420u
#define PAGE        0x1000u
/* The first MiB of mod memory, 0x80700000 on, lies below the address the
 * copies are to pass. */
#define BELOW       0x100000u

static const openpete_mod_api_t* g_api;
static openpete_mod_t*           g_self;
static int s_on_list, s_on_models, s_on_player;
static uint32_t s_list, s_models, s_anims;   /* the copies' guest addresses */
static uint8_t *s_list_h, *s_models_h, *s_anims_h, *s_drawn_from_h;
static unsigned s_ticks;

/* What the game's words held before the last publish; in the arena, so that a
 * restored state brings the matching set back. */
typedef struct {
    uint32_t list, list_copy, list_bytes;
    uint32_t anims;
    uint32_t models_n;
    struct { uint32_t row, model; } models[MODEL_MAX];
} loan_t;
static loan_t* s_loan;

/** @brief Whether a word points into main RAM.
 * @param a The word.
 * @return 1 when it does. */
static int in_ram(uint32_t a) { return a >= 0x80010000u && a < 0x80200000u; }

/** @brief Point the game back at its own array, models and player, and carry the draw's writes to the array over.
 *
 * A word that no longer names the copy was replaced by the game (a level
 * load) and is left alone. A byte is carried over when the draw changed it
 * and nothing changed the original meanwhile. */
static void take_back(void) {
    loan_t* l = s_loan;
    if (l->list && op_read_u32(g_api, MOBY_HEAD) == l->list_copy) {
        uint8_t* own = g_api->guest(l->list);
        const uint8_t* drawn = g_api->guest(l->list_copy);
        for (uint32_t i = 0; own && drawn && i < l->list_bytes; i++)
            if (drawn[i] != s_drawn_from_h[i] && own[i] == s_drawn_from_h[i]) own[i] = drawn[i];
        op_write_u32(g_api, MOBY_HEAD, l->list);
    }
    l->list = 0;
    for (uint32_t i = 0; i < l->models_n; i++)
        if (op_read_u32(g_api, l->models[i].row) == s_models + i * MODEL_BYTES)
            op_write_u32(g_api, l->models[i].row, l->models[i].model);
    l->models_n = 0;
#ifdef PLAYER_ANIMS
    if (l->anims && op_read_u32(g_api, PLAYER_ANIMS) == s_anims) op_write_u32(g_api, PLAYER_ANIMS, l->anims);
#endif
    l->anims = 0;
}

/** @brief Point one row of the model table at a copy of its animated model's head.
 * @param cls The class. */
static void lend_model(uint32_t cls) {
    loan_t* l = s_loan;
    const uint32_t row = MODEL_TABLE + 4u * cls, model = cls < MODEL_ROWS ? op_read_u32(g_api, row) : 0u;
    if (!in_ram(model) || l->models_n == MODEL_MAX || model + MODEL_BYTES > 0x80200000u) return;
    memcpy(s_models_h + l->models_n * MODEL_BYTES, g_api->guest(model), MODEL_BYTES);
    l->models[l->models_n].row = row;
    l->models[l->models_n].model = model;
    op_write_u32(g_api, row, s_models + l->models_n * MODEL_BYTES);
    l->models_n++;
}

/** @brief Point the player at a copy of its model: Spyro 1's row 0, elsewhere the animation table with every header in it. */
static void lend_player(void) {
#ifdef PLAYER_ANIMS
    const uint32_t table = op_read_u32(g_api, PLAYER_ANIMS);
    if (!in_ram(table) || table + 4u * ANIMS > 0x80200000u) return;
    uint32_t* copy = (uint32_t*)s_anims_h;
    memcpy(copy, g_api->guest(table), 4u * ANIMS);
    for (uint32_t i = 0; i < ANIMS; i++) {
        if (!in_ram(copy[i]) || copy[i] + ANIM_BYTES > 0x80200000u) continue;
        memcpy(s_anims_h + PAGE + i * ANIM_BYTES, g_api->guest(copy[i]), ANIM_BYTES);
        copy[i] = s_anims + PAGE + i * ANIM_BYTES;
    }
    s_loan->anims = table;
    op_write_u32(g_api, PLAYER_ANIMS, s_anims);
#else
    lend_model(0u);
#endif
}

/** @brief Lend the draw a copy of the moby array, at the original's offset in its page: some effects take their phase from a moby's address. */
static void lend_list(void) {
    const uint32_t list = op_read_u32(g_api, MOBY_HEAD);
    if (!in_ram(list)) return;
    uint32_t n = 0;
    while (n < MOBY_MAX && op_read_u8(g_api, list + n * MOBY_STRIDE + MOBY_STATE) != 0xFFu) n++;
    if (n == MOBY_MAX) return;
    if (s_on_models)
        for (uint32_t i = 0; i < n; i++)
            if (op_read_u8(g_api, list + i * MOBY_STRIDE + MOBY_STATE) < 0x80u)
                lend_model(op_read_u16(g_api, list + i * MOBY_STRIDE + MOBY_CLASS));
    if (!s_on_list) return;
    const uint32_t off = list % PAGE, bytes = (n + 1u) * MOBY_STRIDE;
    memcpy(s_list_h + off, g_api->guest(list), bytes);
    memcpy(s_drawn_from_h, s_list_h + off, bytes);
    s_loan->list = list;
    s_loan->list_copy = s_list + off;
    s_loan->list_bytes = bytes;
    op_write_u32(g_api, MOBY_HEAD, s_list + off);
}

/** @brief Override of the game-state update: the game updates its own array and draws the copies.
 * @param cpu The guest CPU state. */
static void on_tick(CPUState* cpu) {
    take_back();
    g_api->base(cpu);
    if (!g_api->gameplay_live(g_self, cpu)) return;
    if (s_on_player) lend_player();
    lend_list();
    if (s_ticks++ != 0) return;
    /* Spyro 1's player is the first model lent. */
    const uint32_t player = s_loan->anims ? s_anims : s_on_player && s_loan->models_n ? s_models : 0u;
    g_api->log(g_self, OP_MOD_LOG_INFO, "drawing from mod memory: array %08X models %08X x%u player %08X",
               s_loan->list ? s_loan->list_copy : 0u, s_loan->models_n ? s_models : 0u, s_loan->models_n, player);
}

/** @brief Toggle hook: a disabled mod leaves the game at its own data.
 * @param cpu Unused.
 * @param on The new state. */
static void on_toggle(CPUState* cpu, int on) {
    (void)cpu;
    if (!on) take_back();
}

int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    g_api = api;
    g_self = self;
    s_on_list = api->config_bool(self, "list", 1);
    s_on_models = api->config_bool(self, "models", 1);
    s_on_player = api->config_bool(self, "player", 1);
    if (!api->guest_alloc(self, BELOW, 16, 0, NULL)) return 1;
    const uint32_t loan = api->guest_alloc(self, sizeof *s_loan, 16, 0, (void**)&s_loan);
    const uint32_t from = api->guest_alloc(self, LIST_BYTES, 16, 0, (void**)&s_drawn_from_h);
    s_list = api->guest_alloc(self, LIST_BYTES + PAGE, PAGE, 0, (void**)&s_list_h);
    s_models = api->guest_alloc(self, MODEL_MAX * MODEL_BYTES, 16, 0, (void**)&s_models_h);
    s_anims = api->guest_alloc(self, PAGE + ANIMS * ANIM_BYTES, PAGE, 0, (void**)&s_anims_h);
    if (!loan || !from || !s_list || !s_models || !s_anims) return 1;
    if (api->register_toggle_hook(self, on_toggle)) return 1;
#if OPENPETE_GAME_SPYRO1
    return api->override_name(self, "GamestateUpdate", on_tick);
#else
    return api->override_addr(self, TICK_FN, on_tick);
#endif
}
