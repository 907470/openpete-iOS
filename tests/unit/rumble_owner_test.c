// tests/unit/rumble_owner_test.c - a mod-driven rumble slot (core/input/host_rumble.c):
// a release silences what its owner set last and nothing else, also when two
// threads drive one slot at once.

#include "openpete_rumble.h"
#include "openpete_host_input.h"
#include "openpete_log.h"

#include <SDL3/SDL.h>

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>

#define ROUNDS 200000

int openpete_speculative;

/// @brief No pad stands on any slot.
void* PsyX_Pad_GetGamepad(int slot) { (void)slot; return NULL; }

/// @brief No device drives any slot.
unsigned openpete_host_input_slot_device_id(int slot) { (void)slot; return 0; }

/// @brief The pads count without focus.
int openpete_host_input_pad_unfocused(void) { return 1; }

/// @brief The log goes nowhere.
void openpete_logf(openpete_log_level_t level, const char* sub, const char* fmt, ...) { (void)level; (void)sub; (void)fmt; }

static int s_fail;

#define CHECK(cond) do { \
    if (!(cond)) { \
        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        s_fail++; \
    } \
} while (0)

/// @brief The large motor's value a slot holds.
static int motor(int slot) {
    uint16_t low, high;
    openpete_rumble_mod_pair(slot, &low, &high);
    return low;
}

/* One owner of the pair of threads: its name is its address. */
typedef struct { int large; atomic_int* turn; } driver_t;

/** @brief Set slot 1 once per round, as the other driver does at the same moment. */
static void* drive(void* arg) {
    const driver_t* d = (const driver_t*)arg;
    for (int r = 0; r < ROUNDS; r++) {
        while (atomic_load(d->turn) < r * 3) { }
        openpete_rumble_mod_set(1, d, 0, d->large);
        atomic_fetch_add(d->turn, 1);
        while (atomic_load(d->turn) < r * 3 + 3) { }
    }
    return NULL;
}

/** @brief After each round of two sets at once, the release of the owner whose pair stands clears it, and the other's leaves it. */
static void two_threads(void) {
    atomic_int turn = 0;
    driver_t a = {80, &turn}, b = {240, &turn};
    pthread_t ta, tb;
    int wrong = 0, a_last = 0;
    openpete_rumble_mod_set(2, &a, 0, a.large);
    const int a_motor = motor(2);
    if (pthread_create(&ta, NULL, drive, &a) != 0 || pthread_create(&tb, NULL, drive, &b) != 0) {
        CHECK(!"threads");
        return;
    }
    for (int r = 0; r < ROUNDS; r++) {
        while (atomic_load(&turn) < r * 3 + 2) { }
        const int stood = motor(1), a_stood = stood == a_motor;
        a_last += a_stood;
        openpete_rumble_mod_release(a_stood ? &b : &a);
        const int kept = motor(1) == stood;
        openpete_rumble_mod_release(a_stood ? &a : &b);
        wrong += !kept || motor(1) != 0;
        atomic_fetch_add(&turn, 1);
    }
    pthread_join(ta, NULL);
    pthread_join(tb, NULL);
    printf("two threads: %d of %d rounds ended on the first owner, %d with another owner than the pair's\n",
           a_last, ROUNDS, wrong);
    CHECK(a_last > 0 && a_last < ROUNDS);
    CHECK(wrong == 0);
}

int main(void) {
    int a, b;
    openpete_rumble_set_strength(100);
    openpete_rumble_mod_set(1, &a, 0, 200);
    openpete_rumble_mod_set(2, &a, 0, 200);
    const int on = motor(1);
    CHECK(on > 0);
    openpete_rumble_mod_set(2, &b, 0, 200);
    openpete_rumble_mod_release(&a);
    CHECK(motor(1) == 0);
    CHECK(motor(2) == on);
    openpete_rumble_mod_release(NULL);
    CHECK(motor(2) == on);
    openpete_rumble_mod_release(&b);
    CHECK(motor(2) == 0);
    two_threads();
    if (s_fail) return 1;
    printf("rumble_owner_test: PASS\n");
    return 0;
}
