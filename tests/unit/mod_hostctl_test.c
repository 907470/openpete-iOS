/* tests/unit/mod_hostctl_test.c - the host-control entries' context classes
 * and the free-camera pose read of core/mods/mod_host_control.c, over the
 * dispatch sites of core/mods/mod_chain.c (both included whole) and a stub
 * registry of one presentation row. A shutdown hook and a save-record
 * callback refuse every call, and so does a toggle or level-ready hook
 * opened under one; a toggle hook under a UI section takes the UI
 * section's class (presentation writes queue, gameplay writes refused);
 * freecam_pose_get with a CPU from tick context returns the drive's latest
 * stamp of any tick kind, and with NULL or from another context the
 * record of the last committed stamp. The restore cases run mods that write
 * one row through the real request queue (core/config/knob_request.c): with
 * several writers, each one's disable leaves the row at the most recent value
 * of a writer still enabled, and the last at the player's value. The host
 * services are stubs. */

#include "../../core/mods/mod_chain.c"
#include "../../core/mods/mod_host_control.c"
#include "psx_runtime.h" /* CPUState */

/* ---- stubs: mod_chain.c's collaborators -------------------------------- */

static game_mod_desc_t s_game; /* window [0, 0): no overlay filter */
const game_mod_desc_t* openpete_mods_game_desc(void) { return &s_game; }
uint32_t (*feature_registry_overlay_probe(void))(void) { return NULL; }
static const char* s_hook_owner;
const char* openpete_imgui_guard_hook_owner(void) { return s_hook_owner; }
void openpete_imgui_guard_set_hook_owner(const char* id) { s_hook_owner = id; }
void openpete_mods_link_registered(const char* owner_id, uint32_t addr, uint32_t overlay) {
    (void)owner_id; (void)addr; (void)overlay;
}
op_time_t op_now(void) { return 0; }
OPENPETE_THREAD_LOCAL int openpete_mods_in_present;
int openpete_speculative;
int openpete_replaying;
unsigned openpete_canon_tick;
unsigned op_role_mask(void) { return (unsigned)OP_ROLE_BIT_sim; }
void op_role__assert_sim(op_role_site_t* site) { (void)site; }
void op_role__bind_sim(op_role_site_t* site) { (void)site; }
void* openpete_psx_to_host_ptr(uint32_t addr) { (void)addr; return NULL; }
void call_by_address(CPUState* cpu, uint32_t addr) { (void)openpete_mods_dispatch(cpu, addr); }
void openpete_mods_bus_frame_note(void) { }

/* ---- stubs: the mod records ------------------------------------------- */

struct openpete_mod {
    const char* id;
    int enabled;
};
static struct openpete_mod s_mod = { "m1", 1 };
static struct openpete_mod s_mod_b = { "m2", 1 };
static struct openpete_mod s_mod_c = { "m3", 1 };
int mod_owner_enabled(const openpete_mod_t* m) { return m->enabled; }
int mod_owner_closed(const openpete_mod_t* m) { (void)m; return 0; }
const char* mod_owner_tag(const openpete_mod_t* m) { return m->id; }
const char* mod_owner_id(const openpete_mod_t* m) { return m->id; }
int mod_owner_posture(const openpete_mod_t* m) { (void)m; return 0; }

/* ---- stubs: the registry -------------------------------- */

static double s_fov = 60.0;
/** @brief The fov row's getter. */
static double fov_get(const knob_desc_t* k) { (void)k; return s_fov; }
/** @brief The fov row's setter. */
static int fov_set(knob_desc_t* k, double v) { (void)k; s_fov = v; return 0; }
static double s_slot;
/** @brief The state_slot row's getter. */
static double slot_get(const knob_desc_t* k) { (void)k; return s_slot; }
/** @brief The state_slot row's setter. */
static int slot_set(knob_desc_t* k, double v) { (void)k; s_slot = v; return 0; }

static char s_text[KNOB_STR_MAX] = "plain";
/** @brief The text row's getter. */
static void text_get(const knob_desc_t* k, char* buf, size_t cap) { (void)k; snprintf(buf, cap, "%s", s_text); }
/** @brief The text row's setter. */
static int text_set(knob_desc_t* k, const char* v) { (void)k; snprintf(s_text, sizeof s_text, "%s", v); return 0; }

#define ROW_N 5
static const char* const k_choice[] = { "nearest", "bilinear" };
static knob_desc_t s_rows[ROW_N];
/** @brief Fill the stub registry: one presentation row, one gameplay row, a text row, a one-token row and a comma-list row. */
static void rows_init(void) {
    memset(s_rows, 0, sizeof s_rows);
    s_rows[0].id = "fov"; s_rows[0].type = KNOB_FLOAT; s_rows[0].mut = KNOB_LIVE;
    s_rows[0].num_min = 30.0f; s_rows[0].num_max = 120.0f;
    s_rows[0].get_num = fov_get; s_rows[0].set_num = fov_set;
    s_rows[0].effect = KNOB_EFFECT_PRESENTATION;
    s_rows[1].id = "state_slot"; s_rows[1].type = KNOB_INT; s_rows[1].mut = KNOB_LIVE;
    s_rows[1].num_min = 0.0f; s_rows[1].num_max = 9.0f;
    s_rows[1].get_num = slot_get; s_rows[1].set_num = slot_set;
    s_rows[1].effect = KNOB_EFFECT_GAMEPLAY;
    s_rows[2].id = "text"; s_rows[2].type = KNOB_STRING; s_rows[2].mut = KNOB_LIVE;
    s_rows[2].get_str = text_get; s_rows[2].set_str = text_set;
    s_rows[2].effect = KNOB_EFFECT_PRESENTATION;
    s_rows[3] = s_rows[2];
    s_rows[3].id = "choice"; s_rows[3].enum_values = k_choice; s_rows[3].enum_count = 2;
    s_rows[3].flags = KNOB_FLAG_ONE_TOKEN;
    s_rows[4] = s_rows[3];
    s_rows[4].id = "list"; s_rows[4].flags = 0;
}
knob_desc_t* knob_registry(size_t* n) { *n = ROW_N; return s_rows; }
knob_desc_t* knob_registry_find(const char* id) {
    for (int i = 0; i < ROW_N; i++)
        if (!strcmp(s_rows[i].id, id)) return &s_rows[i];
    return NULL;
}
int knob_is_env_row(const knob_desc_t* k) { (void)k; return 0; }
void knob_value_str(const knob_desc_t* k, char* buf, size_t cap) { (void)k; snprintf(buf, cap, "-"); }
void knob_set_save_filter(knob_save_filter_fn fn) { (void)fn; }

/* ---- stubs: the host services ----------------------------------------- */

const char* game_get_id(void) { return "spyro-1"; }
void openpete_bugrec_taint(openpete_bugrec_taint_t kind) { (void)kind; }
int openpete_bugreport_note_open(void) { return 0; }
void openpete_camlock_mailbox_set(unsigned mask, const double v[5]) { (void)mask; (void)v; }
int openpete_camlock_published_pose(double v[6]) { (void)v; return 0; }
bool openpete_freecam_active(void) { return true; }
int openpete_freecam_pending_active(void) { return -1; }
void openpete_freecam_pose_request(unsigned mask, const double v[6]) { (void)mask; (void)v; }
void openpete_freecam_request_active(bool on) { (void)on; }
/* The committed record at x = 100, the latest stamp (a speculative tick's) at x = 200. */
int openpete_freecam_published_pose(double v[6]) {
    for (int i = 0; i < 6; i++) v[i] = 0.0;
    v[0] = 100.0;
    return 1;
}
int openpete_freecam_tick_pose(double v[6]) {
    for (int i = 0; i < 6; i++) v[i] = 0.0;
    v[0] = 200.0;
    return 1;
}
void openpete_osd_notify(const char* src, const char* key, uint32_t flags, const char* fmt, ...) {
    (void)src; (void)key; (void)flags; (void)fmt;
}
int openpete_rewind_enabled(void) { return 0; }
int openpete_screenshot_pending(void) { return 0; }

/* ---- checks ------------------------------------------------------------- */

static int s_fail;
#define CHECK(cond, ...) do { if (!(cond)) { fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
    fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); s_fail = 1; } } while (0)

/** @brief Write the presentation row and the gameplay row from the current site.
 * @param pres Receives the presentation write's result.
 * @param game Receives the gameplay write's result. */
static void writes(int* pres, int* game) {
    *pres = openpete_mods_hc_set_num(&s_mod, openpete_mods_hc_find(&s_mod, "fov"), 90.0);
    *game = openpete_mods_hc_set_num(&s_mod, openpete_mods_hc_find(&s_mod, "state_slot"), 3.0);
}

/** @brief The class of a site opened under another: a refusing site's class holds through a toggle or level-ready hook opened under it; a UI section's holds as HC_OTHER. */
static void case_nested_classes(void) {
    int p = 0, g = 0;
    openpete_mods_site_claim_guest();
    openpete_mods_site_t outer = openpete_mods_site_open(OPENPETE_MODS_CTX_TOGGLE);
    writes(&p, &g);
    CHECK(p == 0 && g == 0, "toggle hook under GUEST is tick context: %d %d", p, g);
    openpete_mods_site_close(outer);

    static const openpete_mods_ctx refusing[] = { OPENPETE_MODS_CTX_SHUTDOWN,
                                                  OPENPETE_MODS_CTX_SAVE_RECORD };
    static const openpete_mods_ctx inner_kinds[] = { OPENPETE_MODS_CTX_TOGGLE,
                                                     OPENPETE_MODS_CTX_LEVEL,
                                                     OPENPETE_MODS_CTX_UI };
    for (size_t i = 0; i < sizeof refusing / sizeof refusing[0]; i++) {
        outer = openpete_mods_site_open(refusing[i]);
        writes(&p, &g);
        CHECK(p == -1 && g == -1, "site %d refuses: %d %d", (int)refusing[i], p, g);
        for (size_t j = 0; j < sizeof inner_kinds / sizeof inner_kinds[0]; j++) {
            const openpete_mods_site_t inner = openpete_mods_site_open(inner_kinds[j]);
            writes(&p, &g);
            CHECK(p == -1 && g == -1, "site %d under site %d keeps the refusal: %d %d",
                  (int)inner_kinds[j], (int)refusing[i], p, g);
            double v = 0.0;
            CHECK(openpete_mods_hc_get_num(&s_mod, 0, &v) == -1,
                  "a read from site %d under site %d is refused", (int)inner_kinds[j], (int)refusing[i]);
            openpete_mods_site_close(inner);
        }
        openpete_mods_site_close(outer);
    }

    outer = openpete_mods_site_open(OPENPETE_MODS_CTX_UI);
    const openpete_mods_site_t inner = openpete_mods_site_open(OPENPETE_MODS_CTX_TOGGLE);
    writes(&p, &g);
    CHECK(p == 0 && g == -1, "toggle hook under a UI section takes HC_OTHER: %d %d", p, g);
    openpete_mods_site_close(inner);
    openpete_mods_site_close(outer);
    writes(&p, &g);
    CHECK(p == 0 && g == -1, "GUEST with no override frame is HC_OTHER: %d %d", p, g);
}

/** @brief freecam_pose_get: the latest stamp with a CPU from tick context, the committed record with NULL or from another context. */
static void case_freecam_pose_get(void) {
    CPUState cpu;
    memset(&cpu, 0, sizeof cpu);
    openpete_mod_cam_pose_t out = { .struct_size = sizeof out };
    openpete_mods_site_claim_guest();
    openpete_mods_site_t site = openpete_mods_site_open(OPENPETE_MODS_CTX_TOGGLE);
    CHECK(openpete_mods_hc_freecam_pose_get(&s_mod, &cpu, &out) == 0 && out.x == 200.0,
          "a CPU from tick context reads the drive's latest stamp: x=%g", out.x);
    CHECK(openpete_mods_hc_freecam_pose_get(&s_mod, NULL, &out) == 0 && out.x == 100.0,
          "NULL from tick context reads the committed record: x=%g", out.x);
    openpete_mods_site_close(site);
    site = openpete_mods_site_open(OPENPETE_MODS_CTX_UI);
    CHECK(openpete_mods_hc_freecam_pose_get(&s_mod, &cpu, &out) == 0 && out.x == 100.0,
          "a CPU outside tick context reads the committed record: x=%g", out.x);
    openpete_mods_site_close(site);
    site = openpete_mods_site_open(OPENPETE_MODS_CTX_SHUTDOWN);
    CHECK(openpete_mods_hc_freecam_pose_get(&s_mod, &cpu, &out) == -1, "a shutdown hook is refused");
    openpete_mods_site_close(site);
}

/** @brief Write the fov row as a mod does from a toggle hook.
 * @param m The mod.
 * @param v The value. */
static void mod_fov(openpete_mod_t* m, double v) {
    const openpete_mods_site_t site = openpete_mods_site_open(OPENPETE_MODS_CTX_TOGGLE);
    CHECK(openpete_mods_hc_set_num(m, openpete_mods_hc_find(m, "fov"), v) == 0, "%s writes fov", m->id);
    openpete_mods_site_close(site);
}

/** @brief Write the fov row as a mod and drain the queue.
 * @param m The mod.
 * @param v The value. */
static void mod_fov_now(openpete_mod_t* m, double v) OP_REQUIRES(sim) { mod_fov(m, v); (void)knob_queue_drain(); }

/** @brief Write the fov row as the settings menu and drain the queue. */
static void player_fov_now(double v) OP_REQUIRES(sim) {
    (void)knob_request_num(&s_rows[0], v, knob_writer(KNOB_WRITER_MENU));
    (void)knob_queue_drain();
}

/** @brief Switch a mod off, drain, and check the fov row.
 * @param m The mod.
 * @param want The value the row must hold.
 * @param what The case. */
static void off_expect(openpete_mod_t* m, double want, const char* what) OP_REQUIRES(sim) {
    openpete_mods_hc_on_disable(m);
    (void)knob_queue_drain();
    CHECK(s_fov == want, "%s: %s off: fov %g, want %g", what, m->id, s_fov, want);
}

/** @brief Return what the settings writer is told of the fov row (openpete_mods_hc_player_value). */
static int save_owner(void) {
    double num;
    char str[KNOB_STR_MAX];
    return openpete_mods_hc_player_value(&s_rows[0], &num, str);
}

/** @brief Mods that write one row: every order of switching them off ends at the player's value, and each step leaves a value of a mod still on. */
static void case_restore_shared_row(void) OP_REQUIRES(sim) {
    openpete_mod_t *a = &s_mod, *b = &s_mod_b, *c = &s_mod_c;
    (void)knob_queue_drain();
    hc_lock(); s_ledger_n = 0; hc_unlock();
    s_fov = 60.0;

    mod_fov_now(a, 70.0); mod_fov_now(b, 80.0);
    off_expect(b, 70.0, "younger first"); off_expect(a, 60.0, "younger first");
    mod_fov_now(a, 70.0); mod_fov_now(b, 80.0);
    off_expect(a, 80.0, "older first"); off_expect(b, 60.0, "older first");

    /* Both writes in one drain, as from two entry functions at boot. */
    mod_fov(a, 70.0); mod_fov(b, 80.0); (void)knob_queue_drain();
    off_expect(b, 70.0, "one drain"); off_expect(a, 60.0, "one drain");

    /* The older mod writes again, over the younger's value. */
    mod_fov_now(a, 70.0); mod_fov_now(b, 80.0); mod_fov_now(a, 75.0);
    CHECK(save_owner() == -1, "a rewritten row is not saved");
    off_expect(a, 80.0, "rewrite"); off_expect(b, 60.0, "rewrite");
    mod_fov_now(a, 70.0); mod_fov_now(b, 80.0); mod_fov_now(a, 75.0); mod_fov_now(b, 85.0);
    off_expect(b, 75.0, "rewrite both"); off_expect(a, 60.0, "rewrite both");

    /* Three mods, every order. */
    openpete_mod_t* const mods[3] = { a, b, c };
    static const int order[6][3] = { {0,1,2}, {0,2,1}, {1,0,2}, {1,2,0}, {2,0,1}, {2,1,0} };
    for (int o = 0; o < 6; o++) {
        int on[3] = { 1, 1, 1 };
        for (int i = 0; i < 3; i++) mod_fov_now(mods[i], 70.0 + 10.0 * i);
        for (int s = 0; s < 3; s++) {
            on[order[o][s]] = 0;
            double want = 60.0;
            for (int i = 0; i < 3; i++) if (on[i]) want = 70.0 + 10.0 * i;
            off_expect(mods[order[o][s]], want, "three mods");
        }
    }

    /* The player's change between the mods' writes becomes the value to return to. */
    mod_fov_now(a, 70.0); player_fov_now(65.0); mod_fov_now(b, 80.0);
    off_expect(b, 65.0, "player between"); off_expect(a, 65.0, "player between");
    mod_fov_now(a, 70.0); mod_fov_now(b, 80.0); player_fov_now(62.0);
    CHECK(save_owner() == 0, "the player's value is saved");
    off_expect(b, 62.0, "player last"); off_expect(a, 62.0, "player last");
}

/** @brief Two mods on a text row: the player's text returns after both are off. */
static void case_restore_shared_text(void) OP_REQUIRES(sim) {
    static const char* const text[2] = { "one", "two" };
    openpete_mod_t* const mods[2] = { &s_mod, &s_mod_b };
    for (int i = 0; i < 2; i++) {
        const openpete_mods_site_t site = openpete_mods_site_open(OPENPETE_MODS_CTX_TOGGLE);
        CHECK(openpete_mods_hc_set_str(mods[i], openpete_mods_hc_find(mods[i], "text"), text[i]) == 0,
              "%s writes text", mods[i]->id);
        openpete_mods_site_close(site);
        (void)knob_queue_drain();
    }
    openpete_mods_hc_on_disable(mods[1]);
    (void)knob_queue_drain();
    CHECK(!strcmp(s_text, "one"), "text after the younger is off: %s", s_text);
    openpete_mods_hc_on_disable(mods[0]);
    (void)knob_queue_drain();
    CHECK(!strcmp(s_text, "plain"), "text after both are off: %s", s_text);
}

/** @brief A one-token row takes one of its tokens whole and no number; a row with a vocabulary and without the flag takes a comma list. */
static void case_one_token(void) {
    const openpete_mods_site_t site = openpete_mods_site_open(OPENPETE_MODS_CTX_TOGGLE);
    const openpete_mod_hc_t h = openpete_mods_hc_find(&s_mod, "choice");
    const openpete_mod_hc_t list = openpete_mods_hc_find(&s_mod, "list");
    static const char* const bad[] = { "", "none", "1", "nearest,bilinear", "Nearest" };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
        CHECK(openpete_mods_hc_set_str(&s_mod, h, bad[i]) == -1, "one-token row refuses \"%s\"", bad[i]);
    double v = 0.0;
    CHECK(openpete_mods_hc_set_num(&s_mod, h, 1.0) == -1 && openpete_mods_hc_get_num(&s_mod, h, &v) == -1,
          "one-token row has no number");
    CHECK(openpete_mods_hc_set_str(&s_mod, h, "bilinear") == 0, "one-token row takes a token");
    CHECK(openpete_mods_hc_set_str(&s_mod, list, "nearest,bilinear") == 0, "a list row takes a list");
    char tok[16] = "";
    CHECK(openpete_mods_hc_token(&s_mod, h, 1, tok, sizeof tok) == 8 && !strcmp(tok, "bilinear"),
          "token 1: %s", tok);
    openpete_mods_site_close(site);
}

/** @brief Run every case on a thread that stands in for the host loop's, which drains the request queue. */
static int cases_main(void* p) {
    (void)p;
    OP_ROLE_BIND(sim);
    case_nested_classes();
    case_freecam_pose_get();
    case_restore_shared_row();
    case_restore_shared_text();
    case_one_token();
    return 0;
}

int main(void) {
    rows_init();
    openpete_mods_hc_init();
    SDL_Thread* t = SDL_CreateThread(cases_main, "cases", NULL);
    CHECK(t, "no thread for the cases");
    SDL_WaitThread(t, NULL);
    if (s_fail) {
        fprintf(stderr, "mod_hostctl_test: FAIL\n");
        return 1;
    }
    fprintf(stderr, "mod_hostctl_test: PASS\n");
    return 0;
}
