/* tests/unit/moby_pose_hold_test.c - the held-pose table (pose_hold_array and
 * the lookups) across level loads, with moby.c included whole so its static
 * functions run as built: the table takes a level's mobys however many the
 * levels before it drew, and keeps its poses while the moby array stands
 * still. No golden plays the twenty-five Spyro 1 levels that fill the table.
 * The link drops the rest of moby.c (--gc-sections), so only what these
 * functions reach needs a definition here. */

#include "../../games/common/renderer/moby.c"

/* thread-roles: never written; zero names keyframes by address */
game_layout_t game_layout OP_SEALED(game_layout);

#define HEADER 0x80002000u

static int s_fail;
#define CHECK(cond, ...) do { if (!(cond)) { s_fail++; fprintf(stderr, "FAIL " __VA_ARGS__); fputc('\n', stderr); } } while (0)

/** @brief Hold one pose for a moby and commit it.
 * @param moby The moby's address.
 * @return 1 when the table held it. */
static int hold(uint32_t moby) {
    pose_hold_begin(moby, HEADER, 0u, 0x80005000u, 0u, 0u);
    const int open = s_ph_open != NULL;
    pose_hold_end(3);
    return open;
}

/** @brief Whether the table holds the pose hold() stores for a moby.
 * @param moby The moby's address.
 * @return 1 when found. */
static int held(uint32_t moby) {
    moby_pose_t q = { HEADER, HEADER, 0x80005000u, 0x80005000u, 0u, NULL, 0 };
    pose_hold_find(moby, &q);
    return q.held != NULL;
}

/** @brief Play thirty levels of a hundred mobys, each level's array at its own address, and hold every moby's pose. */
static void held_poses(void) OP_REQUIRES(sim) {
    int refused = 0;
    for (uint32_t lv = 0; lv < 30u; lv++) {
        const uint32_t head = 0x80100000u + lv * 0x4000u;
        pose_hold_array(head);
        for (uint32_t i = 0; i < 100u; i++) refused += !hold(head + i * 0x58u);
    }
    const uint32_t last = 0x80100000u + 29u * 0x4000u;
    CHECK(refused == 0, "held-pose table refused %d mobys over thirty levels", refused);
    CHECK(held(last), "the level's first moby lost its pose");
    pose_hold_array(last);
    CHECK(held(last + 99u * 0x58u), "a pose was dropped while the array stood still");
    pose_hold_array(0x80100000u);
    CHECK(!held(last), "a pose of the level left is still held");
}

int main(void) {
    OP_TSA_SUPPRESS_BEGIN("the program has one thread, which stands in for sim")
    held_poses();
    OP_TSA_SUPPRESS_END
    if (s_fail) { fprintf(stderr, "moby_pose_hold_test: %d failure(s)\n", s_fail); return 1; }
    puts("moby_pose_hold_test: ok");
    return 0;
}
