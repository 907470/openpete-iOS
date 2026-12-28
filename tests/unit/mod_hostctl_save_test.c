/* tests/unit/mod_hostctl_save_test.c - what the config file holds after a
 * player and two mods wrote one row, and what the row returns to. Runs the
 * mods' entries and restores (core/mods/mod_host_control.c, included whole)
 * over the real request queue, knob registry, settings writer and config file:
 * the player's change, mod A's and mod B's write and A's switch-off go into
 * one drain in each of their 24 orders, with and without an earlier write of A.
 * In every order the row takes the last writer's value, a restart reads the
 * player's, and the row returns to the player's once both mods are off. Then
 * rows whose setter applies later or rounds, a row written before its value is
 * seeded, more mods than the ledger holds, a change back to the start value,
 * and a host key past the registry. Last, every row of the registry that can be
 * saved takes values below, on, between and above its bounds under a mod's
 * write. Each file is read by the option parser too, which must refuse nothing
 * in it. The level-of-detail and fog values are read by every reader under
 * their present word and their former one, and written under the present one. The registry's host and renderer setters are stubs
 * (knob_registry_stubs.c). */
#include "../../core/mods/mod_host_control.c"
#include "openpete_config.h"
#include "openpete_menu.h"
#include "openpete_native_render.h"
#include "openpete_settings_save.h"
#include "openpete_texture_filter.h"
#include "../../core/config/config_schema.h"

/* ---- stubs: the mod records and the dispatch site ------------------------ */

struct openpete_mod {
    const char* id;
    int enabled;
};
static struct openpete_mod s_a = { "a", 1 }, s_b = { "b", 1 };
int mod_owner_enabled(const openpete_mod_t* m) { return m->enabled; }
int mod_owner_closed(const openpete_mod_t* m) { (void)m; return 0; }
const char* mod_owner_tag(const openpete_mod_t* m) { return m->id; }
const char* mod_owner_id(const openpete_mod_t* m) { return m->id; }
int mod_owner_posture(const openpete_mod_t* m) { (void)m; return 0; }
openpete_mods_site_t openpete_mods_site_now(void) { return (openpete_mods_site_t){ 0 }; }

/* ---- stubs: the host services --------------------------------------------- */

openpete_mods_site_t openpete_mods_site_open(openpete_mods_ctx ctx) { (void)ctx; return (openpete_mods_site_t){ 0 }; }
void openpete_mods_site_close(openpete_mods_site_t prev) { (void)prev; }
int openpete_mods_site_frames(openpete_mods_frame_kind kind) { (void)kind; return 0; }
unsigned op_role_mask(void) { return (unsigned)OP_ROLE_BIT_sim; }
void op_role__assert_sim(op_role_site_t* site) { (void)site; }
void op_role__bind_sim(op_role_site_t* site) { (void)site; }
unsigned openpete_canon_tick;
int openpete_speculative;
int openpete_replaying;
const char* game_get_id(void) { return "spyro-1"; }
void openpete_bugrec_taint(openpete_bugrec_taint_t kind) { (void)kind; }
int openpete_bugreport_note_open(void) { return 0; }
void openpete_camlock_mailbox_set(unsigned mask, const double v[5]) { (void)mask; (void)v; }
int openpete_camlock_published_pose(double v[6]) { (void)v; return 0; }
void openpete_freecam_pose_request(unsigned mask, const double v[6]) { (void)mask; (void)v; }
int openpete_freecam_published_pose(double v[6]) { (void)v; return 0; }
int openpete_freecam_tick_pose(double v[6]) { (void)v; return 0; }
void openpete_osd_notify(const char* src, const char* key, uint32_t flags, const char* fmt, ...) {
    (void)src; (void)key; (void)flags; (void)fmt;
}
int openpete_rebind_settle_ids(const char* const* ids, int n) { (void)ids; (void)n; return 0; }
int openpete_rewind_enabled(void) { return 0; }
int openpete_screenshot_pending(void) { return 0; }

/* ---- stubs: what the option parser asks of the game ----------------------- */

int game_resolve_level_arg(const char* arg) { (void)arg; return -1; }
int game_resolve_cutscene_arg(const char* arg) { (void)arg; return -1; }
int game_resolve_area_arg(const char* arg, int* out_area) { (void)arg; (void)out_area; return -1; }
int game_validate_cheats_arg(const char* spec) { (void)spec; return -1; }
uint32_t game_get_load_delay_default(void) { return 66u; }
void openpete_keymap_install_sdl(void) { }
int openpete_menu_is_open(void) { return 0; }
void openpete_menu_get_layout(openpete_menu_layout_t* out) { memset(out, 0, sizeof *out); }

/* ---- the run ------------------------------------------------------------- */

static char s_path[512];
static int  s_bad;

/** @brief Report a step that failed and return 1. */
static int fail(const char* what) { printf("  FAIL %s\n", what); return 1; }

static openpete_options_t s_opts;   /* what the last restart read */

/** @brief Parse the config file as the next start does, a refused value failing the parse, and return the parser's exit code. */
static int restart_rc(void) {
    char* argv[4] = { (char*)"openpete", (char*)"--config", s_path, NULL };
    openpete_config_reset();
    openpete_config_set_game_id("spyro-1");
    openpete_options_init(&s_opts);
    openpete_options_set_strict(1);
    return openpete_options_parse(&s_opts, 3, argv);
}

/** @brief Read the config file as the next start does and return the number it gives an option, or -1 for none. */
static double restart_num(const char* flag) {
    if (restart_rc() != OPENPETE_EXIT_OK) s_bad += fail("the parser refuses the file");
    char* argv[3] = { (char*)"openpete", (char*)"--config", s_path };
    int oc = 0;
    char** ov = NULL;
    openpete_config_reset();
    openpete_config_set_game_id("spyro-1");
    if (openpete_config_apply(3, argv, 3, &oc, &ov) != 1) return -1.0;
    for (int i = 0; i + 1 < oc; i++)
        if (!strcmp(ov[i], flag)) return strtod(ov[i + 1], NULL);
    return -1.0;
}

/// @brief The field of view the next start reads.
static double restart_fov(void) { return restart_num("--fov"); }

/** @brief Start a session on a file that holds a field of view of 60, both mods on and nothing written yet. */
static void session_start(void) {
    FILE* f = fopen(s_path, "wb");
    if (f) { fputs("fov = 60\ntick_scale = 2.0\n", f); fclose(f); }
    if (restart_fov() != 60.0) s_bad += fail("the file does not set 60");
    openpete_options_t opts;
    memset(&opts, 0, sizeof opts);
    openpete_native_set_fov(60.0f);
    knob_registry_init(&opts);
    knob_registry_find("fov")->last_writer = KNOB_WRITER_NONE;
    s_a.enabled = s_b.enabled = 1;
    hc_lock();
    s_ledger_n = 0;
    memset(s_own, 0, sizeof s_own);
    hc_unlock();
}

/** @brief Queue one event: P the player's 70 through the menu, A and B the mods' 80.1 and 90, D the switch-off of A. */
static void event(char e) {
    knob_desc_t* k = knob_registry_find("fov");
    switch (e) {
    case 'P':
        if (knob_request_num(k, 70.0, knob_writer(KNOB_WRITER_MENU)) != 0) s_bad += fail("the player's write");
        openpete_settings_save_mark("fov");
        break;
    case 'A':
        s_a.enabled = 1;
        if (openpete_mods_hc_set_num(&s_a, openpete_mods_hc_find(&s_a, "fov"), 80.1) != 0) s_bad += fail("a's write");
        break;
    case 'B':
        if (openpete_mods_hc_set_num(&s_b, openpete_mods_hc_find(&s_b, "fov"), 90.0) != 0) s_bad += fail("b's write");
        break;
    default:
        s_a.enabled = 0;
        openpete_mods_hc_on_disable(&s_a);
    }
}

/** @brief The value the row holds after a drain: the last write that stands, an A followed by D being none. */
static float standing(const char* order) {
    float v = 60.0f;
    const char* d = strchr(order, 'D');
    for (const char* e = order; *e; e++) {
        if (*e == 'P') v = 70.0f;
        if (*e == 'B') v = 90.0f;
        if (*e == 'A' && e > d) v = 80.1f;
    }
    return v;
}

/** @brief Run one order and check the row, the file and the row once both mods are off.
 * @param order The four events.
 * @param earlier Whether A wrote in a drain before them. */
static void run_order(const char* order, int earlier) OP_REQUIRES(sim) {
    session_start();
    if (earlier) { event('A'); (void)knob_queue_drain(); }
    for (const char* e = order; *e; e++) event(*e);
    (void)knob_queue_drain();
    const float live = openpete_native_fov_deg();
    (void)openpete_settings_save_flush("test");
    openpete_mods_hc_on_disable(&s_a);
    openpete_mods_hc_on_disable(&s_b);
    (void)knob_queue_drain();
    const float after = openpete_native_fov_deg();
    const double file = restart_fov();
    if (live == standing(order) && file == 70.0 && after == 70.0f) return;
    s_bad++;
    printf("  %s%s: row %g (want %g), file %g, both off %g\n", earlier ? "A|" : "", order,
           (double)live, (double)standing(order), file, (double)after);
}

/** @brief Run every order of the four events. */
static void run_orders(int earlier) OP_REQUIRES(sim) {
    static const char ev[] = "PABD";
    for (int i = 0; i < 256; i++) {
        const int p[4] = { i & 3, (i >> 2) & 3, (i >> 4) & 3, (i >> 6) & 3 };
        if ((1 << p[0] | 1 << p[1] | 1 << p[2] | 1 << p[3]) != 15) continue;
        const char order[5] = { ev[p[0]], ev[p[1]], ev[p[2]], ev[p[3]], 0 };
        run_order(order, earlier);
    }
}

/** @brief A row only mods wrote is left as the file has it: the player set nothing. */
static void mods_alone(void) OP_REQUIRES(sim) {
    session_start();
    event('B');
    (void)knob_queue_drain();
    openpete_settings_save_mark("fov");
    (void)openpete_settings_save_flush("test");
    if (restart_fov() != 60.0) s_bad += fail("a mod's write changed the file");
}

/* A row whose setter leaves the value to a later step of the host loop, as
 * runahead's does, and whose value is seeded after the mods' boot entries, as
 * the tick scale's is. */
static double s_late_live, s_late_want;

/// @brief Read the applied value.
static double late_get(const knob_desc_t* k) { (void)k; return s_late_live; }
/// @brief Record the value to apply.
static int late_set(knob_desc_t* k, double v) { (void)k; s_late_want = v; return 0; }

/** @brief Make a row a late one that reads and will read @p v. */
static void late_row(const char* id, double v) {
    knob_desc_t* k = knob_registry_find(id);
    k->get_num = late_get;
    k->set_num = late_set;
    s_late_live = s_late_want = v;
}

/** @brief One iteration of the host loop: the drain, then the step that applies the late row. */
static void iteration(void) OP_REQUIRES(sim) {
    (void)knob_queue_drain();
    s_late_live = s_late_want;
}

/** @brief Queue a mod's write of a row. */
static void mod_write(openpete_mod_t* m, const char* row, double v) {
    if (openpete_mods_hc_set_num(m, openpete_mods_hc_find(m, row), v) != 0) s_bad += fail("a mod's write");
}

/** @brief Queue the player's write of a row and mark it for the settings writer. */
static void player_write(const char* row, double v) {
    if (knob_request_num(knob_registry_find(row), v, knob_writer(KNOB_WRITER_MENU)) != 0) s_bad += fail("the player's write");
    openpete_settings_save_mark(row);
}

/** @brief Save a row as the overlay's button does, and check the number the next start reads. */
static void save_expect(const char* what, const char* row, const char* flag, double want) {
    openpete_settings_save_mark(row);
    (void)openpete_settings_save_flush("test");
    const double got = restart_num(flag);
    if (got == want) return;
    s_bad++;
    printf("  FAIL %s: the file holds %g, want %g\n", what, got, want);
}

/** @brief Check what a row reads. */
static void row_expect(const char* what, const char* row, double want) {
    knob_desc_t* k = knob_registry_find(row);
    const double got = k->get_num(k);
    if ((float)got == (float)want) return;
    s_bad++;
    printf("  FAIL %s: %s reads %g, want %g\n", what, row, got, want);
}

/** @brief A setter that applies later in the iteration. */
static void case_late(void) OP_REQUIRES(sim) {
    session_start();
    late_row("runahead", 0.0);
    mod_write(&s_a, "runahead", 1.0); iteration();
    player_write("runahead", 2.0); iteration();
    save_expect("late: the player's", "runahead", "--runahead", 2.0);
    mod_write(&s_a, "runahead", 3.0); iteration();
    save_expect("late: under a mod's", "runahead", "--runahead", 2.0);
    openpete_mods_hc_on_disable(&s_a); iteration();
    row_expect("late: the mod off", "runahead", 2.0);
    /* The restore, and the next mod's write, find the row not yet at its value. */
    mod_write(&s_a, "runahead", 3.0);
    openpete_mods_hc_on_disable(&s_a);
    mod_write(&s_b, "runahead", 1.0); iteration();
    openpete_mods_hc_on_disable(&s_b); iteration();
    row_expect("late: both off", "runahead", 2.0);
}

/** @brief A mod's boot entry writes a row before the session seeds it with the file's value. */
static void case_seed(void) OP_REQUIRES(sim) {
    session_start();
    late_row("tick_scale", 1.0);
    mod_write(&s_a, "tick_scale", 1.5);
    s_late_live = s_late_want = 2.0; iteration();
    mod_write(&s_a, "tick_scale", 1.75); iteration();
    save_expect("seed: under a mod's", "tick_scale", "--tick-scale", 2.0);
    openpete_mods_hc_on_disable(&s_a); iteration();
    row_expect("seed: the mod off", "tick_scale", 2.0);
}

/** @brief As many mods as the ledger holds entries, then the player, then one mod more. */
static void case_many(void) OP_REQUIRES(sim) {
    static struct openpete_mod many[HC_LEDGER_MAX + 1];
    static char ids[HC_LEDGER_MAX + 1][8];
    session_start();
    for (int i = 0; i <= HC_LEDGER_MAX; i++) {
        snprintf(ids[i], sizeof ids[i], "m%d", i);
        many[i] = (struct openpete_mod){ ids[i], 1 };
        if (i == HC_LEDGER_MAX) {
            player_write("fov", 70.0); iteration();
            save_expect("many: the player's", "fov", "--fov", 70.0);
        }
        mod_write(&many[i], "fov", 90.0); iteration();
    }
    save_expect("many: under one more", "fov", "--fov", 70.0);
    openpete_mods_hc_on_disable(&many[HC_LEDGER_MAX]); iteration();
    row_expect("many: the last off", "fov", 70.0);
}

static double s_ms = 3000.0;
/// @brief Read whole milliseconds as seconds.
static double ms_get(const knob_desc_t* k) { (void)k; return s_ms / 1000.0; }
/// @brief Store seconds as whole milliseconds, 30 s at most.
static int ms_set(knob_desc_t* k, double v) { (void)k; s_ms = fmin(floor(v * 1000.0 + 0.5), 30000.0); return 0; }

/** @brief A setter that makes another value of the player's: the file takes what the row read back, and a second save beside the mod's value writes no file. */
static void case_rounded(void) OP_REQUIRES(sim) {
    session_start();
    knob_registry_find("osd_timeout")->get_num = ms_get;
    knob_registry_find("osd_timeout")->set_num = ms_set;
    s_ms = 3000.0;
    player_write("osd_timeout", 45.0); iteration();
    mod_write(&s_a, "osd_timeout", 4.1234); iteration();
    save_expect("rounded: under a mod's", "osd_timeout", "--osd-timeout", 30.0);
    unsigned before, after;
    openpete_settings_save_status(&before, NULL, NULL, NULL);
    openpete_settings_save_mark("osd_timeout");
    (void)openpete_settings_save_flush("test");
    openpete_settings_save_status(&after, NULL, NULL, NULL);
    if (after != before) s_bad += fail("rounded: a row the file holds wrote it again");
    openpete_mods_hc_on_disable(&s_a); iteration();
    row_expect("rounded: the mod off", "osd_timeout", 30.0);
}

/** @brief A save that failed is written by the next one, also when a mod's value stands on the row by then. */
static void case_failed_write(void) OP_REQUIRES(sim) {
    session_start();
    player_write("fov", 70.0); iteration();
    (void)SDL_RemovePath(s_path);
    (void)SDL_CreateDirectory(s_path);
    if (openpete_settings_save_flush("test") != -1) s_bad += fail("a save over a directory");
    (void)SDL_RemovePath(s_path);
    mod_write(&s_b, "fov", 90.0); iteration();
    save_expect("after a failed write", "fov", "--fov", 70.0);
}

/** @brief Two mods' toggle hooks write a late row in one drain and both go off in the next, the later one first. */
static void case_both_off(void) OP_REQUIRES(sim) {
    session_start();
    late_row("runahead", 0.0);
    player_write("runahead", 3.0); iteration();
    openpete_mods_hc_on_disable(&s_a);
    mod_write(&s_a, "runahead", 1.0);
    mod_write(&s_b, "runahead", 2.0); iteration();
    openpete_mods_hc_on_disable(&s_b);
    openpete_mods_hc_on_disable(&s_a); iteration();
    row_expect("both off in one drain", "runahead", 3.0);
}

/** @brief The player's change back to the start value, with a mod switched off and another on before it is saved. */
static void case_back(void) OP_REQUIRES(sim) {
    session_start();
    player_write("fov", 70.0); iteration();
    save_expect("back: the first change", "fov", "--fov", 70.0);
    player_write("fov", 60.0); iteration();
    mod_write(&s_a, "fov", 80.0); iteration();
    openpete_mods_hc_on_disable(&s_a); iteration();
    mod_write(&s_b, "fov", 90.0); iteration();
    save_expect("back: under the second mod's", "fov", "--fov", 60.0);
}

/** @brief A host key's handler sets the row past the registry: before a mod's write its value is the one to go back to, after it the row is left alone. */
static void case_key(void) OP_REQUIRES(sim) {
    session_start();
    mod_write(&s_a, "fov", 80.0); iteration();
    openpete_mods_hc_on_disable(&s_a); iteration();
    openpete_native_set_fov(50.0f);
    mod_write(&s_a, "fov", 80.0); iteration();
    openpete_mods_hc_on_disable(&s_a); iteration();
    row_expect("key: before", "fov", 50.0);
    mod_write(&s_a, "fov", 80.0); iteration();
    openpete_native_set_fov(55.0f);
    save_expect("key: after", "fov", "--fov", 55.0);
    openpete_mods_hc_on_disable(&s_a); iteration();
    row_expect("key: after", "fov", 55.0);
}

/* How a row of case_registry applies a write: through its own setter, clamped to
 * its range at once, or clamped later in the iteration. */
enum { ROW_OWN, ROW_CLAMPS, ROW_LATE, ROW_MODES };
static double s_reg_live, s_reg_want;
static int    s_reg_mode, s_reg_rows, s_reg_writes, s_reg_left;

/// @brief Read the applied value.
static double reg_get(const knob_desc_t* k) { (void)k; return s_reg_live; }

/** @brief Take a value into the row's range, at once or for reg_iteration. */
static int reg_set(knob_desc_t* k, double v) {
    double lo = k->num_min, hi = k->num_max;
    if (k->type == KNOB_BOOL) { lo = 0.0; hi = 1.0; }
    if (k->type == KNOB_ENUM) { lo = 0.0; hi = k->enum_count - 1; }
    if (k->type != KNOB_FLOAT) v = floor(v + 0.5);
    s_reg_want = lo == hi || (v == 0.0 && k->zero_label) ? v : fmax(lo, fmin(hi, v));
    if (s_reg_mode == ROW_CLAMPS) s_reg_live = s_reg_want;
    return 0;
}

/** @brief One iteration of the host loop with a row of case_registry. */
static void reg_iteration(void) OP_REQUIRES(sim) {
    (void)knob_queue_drain();
    s_reg_live = s_reg_want;
}

/** @brief The player asks a row for a value, a mod writes another one, and the row is saved: the parser takes the file, and it holds what the row read back, or nothing new when that is the start value.
 * @param id The row.
 * @param v The player's value.
 * @param other The mod's.
 * @param one_drain Whether both writes go into one drain. */
static void reg_case(const char* id, double v, double other, int one_drain) OP_REQUIRES(sim) {
    static const char* const modes[ROW_MODES] = { "own setter", "clamps", "late" };
    session_start();
    knob_desc_t* k = knob_registry_find(id);
    double (*const get)(const knob_desc_t*) = k->get_num;
    int (*const set)(knob_desc_t*, double) = k->set_num;
    if (s_reg_mode != ROW_OWN) {
        k->get_num = reg_get;
        k->set_num = reg_set;
        s_reg_live = s_reg_want = k->boot_num;
    }
    char want[KNOB_STR_MAX] = "", below[KNOB_STR_MAX] = "", start[KNOB_STR_MAX] = "";
    (void)knob_config_value_str(k, start, sizeof start);
    (void)knob_request_num(k, v, knob_writer(KNOB_WRITER_MENU));
    if (!one_drain) {
        reg_iteration();
        (void)knob_config_value_str(k, want, sizeof want);
    }
    (void)knob_request_num(k, other, (knob_writer_t){ KNOB_WRITER_MOD, "a" });
    reg_iteration();
    openpete_settings_save_mark(id);
    (void)openpete_settings_save_flush("test");
    s_reg_writes++;
    const int rc = restart_rc();
    const char* saved = openpete_config_saved_knob(id);
    if (!saved) {
        s_reg_left++;
        if (openpete_config_knob_value_below_saved(id, below, sizeof below) != 1) snprintf(below, sizeof below, "%s", k->def_str ? k->def_str : "");
    }
    const int same = one_drain || s_reg_mode == ROW_OWN || knob_config_values_equal(k, want, saved ? saved : below) ||
                     (!saved && knob_config_values_equal(k, want, start));
    if (rc != OPENPETE_EXIT_OK || !same) {
        s_bad++;
        printf("  FAIL %s (%s%s): asked %g, row read %s, file %s, parser rc %d\n", id, modes[s_reg_mode],
               one_drain ? ", one drain" : "", v, want, saved ? saved : "-", rc);
    }
    k->get_num = get;
    k->set_num = set;
}

/** @brief Give every numeric row that can be saved values below, on, between and above its bounds, in each way of applying them. */
static void case_registry(void) OP_REQUIRES(sim) {
    size_t n = 0;
    const knob_desc_t* ks = knob_registry(&n);
    for (size_t i = 0; i < n; i++) {
        const knob_desc_t* k = &ks[i];
        if (!k->set_num || k->mut != KNOB_LIVE || k->type == KNOB_ACTION || k->type == KNOB_STRING || cfg_schema_find_id(k->id) < 0) continue;
        double lo = k->num_min, hi = k->num_max;
        if (k->type == KNOB_BOOL) { lo = 0.0; hi = 1.0; }
        if (k->type == KNOB_ENUM) { lo = 0.0; hi = k->enum_count - 1; }
        if (lo == hi) hi = lo + 10.0;
        const double mid = k->type == KNOB_FLOAT ? lo + (hi - lo) * 0.3712345 : floor((lo + hi) / 2.0);
        const double v[] = { lo - 1000.0, lo - 1.0, lo, mid, hi, hi + 1.0, hi + 1000.0, 0.0 };
        s_reg_rows++;
        for (s_reg_mode = 0; s_reg_mode < ROW_MODES; s_reg_mode++)
            for (size_t j = 0; j < 2 * sizeof v / sizeof v[0]; j++)
                reg_case(k->id, v[j / 2], v[j / 2] >= hi ? lo : hi, (int)(j % 2));
    }
    printf("  registry: %d rows, %d values, %d of them not in the file\n", s_reg_rows, s_reg_writes, s_reg_left);
}

/** @brief Give every numeric row that can be saved typed values below, on, between and above its bounds with no mod's write: the parser takes each file. */
static void case_typed(void) OP_REQUIRES(sim) {
    size_t n = 0;
    const knob_desc_t* ks = knob_registry(&n);
    int rows = 0, files = 0;
    for (size_t i = 0; i < n; i++) {
        const knob_desc_t* k = &ks[i];
        if (!k->set_num || k->mut != KNOB_LIVE || cfg_schema_find_id(k->id) < 0) continue;
        if (k->type != KNOB_INT && k->type != KNOB_FLOAT) continue;
        const double lo = k->num_min, hi = k->num_max > lo ? k->num_max : lo + 10.0;
        const double v[] = { lo - 1000.0, lo - 1.0, lo, lo + (hi - lo) * 0.3712345, hi, hi + 1.0, hi + 1000.0 };
        rows++;
        for (size_t j = 0; j < sizeof v / sizeof v[0]; j++, files++) {
            session_start();
            knob_registry_find(k->id)->stored_num = lo;   /* the start value of a row the setter leaves alone */
            player_write(k->id, v[j]);
            iteration();
            openpete_settings_save_mark(k->id);
            (void)openpete_settings_save_flush("test");
            const int rc = restart_rc();
            const char* saved = openpete_config_saved_knob(k->id);
            if (rc == OPENPETE_EXIT_OK) continue;
            s_bad++;
            printf("  FAIL %s type %d [%g, %g]: typed %g, file %s, parser rc %d\n", k->id, k->type, k->num_min, k->num_max, v[j], saved ? saved : "-", rc);
        }
    }
    printf("  typed: %d rows, %d files\n", rows, files);
}

/** @brief Parse argv as a start does and return the parser's exit code, refusing instead of warning on a bad config value. */
static int words_parse(openpete_options_t* o, int argc, char** argv) {
    openpete_config_reset();
    openpete_config_set_game_id("spyro-1");
    openpete_options_init(o);
    openpete_options_set_strict(1);
    return openpete_options_parse(o, argc, argv);
}

/** @brief Write a config file, parse it and report whether both level-of-detail and fog mode came out as the game's own. */
static int words_from_file(const char* body) {
    FILE* f = fopen(s_path, "wb");
    if (f) { fputs(body, f); fclose(f); }
    openpete_options_t o;
    char* argv[4] = { (char*)"openpete", (char*)"--config", s_path, NULL };
    return words_parse(&o, 3, argv) == OPENPETE_EXIT_OK && o.lod == OPENPETE_LOD_ORIGINAL &&
           o.fog_mode == OPENPETE_FOG_ORIGINAL;
}

/** @brief Count one check of case_words and report it when it failed. */
static void words_check(const char* what, const char* word, int ok) {
    if (ok) return;
    s_bad++;
    printf("  FAIL %s: %s\n", word, what);
}

/** @brief A mod's write of a row by @p word is taken, the row reads back "classic", and the mod is offered no other spelling. */
static void words_mod(const char* row, const char* word) OP_REQUIRES(sim) {
    const openpete_mod_hc_t h = openpete_mods_hc_find(&s_a, row);
    words_check("a mod's write", word, openpete_mods_hc_set_str(&s_a, h, word) == 0);
    (void)knob_queue_drain();
    char got[32] = "";
    (void)openpete_mods_hc_get_str(&s_a, h, got, sizeof got);
    words_check("a mod's read", word, !strcmp(got, "classic"));
    int offered = 0;
    for (int i = 0; openpete_mods_hc_token(&s_a, h, i, got, sizeof got) >= 0; i++) {
        offered += !strcmp(got, "classic");
        words_check("the former word is offered", word, strcmp(got, "original") != 0);
    }
    words_check("the word is offered once", word, offered == 1);
}

/** @brief A zone saved with @p word is written back with "classic" by a save of another row, and the comment above it stays. */
static void words_saved(const char* word) OP_REQUIRES(sim) {
    char body[256];
    snprintf(body, sizeof body, "# the original\n# >>> openpete managed settings - written by the in-game menus <<<\n"
             "[saved]\nlod = \"%s\"\nfog = \"%s\"\n", word, word);
    words_check("[saved] is read", word, words_from_file(body));
    const char* held = openpete_config_saved_knob("fog");
    words_check("the saved table", word, held && !strcmp(held, "classic"));
    words_check("the save", word, openpete_config_save_knob("ssaa", "2") == 0 && openpete_config_save_flush() == 0);
    char out[1024] = "";
    FILE* f = fopen(s_path, "rb");
    if (f) { out[fread(out, 1, sizeof out - 1, f)] = '\0'; fclose(f); }
    words_check("the zone written back", word, strstr(out, "lod = \"classic\"") && strstr(out, "fog = \"classic\""));
    words_check("the former word is written", word, !strstr(out, "\"original\""));
    words_check("the line above the zone", word, !strncmp(out, "# the original\n", 15));
}

/** @brief Typed flags take @p word, and the args file of a recording made with them names the value "classic". */
static void words_typed(const char* word) {
    openpete_options_t o;
    char movie[] = "words.bk2";
    char* argv[] = { (char*)"openpete", (char*)"--no-config", (char*)"--lod", (char*)word, (char*)"--fog",
                     (char*)word, (char*)"--bk2-record", movie, NULL };
    words_check("typed", word, words_parse(&o, 8, argv) == OPENPETE_EXIT_OK && o.lod == OPENPETE_LOD_ORIGINAL &&
                                   o.fog_mode == OPENPETE_FOG_ORIGINAL);
    words_check("a recording's args file", word,
                o.bk2_record_args && strstr(o.bk2_record_args, "--lod classic --fog classic"));
}

/** @brief Every reader of the LOD and fog values takes "classic" and its former spelling "original", and every writer writes "classic". */
static void case_words(void) OP_REQUIRES(sim) {
    static const char* const words[] = { "classic", "original" };
    for (int i = 0; i < 2; i++) {
        const char* w = words[i];
        char body[256];
        session_start();
        words_typed(w);
        snprintf(body, sizeof body, "lod = \"%s\"\nfog = \"%s\"\n", w, w);
        words_check("a key", w, words_from_file(body));
        snprintf(body, sizeof body, "[args]\n\"--lod\" = \"%s\"\n\"--fog\" = \"%s\"\n", w, w);
        words_check("an [args] entry", w, words_from_file(body));
        words_saved(w);
        session_start();
        words_mod("lod", w);
        words_mod("fog", w);
    }
    char now[32] = "";
    words_check("the row's default", "classic", !strcmp(knob_registry_find("lod")->def_str, "classic"));
    (void)knob_config_value_str(knob_registry_find("lod"), now, sizeof now);
    words_check("the row's saved spelling", "classic", !strcmp(now, "classic"));
    openpete_mods_hc_on_disable(&s_a);
    (void)knob_queue_drain();
}

/** @brief Check what the texture filter row reads, and what the next start reads from the file. */
static void filter_expect(const char* what, const char* row, const char* file) {
    char now[KNOB_STR_MAX];
    const knob_desc_t* k = knob_registry_find("texture_filter");
    k->get_str(k, now, sizeof now);
    if (openpete_texture_filter_mod_of(now) ? strcmp(now, row) : strcmp(row, now)) {
        s_bad++;
        printf("  FAIL %s: the row reads %s, want %s\n", what, now, row);
    }
    openpete_settings_save_mark("texture_filter");
    (void)openpete_settings_save_flush("test");
    const int rc = restart_rc();
    const char* got = s_opts.texture_filter_mod ? s_opts.texture_filter_mod
                      : s_opts.texture_filter == OPENPETE_TEXTURE_FILTER_BILINEAR ? "bilinear" : "nearest";
    if (rc == OPENPETE_EXIT_OK && strcmp(got, file) == 0) return;
    s_bad++;
    printf("  FAIL %s: the file gives %s (rc %d), want %s\n", what, got, rc, file);
}

/** @brief Queue a mod's write of the texture filter and drain it. */
static void filter_write(openpete_mod_t* m, const char* v) OP_REQUIRES(sim) {
    if (openpete_mods_hc_set_str(m, openpete_mods_hc_find(m, "texture_filter"), v) != 0) s_bad += fail("a mod's texture filter");
    iteration();
}

/** @brief A player's texture filter is a mod whose id reads as a number, a list or a remark: the file keeps it, also under two mods' writes, and the row returns to it whichever mod goes first. */
static void case_filter(void) OP_REQUIRES(sim) {
    static const char* const k_ids[] = { "mod:01", "mod:(soft)", "mod:a,b", "mod:a#b", "mod:it's", "bilinear" };
    knob_desc_t* k = knob_registry_find("texture_filter");
    char mod[16], own[KNOB_STR_MAX];
    for (size_t i = 0; i < 2 * sizeof k_ids / sizeof k_ids[0]; i++) {
        const char* mine = k_ids[i / 2];
        openpete_mod_t* first = i % 2 ? &s_a : &s_b;
        openpete_mod_t* last = i % 2 ? &s_b : &s_a;
        session_start();
        if (openpete_mods_hc_set_by(k, mod, sizeof mod, own, sizeof own)) s_bad += fail("the row is a mod's before any wrote it");
        if (knob_request_str(k, mine, knob_writer(KNOB_WRITER_MENU)) != 0) s_bad += fail("the player's texture filter");
        iteration();
        filter_expect("filter: the player's", mine, mine);
        filter_write(&s_a, "mod:a");
        filter_write(&s_b, "mod:b");
        filter_expect("filter: under two mods'", "mod:b", mine);
        if (!openpete_mods_hc_set_by(k, mod, sizeof mod, own, sizeof own) || strcmp(mod, "b") || strcmp(own, mine)) s_bad += fail("who set the row, and the player's own");
        openpete_mods_hc_on_disable(first); iteration();
        filter_expect("filter: one mod off", last == &s_a ? "mod:a" : "mod:b", mine);
        openpete_mods_hc_on_disable(last); iteration();
        filter_expect("filter: both off", mine, mine);
        if (openpete_mods_hc_set_by(k, mod, sizeof mod, own, sizeof own)) s_bad += fail("the row is a mod's after both went off");
    }
}

/** @brief Run every case on a thread that stands in for the host loop's, which drains the request queue. */
static int cases_main(void* p) {
    (void)p;
    OP_ROLE_BIND(sim);
    case_typed();
    run_orders(0);
    run_orders(1);
    mods_alone();
    case_late();
    case_seed();
    case_many();
    case_rounded();
    case_failed_write();
    case_both_off();
    case_back();
    case_key();
    case_registry();
    case_words();
    case_filter();
    return 0;
}

int main(void) {
    const char* tmp = getenv("TMPDIR");
    snprintf(s_path, sizeof s_path, "%s/openpete-hostctl-save-test.toml", (tmp && *tmp) ? tmp : "/tmp");
    openpete_mods_hc_init();
    SDL_Thread* t = SDL_CreateThread(cases_main, "cases", NULL);
    if (!t) return fail("no thread for the cases");
    SDL_WaitThread(t, NULL);
    remove(s_path);
    printf("mod_hostctl_save_test: %s, %d faults in 56 runs\n", s_bad ? "FAIL" : "PASS", s_bad);
    return s_bad != 0;
}
