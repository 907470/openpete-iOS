/* tests/unit/moby_occl_bounds_test.c - the occlusion bounds rebuilt around a
 * hidden moby (occl_refresh_bounds), on a small guest memory with moby.c
 * included whole so its static functions run as built. The bounds hold the
 * moby's anchored extent, never put it farther than it is and stay within two
 * radii of it, for every header scale and size byte and for both kinds of cull
 * translation (TR_FINAL, one program each). check_moby_occlusion.sh audits the same bounds on running
 * games, where few mobys have a translation the header scales down.
 * The link drops the rest of moby.c (--gc-sections), so only what these
 * functions reach needs a definition here. */

#include "../../games/common/renderer/moby.c"

/* thread-roles: never written; the layout is the initialiser. TR_FINAL is the
 * cull kind (1: the record holds the scaled translation), one program each. */
game_layout_t game_layout OP_SEALED(game_layout) = {
    .moby = { .rec_tr_final = TR_FINAL, .pos_off = 0x0Cu, .class_off = 0x36u, .size_off = 0x57u,
              .anim_scale_off = 2u, .anim_radius = 7u },
};
moby_game_t moby_game;
unsigned openpete_frame;

#define RAM_BASE 0x80000000u
#define RAM_SIZE 0x40000u
#define MOBY     0x80001000u
#define HEADER   0x80002000u
static uint8_t s_ram[RAM_SIZE];

/** @brief Host address of a guest address in the test's memory.
 * @param a The guest address.
 * @return The byte's address. */
static uint8_t* ram(uint32_t a) { return &s_ram[(a - RAM_BASE) % RAM_SIZE]; }
/** @brief CPUState read_byte over the test's memory.
 * @param a The guest address.
 * @return The byte. */
static uint8_t rd8(uint32_t a) { return *ram(a); }
/** @brief CPUState read_half over the test's memory.
 * @param a The guest address.
 * @return The halfword. */
static uint16_t rd16(uint32_t a) { uint16_t v; memcpy(&v, ram(a), 2); return v; }
/** @brief CPUState read_word over the test's memory.
 * @param a The guest address.
 * @return The word. */
static uint32_t rd32(uint32_t a) { uint32_t v; memcpy(&v, ram(a), 4); return v; }
/** @brief Store a word in the test's memory.
 * @param a The guest address.
 * @param v The word. */
static void wr32(uint32_t a, uint32_t v) { memcpy(ram(a), &v, 4); }

/* No interp pair and no sub-tick view: every record is a canonical one. */
op_time_t g_openpete_tick_period_ns = 33430222;
int openpete_native_interp_pos(uint32_t moby, double out[3]) { (void)moby; (void)out; return 0; }
int openpete_subtick_view_active(void) { return 0; }
uint32_t openpete_loop_anchor_ticks(void) { return openpete_frame / 2u; }
void* openpete_psx_to_host_span(uint32_t addr, uint32_t len) { (void)len; return ram(addr); }
void* openpete_subtick_host_ptr(uint32_t addr) { return ram(addr); }
uint64_t openpete_phase_now_us(void) { return 0u; }
op_time_t openpete_interp_present_now(void) { return 0; }
const openpete_interp_obj_t* openpete_interp_objs_find(uint32_t key) { (void)key; return NULL; }
int moby_pair_reborn(const openpete_interp_obj_t* o) { (void)o; return 0; }
void moby_serial_census(uint32_t moby, const openpete_interp_obj_t* o, double alpha, int is_held) { (void)moby; (void)o; (void)alpha; (void)is_held; }
int cut_pair_is_tick(const openpete_interp_obj_t* o) { (void)o; return 0; }
int cut_held_rolled(const openpete_interp_obj_t* o) { (void)o; return 0; }
int cut_obj_held(uint32_t addr) { (void)addr; return -1; }
int cut_obj_hold(int kind, uint32_t addr, const openpete_interp_obj_t* o, uint32_t pos_off, double alpha,
                 int (*stage)(uint32_t, const openpete_interp_obj_t*)) {
    (void)kind; (void)addr; (void)o; (void)pos_off; (void)alpha; (void)stage; return 0;
}
int cut_obj_jump(uint32_t addr, const uint8_t* p, const uint8_t* c) { (void)addr; (void)p; (void)c; return 0; }

static int s_fail;
#define CHECK(cond, ...) do { if (!(cond)) { s_fail++; fprintf(stderr, "FAIL " __VA_ARGS__); fputc('\n', stderr); } } while (0)

/** @brief Lay out the moby, header and view fields the bounds read. */
static void layout(void) {
    memset(&moby_game, 0, sizeof moby_game);
    memset(s_ram, 0, sizeof s_ram);
    memset(&s_view, 0, sizeof s_view);
    /* camera rows over (camY - Y, camZ - Z, X - camX): x, y, depth */
    s_view.cam_M[0][0] = s_view.cam_M[1][1] = s_view.cam_M[2][2] = 4096;
    s_view.ofx = 256.0; s_view.ofy = 112.0;
    s_view.H_canon = s_view.H_eff = 340.0; s_view.s = 1.0;
    *ram(HEADER + 7u) = 32;                             /* radius 512 quarter-world units */
}

/** @brief Fill the fields of the moby's decode the cache reads, its centre beside the translation the cull kind stores.
 * @param cpu The CPU over the test's memory.
 * @param f Receives the fields. */
static void decoded_fields(CPUState* cpu, moby_fields* f) {
    memset(f, 0, sizeof *f);
    f->header = HEADER;
    if (TR_FINAL) {
        CHECK(moby_record_centre_final(cpu, MOBY, HEADER, f->centre, f->TR_frac), "no translation from the centre");
        return;
    }
    build_moby_record_tr(cpu, MOBY, f->centre);
    memcpy(f->TR_frac, f->centre, sizeof f->TR_frac);
}

/** @brief Check the rebuilt bounds of one moby at the camera it was anchored at and at one nearer.
 * @param cpu The CPU over the test's memory.
 * @param scale The header's scale byte.
 * @param size The moby's size byte. */
static void bounds_case(CPUState* cpu, int scale, int size) {
    layout();
    *ram(HEADER + 2u) = (uint8_t)scale;
    *ram(MOBY + 0x57u) = (uint8_t)size;
    wr32(MOBY + 0x0Cu, 24000u);
    const float centre = 24000.0f, r = 2048.0f;         /* full world: 4 times the quarter-world radius */
    const proj_xy p[2] = { { .sx = 246.0f, .sy = 102.0f, .vz = centre - 0.9f * r },
                           { .sx = 266.0f, .sy = 122.0f, .vz = centre + 0.9f * r } };
    openpete_frame = 100u;
    moby_fields f;
    decoded_fields(cpu, &f);
    occl_cache_update(cpu, MOBY, p, 2, &f);
    const occl_rect_t* e = &s_occl_cache[occl_slot(MOBY)];
    float x0, y0, x1, y1, vz;
    for (int step = 0; step < 2; step++) {
        openpete_frame += 4u;
        const float moved = step ? 8000.0f : 0.0f;
        s_view.cam_ram[0] = s_view.cam[0] = moved;
        const int ok = occl_refresh_bounds(cpu, MOBY, e, &x0, &y0, &x1, &y1, &vz);
        CHECK(ok, "refresh refused: final=%d scale=%d size=%d", TR_FINAL, scale, size);
        if (!ok) continue;
        const float near_true = centre - moved - 0.9f * r;
        CHECK(vz <= near_true + 1.0f, "depth %.0f past the moby's %.0f: final=%d scale=%d size=%d step=%d",
              vz, near_true, TR_FINAL, scale, size, step);
        CHECK(vz >= near_true - 2.0f * r, "depth %.0f far short of the moby's %.0f: final=%d scale=%d size=%d step=%d",
              vz, near_true, TR_FINAL, scale, size, step);
        CHECK(x0 <= 246.5f && x1 >= 265.5f && y0 <= 102.5f && y1 >= 121.5f,
              "rect (%.0f,%.0f)-(%.0f,%.0f) lost the extent: final=%d scale=%d size=%d step=%d",
              x0, y0, x1, y1, TR_FINAL, scale, size, step);
    }
}

int main(void) {
    static CPUState cpu;
    cpu.read_byte = rd8; cpu.read_half = rd16; cpu.read_word = rd32;
    static const int sizes[] = { 0, 8, 26, 32, 64 };
    for (int sc = 0; sc < 5; sc++)
        for (int k = 0; k < 5; k++) bounds_case(&cpu, sc, sizes[k]);
    if (s_fail) { fprintf(stderr, "moby_occl_bounds_test : %d failure(s)\n", s_fail); return 1; }
    puts("moby_occl_bounds_test : ok");
    return 0;
}
