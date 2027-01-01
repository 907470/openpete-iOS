// games/spyro-2/features/levelwarp.c - jump to any level from the dev
// overlay (M key), from anywhere.
//
// --skip-to-level only works at boot: it hijacks the title screen's demo-
// timeout transition once and then latches. This module adds a level
// dropdown + Warp button to the overlay's Gameplay section that works
// mid-session, so switching levels for an A/B is not a relaunch. The
// dropdown, the button and the click queue are the shared overlay half
// (games/common/features/levelwarp_ui.c); this file supplies the route
// probe and the guest writes.
//
// Three routes, picked from the live game state:
//
// 1. In a level or a home world: the game's own level exit, the call the
//    pause menu's Exit Level makes, func_80019928(-1) (0x80018420), then the
//    destination word it stored, D_8006715C, set to the target. The exit
//    stores the transition state D_800681C8 = 7, whose machine
//    (func_titlescreen_and_loading_80071BD4) pulls in the loading overlay,
//    copies D_8006715C to g_NextLevelNum (0x80071FC4) and loads it. No
//    progress word is written on this path: gems, orbs, talismans, lives,
//    abilities, the per-level collected state and the selected save stay as
//    the game holds them, as on a portal or an Exit Level. The call runs from
//    a hook on the draw function's entry (func_800156FC), after the tick's
//    update, where the game's own exits have also run by the draw.
//
//    Arrival in a home world places Spyro at the portal of the level left:
//    the machine stores the left level's index in D_80066FD0 (0x80071FCC)
//    and, once the home world is loaded, looks for the portal record whose
//    destination byte (+0x42) is D_80064994[D_80066FD0] (0x800729E0); with
//    no match it reads its record from address 0. A warp into a home world
//    from outside it therefore rewrites D_80066FD0, once the machine has
//    stored it (D_800698F0 2), to the first level index whose home world
//    (D_80064B84) is the target and that has an arrival point
//    (D_80064A34 not 0xFF): Spyro arrives at that level's portal.
//
//    Leaving Glimmer (index 1) while Summer Forest's visited byte
//    0x8006B084[0] is 0 runs the story step func_80019230(4) (0x80071DC0)
//    instead of the load, which ends in Summer Forest; from there the route
//    takes only Summer Forest as its target.
//
//    A boss level (26, 46, 66) is never entered through state 7: its step 4
//    (func_80019C40, 0x8001A014) leaves for gameplay only in a home world
//    (D_80066EE4, level number % 10 == 0, stored at 0x80070574), so a boss
//    load stops there. The route makes the home worlds' own boss entries
//    instead, from the same draw hook:
//      - Crush (26) and Gulp (46): func_8001A290, the call the home world's
//        boss door makes (0x80076FF8 in the home-world overlays), which
//        enters state 8 (func_8001A2FC) with D_8006715C = g_NextLevelNum + 16;
//        the route then stores the target there. State 8 sinks Spyro, pulls
//        in the loading overlay, loads D_8006715C and drops Spyro into the
//        arena. Its step 0 plays the boss's intro first, from Summer Forest
//        (index 0) while Crush's visited byte 0x8006B08C is 0 through
//        func_80019230(6), from Autumn Plains (index 9) while Gulp's
//        0x8006B098 is 0 through func_80019230(10); each intro ends in its
//        own boss. When that intro is not the target's, the hook on
//        func_80019230's entry makes the stores of the branch past the intro
//        (0x8001A480: D_800698F0 1, D_800698EC 0, D_800670C8 1) in place of
//        the call.
//      - Ripto (66): func_80019230(14), Winter Tundra's call (0x80076F94),
//        which plays the intro cutscene (level 79) and then loads 66; with
//        Ripto's visited byte 0x8006B0A0 set it stores g_NextLevelNum = 66
//        after the call, as Winter Tundra does, and the transition loads 66
//        with no cutscene (0x800197DC).
//    Neither path reads the Glimmer story step, so a boss target is open
//    from Glimmer.
//
//    Two routes into the loader without the exit were disproved, both on the
//    overlay the level's own overlay shadows:
//      - g_NextLevelNum plus the loader state the transition entry
//        func_80019230 sets (its type-0 row): the loader calls into
//        0x80070498, an address the resident level overlay owns, and the
//        game hangs there.
//      - the same with the transition entry's portal rows (5, 9, 13): the
//        loader state never advances and the update spins calling
//        0x800709FC, again an address the level overlay owns.
//    Both mean the loading overlay must be pulled in by the game's own exit
//    before anything calls into it, which func_80019928's state 7 does.
//
// 2. At the title screen: hand off to the existing --skip-to-level
//    machinery (spyro2_skip_set), which induces the demo-timeout
//    transition at the next Press-Start window. That path resets progress,
//    exactly as a fresh --skip-to-level boot does. The menus Press Start
//    opens run inside the title (loader state 0, mode word 0x80067E04 1 or
//    2), and the press-start window is mode 0, so from a menu the warp
//    first makes the menu's own Triangle back-out: the body of
//    func_titlescreen_and_loading_80077190 (stores 0x80067E04 = 0,
//    0x80067E0C = 4, 0x80067E00 = 0, then the card driver's synchronous
//    wait func_titlescreen_and_loading_8007DC3C(0, 0x80067E68, 0x80067E6C)
//    and its stop func_titlescreen_and_loading_8007CCD8), from exactly the
//    menu states whose handlers call it. The stop matters: the card driver
//    hooks VSync callback slot 7 into title-overlay code that a level load
//    overwrites. The back-out is a guest call, so it runs from a hook on
//    the title update's entry (func_titlescreen_and_loading_80079DF0), a
//    call boundary inside the game's tick.
//
// 3. In the attract demo: the demo's own end, its demo-mode word and the
//    recording-spent flag 0x80067178, which the per-tick check at 0x80015ACC
//    (func_800159C8) reads; the demo returns to the title and route 2 takes
//    the target.
//
// The overlay runs outside the sim, so a click only queues a request; every
// guest write happens in the draw hook, the leaving step and the title
// update hook below. Intentional, opt-in gameplay divergence like the debug
// freecam: unclicked, this module writes zero guest words, so a default run
// stays oracle-clean.
//
// Addresses from spyro-2/psx.map and the asm cited above.

#include "levelwarp.h"

#include "feature_registry.h"
#include "features/levelwarp_ui.h"
#include "openpete_fiber.h"     /* openpete_speculative */
#include "openpete_log.h"
#include "features/guest_call.h"  /* game_guest_call: a host-initiated guest call */
#include "psx_runtime_internal.h"   /* CPUState + its read/write callbacks */
#include "spyro-2/skip_to_level.h"
#include "openpete_thread_roles.h"

#define S2_GAME_STATE       0x800681C8u /* D_800681C8: 0 gameplay, 4 pause menu,
                                           11 title (func_8001AAA4) */
#define S2_NEXT_LEVEL_NUM   0x80066F90u /* the level number the loader loads */
#define S2_DEMO_MODE        0x80067024u /* 1 while an attract demo is running */
#define S2_DEMO_SPENT       0x80067178u /* set when the recording has run out */
#define S2_TITLE_MODE       0x80067E04u /* 0 title, 1 and 2 the Press Start menus */
#define S2_TITLE_SUBSTATE   0x80067E0Cu
#define S2_TITLE_TIMER      0x80067E00u
#define S2_CARD_SYNC        0x8007DC3Cu /* func_titlescreen_and_loading_8007DC3C */
#define S2_CARD_STOP        0x8007CCD8u /* func_titlescreen_and_loading_8007CCD8 */
#define S2_CARD_SYNC_CMD    0x80067E68u
#define S2_CARD_SYNC_RESULT 0x80067E6Cu
#define S2_TITLE_UPDATE     0x80079DF0u /* func_titlescreen_and_loading_80079DF0 */
#define S2_OVERLAY_TITLE    34u         /* titlescreen_and_loading */
#define S2_DRAW             0x800156FCu /* func_800156FC, the per-tick draw */
#define S2_LEAVE_LEVEL      0x80019928u /* func_80019928(r): r < 0 the pause
                                           menu's Exit Level (0x80018420) */
#define S2_EXIT_MENU        0xFFFFFFFFu /* r = -1 */
#define S2_DESTINATION      0x8006715Cu /* D_8006715C, copied to g_NextLevelNum */
#define S2_LEVEL_INDEX      0x80066F54u /* g_LevelIndex, 0..28 */
#define S2_PREV_INDEX       0x80066FD0u /* D_80066FD0, the index of the level left */
#define S2_TRANSITION_STEP  0x800698F0u /* D_800698F0; 2 from the load's start */
#define S2_VISITED          0x8006B084u /* bytes [index] */
#define S2_INDEX_OF_LEVEL   0x80064940u /* bytes [level number] -> index */
#define S2_HOME_OF_INDEX    0x80064B84u /* bytes [index] -> home world number */
#define S2_ARRIVAL_OF_INDEX 0x80064A34u /* bytes [index] -> arrival point, 0xFF none */
#define S2_INDEX_COUNT      29u

#define S2_GS_TITLE         11u
#define S2_GS_PAUSE         4u
#define S2_SUBSTATE_BACKOUT 4u
#define S2_STEP_LOADING     2u
#define S2_GLIMMER_INDEX    1u
#define S2_SUMMER_FOREST    10u
#define S2_NO_ARRIVAL       0xFFu
#define S2_BOSS_DIGIT       6u          /* 26, 46, 66: the boss levels */
#define S2_NO_FIXUP         0xFFFFFFFFu
#define S2_NUMBER_OF_INDEX  0x80064994u /* bytes [index] -> level number */
#define S2_ENTER_BOSS       0x8001A290u /* func_8001A290, the boss door's call */
#define S2_STORY            0x80019230u /* func_80019230(k), the story transition */
#define S2_TRANSITION_TICK  0x800698ECu /* D_800698EC */
#define S2_STEP_RESET       0x800670C8u /* D_800670C8 */
#define S2_GS_BOSS_ENTRY    8u          /* D_800681C8 of func_8001A2FC */
#define S2_CRUSH            26u
#define S2_GULP             46u
#define S2_RIPTO            66u
#define S2_INTRO_CRUSH      6u          /* func_80019230 k of Crush's intro */
#define S2_INTRO_GULP       10u         /* and of Gulp's */
#define S2_STORY_RIPTO      14u         /* and of Ripto's arena entry */


/* A title-route warp armed from a menu, waiting for the title update. */
static int s_backout_armed = 0;


/** @brief Makes the stores of the game's demo end: the demo-mode word and the recording-spent flag.
 *
 * The per-tick check at 0x80015ACC (func_800159C8) is gated on the
 * demo-mode word 0x80067024 and fires on the flag 0x80067178 its fade sets
 * when the recording is spent; from there the game returns to the title.
 * @param cpu The guest CPU state. */
static void end_as_demo(CPUState* cpu) {
    cpu->write_word(S2_DEMO_MODE, 1u);
    cpu->write_word(S2_DEMO_SPENT, 1u);
}

static levelwarp_t s_warp;

/** @brief Reports whether the leaving story step diverts an exit from the current level.
 *
 * The transition machine runs func_80019230(4) (0x80071DC0) in place of the
 * load when g_LevelIndex is 1 (Glimmer) and Summer Forest's visited byte
 * 0x8006B084[0] is 0 (tested at 0x80071D9C and 0x80071DB0).
 * @param cpu The guest CPU state.
 * @return 1 when an exit runs the story step, else 0. */
static int exit_runs_story(CPUState* cpu) {
    return cpu->read_word(S2_LEVEL_INDEX) == S2_GLIMMER_INDEX &&
           cpu->read_byte(S2_VISITED) == 0u;
}

/** @brief Reports whether a level number names a boss level (26, 46, 66).
 *
 * @param target The level number.
 * @return 1 for a boss level, else 0. */
static int is_boss(uint32_t target) {
    return target % 10u == S2_BOSS_DIGIT;
}

/** @brief Names why the in-level route cannot reach a target from the current level.
 *
 * From Glimmer with Summer Forest unvisited the exit ends in Summer Forest,
 * so every other target the exit takes is refused; a boss target takes the
 * boss entry, which that story step does not divert.
 * @param cpu The guest CPU state.
 * @param target The destination level number.
 * @return The reason, or NULL. */
static const char* warp_refused(CPUState* cpu, int target) {
    if (target != (int)S2_SUMMER_FOREST && !is_boss((uint32_t)target) &&
        exit_runs_story(cpu))
        return "Glimmer's exit leads to Summer Forest until it is visited";
    return NULL;
}

/** @brief Picks the level index a home-world arrival is placed by, when the left level's own is not usable.
 *
 * The arrival (0x800729E0) places Spyro at the portal of level
 * D_80064994[D_80066FD0], found in the home world's portal records. The
 * left level's index serves when its home world D_80064B84[idx] is the
 * target, it has an arrival point (D_80064A34[idx] not 0xFF) and it is not
 * a boss level (number ending in 6, the test the pause menu's exit makes at
 * 0x800183C8 before it leaves those through a cutscene instead of
 * func_80019928). Otherwise the first index of the target with an arrival
 * point serves. A target that is not a home world (D_80064B84 of its own
 * index differs from it) needs none. An index this returns serves itself,
 * so the leaving step's rewrite is idempotent.
 * @param cpu The guest CPU state.
 * @param left The left level's index, D_80066FD0.
 * @param target The destination level number.
 * @return The index to store in D_80066FD0, or S2_NO_FIXUP. */
static uint32_t arrival_fixup(CPUState* cpu, uint32_t left, uint32_t target) {
    const uint32_t tidx = cpu->read_byte(S2_INDEX_OF_LEVEL + target);
    if (cpu->read_byte(S2_HOME_OF_INDEX + tidx) != target) return S2_NO_FIXUP;
    if (left < S2_INDEX_COUNT &&
        !is_boss(cpu->read_byte(S2_NUMBER_OF_INDEX + left)) &&
        cpu->read_byte(S2_HOME_OF_INDEX + left) == target &&
        cpu->read_byte(S2_ARRIVAL_OF_INDEX + left) != S2_NO_ARRIVAL)
        return S2_NO_FIXUP;
    for (uint32_t i = 0; i < S2_INDEX_COUNT; i++)
        if (cpu->read_byte(S2_HOME_OF_INDEX + i) == target &&
            cpu->read_byte(S2_ARRIVAL_OF_INDEX + i) != S2_NO_ARRIVAL)
            return i;
    return S2_NO_FIXUP;
}

/** @brief Queues the in-level warp for the draw hook, which makes the game's exit call.
 *
 * The queued target is the warp's own (w->target, set by the drain).
 * @param w The warp; unused.
 * @param cpu The guest CPU state; unused.
 * @param target_id The destination level number; unused.
 * @return LEVELWARP_QUEUED. */
static int warp_start(levelwarp_t* w, CPUState* cpu, int target_id) {
    (void)w;
    (void)cpu;
    (void)target_id;
    return LEVELWARP_QUEUED;
}

/** @brief Makes a home world's boss entry toward a boss level.
 *
 * Ripto's arena: func_80019230(14), then g_NextLevelNum = 66 when its
 * visited byte is set (0x80076F94..0x80076FB4). Crush's and Gulp's:
 * func_8001A290, then D_8006715C = target, the level state 8 loads.
 * @param cpu The guest CPU state.
 * @param target The boss level number. */
static void enter_boss(CPUState* cpu, uint32_t target) {
    if (target == S2_RIPTO) {
        game_guest_call(cpu, S2_STORY, 1, S2_STORY_RIPTO, 0u, 0u);
        const uint32_t idx = cpu->read_byte(S2_INDEX_OF_LEVEL + target);
        if (cpu->read_byte(S2_VISITED + idx) != 0u)
            cpu->write_word(S2_NEXT_LEVEL_NUM, target);
        return;
    }
    game_guest_call(cpu, S2_ENTER_BOSS, 0, 0u, 0u, 0u);
    cpu->write_word(S2_DESTINATION, target);
}

/** @brief Draw-entry hook that makes a queued warp's exit call and sets its destination.
 *
 * Inert unless a warp is queued, and on a speculative tick. The route is
 * read again after the tick's update: gameplay live, D_800681C8 0, the
 * demo-mode word 0 and no refusal from warp_refused. Open, a boss target
 * takes enter_boss and any other calls func_80019928(-1), the pause menu's
 * Exit Level, then stores the target in D_8006715C; either moves the warp
 * to LEVELWARP_LEAVING. Closed, it drops the request with a log line.
 * @param cpu The guest CPU state at the draw function's entry.
 * @param addr Unused.
 * @return 0, so the draw runs. */
static int on_draw(CPUState* cpu, uint32_t addr) {
    OP_ROLE_ASSERT(sim);
    (void)addr;
    if (s_warp.phase != LEVELWARP_QUEUED || openpete_speculative) return 0;
    const int target = (int)s_warp.target;
    if (!spyro2_skip_gameplay_live(cpu) || cpu->read_word(S2_GAME_STATE) != 0u ||
        cpu->read_word(S2_DEMO_MODE) != 0u || warp_refused(cpu, target)) {
        OPL_INFO_F("levelwarp", "dropped (the route closed before the exit "
                   "call, D_800681C8 %u)", (unsigned)cpu->read_word(S2_GAME_STATE));
        levelwarp_reset(&s_warp);
        return 0;
    }
    const uint32_t cur = cpu->read_word(S2_NEXT_LEVEL_NUM);
    if (is_boss((uint32_t)target)) {
        enter_boss(cpu, (uint32_t)target);
    } else {
        game_guest_call(cpu, S2_LEAVE_LEVEL, 1, S2_EXIT_MENU, 0u, 0u);
        cpu->write_word(S2_DESTINATION, (uint32_t)target);
    }
    OPL_INFO_F("levelwarp", "leaving level %u for %d", (unsigned)cur, target);
    levelwarp_called(&s_warp);
    return 0;
}

/** @brief Story-transition entry hook that keeps a boss warp from playing another boss's intro.
 *
 * Inert unless D_800681C8 reads 8, the state of the boss entry
 * func_8001A2FC, whose step 0 calls func_80019230(6) (Crush's intro) or
 * func_80019230(10) (Gulp's) by the level it leaves (0x8001A438,
 * 0x8001A470), and D_8006715C names another boss. The game enters state 8 at
 * step 0 in func_8001A290 alone, which stores in D_8006715C the number of the
 * level it leaves plus 16, the boss of that intro; a warp stores its target
 * there. (The end of an intro enters state 8 at step 1, 0x80074618.) The hook
 * then makes the stores of the step's other branch (0x8001A480: D_800698F0 1,
 * D_800698EC 0, D_800670C8 1) and skips the call; state 8 then loads
 * D_8006715C. It reads guest state alone, so a speculative tick takes the
 * same path, and so does a process that loads a state saved during the warp.
 * @param cpu The guest CPU state at func_80019230's entry; a0 holds k.
 * @param addr Unused.
 * @return 1 when the call is skipped, else 0. */
static int on_story(CPUState* cpu, uint32_t addr) {
    OP_ROLE_ASSERT(sim);
    (void)addr;
    if (cpu->read_word(S2_GAME_STATE) != S2_GS_BOSS_ENTRY) return 0;
    const uint32_t k = cpu->a0, target = cpu->read_word(S2_DESTINATION);
    if ((k != S2_INTRO_CRUSH && k != S2_INTRO_GULP) || !is_boss(target)) return 0;
    const uint32_t intro_boss = k == S2_INTRO_CRUSH ? S2_CRUSH : S2_GULP;
    if (intro_boss == target) return 0;
    cpu->write_word(S2_TRANSITION_STEP, 1u);
    cpu->write_word(S2_TRANSITION_TICK, 0u);
    cpu->write_word(S2_STEP_RESET, 1u);
    if (!openpete_speculative)
        OPL_INFO_F("levelwarp", "skipped the intro of level %u", (unsigned)intro_boss);
    return 1;
}

/** @brief Arrival test: gameplay live and the transition state back at 0.
 *
 * A boss entry runs its intro cutscene in a cutscene level (70 and up) and
 * drops Spyro into the arena in state 8, both while the loader reports a
 * level resident; gameplay starts when D_800681C8 returns to 0.
 * @param cpu The guest CPU state.
 * @return 1 once arrived, else 0. */
static int warp_arrived(CPUState* cpu) {
    return spyro2_skip_gameplay_live(cpu) && cpu->read_word(S2_GAME_STATE) == 0u;
}

/** @brief Leaving step: places a home-world arrival by a level of that home world, then waits for the level to go.
 *
 * Waits for D_800698F0 to read 2 or more, the transition machine's load
 * start, where it stores the left level's index in D_80066FD0 (0x80071FCC);
 * the arrival reads that word later. When arrival_fixup names another
 * index, it is stored there. LEVELWARP_LOADING follows once the level is no
 * longer live.
 * @param w The warp; its target is the destination.
 * @param cpu The guest CPU state.
 * @return LEVELWARP_LEAVING until the load has started and the level is no
 *         longer live, then LEVELWARP_LOADING. */
static int warp_leaving(levelwarp_t* w, CPUState* cpu) {
    if (cpu->read_word(S2_TRANSITION_STEP) < S2_STEP_LOADING) return LEVELWARP_LEAVING;
    const uint32_t left = cpu->read_word(S2_PREV_INDEX);
    const uint32_t idx  = arrival_fixup(cpu, left, w->target);
    if (idx != S2_NO_FIXUP && idx != left) {
        cpu->write_word(S2_PREV_INDEX, idx);
        OPL_INFO_F("levelwarp", "arrival placed by level index %u (left %u)",
                   (unsigned)idx, (unsigned)left);
    }
    return spyro2_skip_gameplay_live(cpu) ? LEVELWARP_LEAVING : LEVELWARP_LOADING;
}

/** @brief Arms the title route, and the menu back-out the title update's hook makes before it.
 *
 * @param target The destination level number. */
static void warp_title_start(int target) {
    s_backout_armed = 1;
    spyro2_skip_set(target);
}

/** @brief Reports whether a menu state's handler calls the Triangle back-out func_titlescreen_and_loading_80077190.
 *
 * Mode 1 sub-states 2, 3, 5, 6, 8, 9, 11 and 12 and mode 2 sub-state 1
 * call it (func_titlescreen_and_loading_80079DF0's two jump tables); the
 * others run a card access of their own and make no back-out.
 * @param mode The mode word 0x80067E04.
 * @param sub The sub-state word 0x80067E0C.
 * @return 1 when the state backs out, else 0. */
static int menu_backs_out(uint32_t mode, uint32_t sub) {
    if (mode == 2u) return sub == 1u;
    return mode == 1u && sub < 13u && ((0x1B6Cu >> sub) & 1u);
}

/** @brief Title-update entry hook that makes the menu's Triangle back-out for an armed title-route warp.
 *
 * Inert unless a title-route warp armed it, and on a speculative tick. The
 * arm lasts while the level skip holds a target, so a press of Start after
 * the click still meets it. In a menu state that backs out, the hook makes
 * the back-out's body (func_titlescreen_and_loading_80077190 past its
 * Triangle test) and clears the arm; at mode 0 and in any other menu state
 * it waits, since a card access there is the game's to finish. The update
 * then runs mode 0 sub-state 4, the return to the press-start window.
 * @param cpu The guest CPU state at the title update's entry.
 * @param addr Unused.
 * @return 0, so the update runs. */
static int on_title_update(CPUState* cpu, uint32_t addr) {
    OP_ROLE_ASSERT(sim);
    (void)addr;
    if (!s_backout_armed || openpete_speculative) return 0;
    if (spyro2_skip_target() == 0) { s_backout_armed = 0; return 0; }
    const uint32_t mode = cpu->read_word(S2_TITLE_MODE);
    const uint32_t sub  = cpu->read_word(S2_TITLE_SUBSTATE);
    if (!menu_backs_out(mode, sub)) return 0;
    s_backout_armed = 0;
    cpu->write_word(S2_TITLE_MODE, 0u);
    cpu->write_word(S2_TITLE_SUBSTATE, S2_SUBSTATE_BACKOUT);
    cpu->write_word(S2_TITLE_TIMER, 0u);
    game_guest_call(cpu, S2_CARD_SYNC, 3, 0u, S2_CARD_SYNC_CMD, S2_CARD_SYNC_RESULT);
    game_guest_call(cpu, S2_CARD_STOP, 3, 0u, 0u, 0u);
    OPL_INFO_F("levelwarp", "backed out of menu mode %u sub-state %u to the "
               "title", (unsigned)mode, (unsigned)sub);
    return 0;
}

/* The title route opens on D_800681C8 11, the state func_8001AAA4 enters
 * at the title; the loader word 0x80066EEC also reads 0 on a level-exit
 * loading screen (D_800681C8 7) and at a story cutscene's start (5), where
 * an armed level skip would never meet the title. The in-level route opens
 * while gameplay is live, D_800681C8 is 0 and g_DemoMode is 0, the state
 * the game's own exits leave from; the attract demo runs a level with the
 * loader resident and leaves through the demo route, whose demo-end check
 * func_800159C8 runs only from state 0 of func_8001B140's dispatch. The
 * dropdown follows g_NextLevelNum. */
static const levelwarp_game_t k_warp_game = {
    .log_tag        = "levelwarp",
    .rows           = levelwarp_level_rows,
    .test_env       = "OPENPETE_LEVELWARP_TEST",
    .table          = &spyro2_levels,
    .unit           = "level",
    .title_word     = S2_GAME_STATE,
    .title_value    = S2_GS_TITLE,
    .demo_word      = S2_DEMO_MODE,
    .state_word     = S2_GAME_STATE,
    .pause_value    = S2_GS_PAUSE,
    .live           = spyro2_skip_gameplay_live,
    .current_word   = S2_NEXT_LEVEL_NUM,
    .title_start    = warp_title_start,
    .target_refused = warp_refused,
    .demo_end       = end_as_demo,
    .start          = warp_start,
    .leaving        = warp_leaving,
    .arrived        = warp_arrived,
};

static levelwarp_t s_warp = { .game = &k_warp_game };

/** @brief Feature-module option hook that registers the warp's overlay rows.
 *
 * @param opts Unused. */
static void levelwarp_apply_options(const openpete_options_t* opts) {
    OP_ROLE_ASSERT(sim);
    (void)opts;
    levelwarp_register(&s_warp);
}

void spyro2_levelwarp_on_tick(CPUState* cpu) { levelwarp_on_tick(&s_warp, cpu); }

static const feature_dispatch_entry_t k_dispatch[] = {
    { S2_TITLE_UPDATE, on_title_update, S2_OVERLAY_TITLE },
    { S2_DRAW, on_draw, 0u },
    { S2_STORY, on_story, 0u },
    { 0, NULL, 0u },
};

const feature_module_t spyro2_levelwarp_module = {
    .name           = "levelwarp",
    .apply_options  = levelwarp_apply_options,
    .dispatch_table = k_dispatch,
};
